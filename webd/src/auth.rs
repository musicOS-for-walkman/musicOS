//! Three-tier credential store, pairing flows, and scope model (ADR-0103 D3).
//!
//! - Browser sessions: `Cookie: wm_sid=<id>.<secret>`, scopes include `manage`.
//! - Agent tokens: `Authorization: Bearer wmk_<id>_<secret>`, subset of
//!   `read|control|write|delete` (never `manage`), 30-day default TTL.
//! - Secrets are stored ONLY as SHA-256 hex hashes in `<data_dir>/sessions.json`
//!   (mode 0600, atomic write + fsync + rename) and compared in constant time.

use std::collections::HashMap;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use subtle::ConstantTimeEq;

use crate::audit::AuditLog;

pub const BROWSER_IDLE_TTL_S: u64 = 24 * 3600;
pub const BROWSER_SESSION_ABS_TTL_S: u64 = 7 * 24 * 3600;
pub const BROWSER_REMEMBER_TTL_S: u64 = 30 * 24 * 3600;
pub const AGENT_TOKEN_TTL_S: u64 = 30 * 24 * 3600;
pub const AGENT_REQUEST_TTL_S: u64 = 300;
pub const MAX_PENDING_AGENT_REQUESTS: usize = 3;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Scope {
    Read,
    Control,
    Write,
    Delete,
    Manage,
}

impl Scope {
    pub fn as_str(self) -> &'static str {
        match self {
            Scope::Read => "read",
            Scope::Control => "control",
            Scope::Write => "write",
            Scope::Delete => "delete",
            Scope::Manage => "manage",
        }
    }

    pub fn parse_list(raw: &[String]) -> Result<Vec<Scope>, String> {
        let mut out = Vec::new();
        for s in raw {
            let sc = match s.as_str() {
                "read" => Scope::Read,
                "control" => Scope::Control,
                "write" => Scope::Write,
                "delete" => Scope::Delete,
                "manage" => Scope::Manage,
                other => return Err(format!("unknown scope '{other}'")),
            };
            if !out.contains(&sc) {
                out.push(sc);
            }
        }
        if out.is_empty() {
            return Err("at least one scope is required".to_string());
        }
        Ok(out)
    }

    pub fn to_strings(scopes: &[Scope]) -> Vec<String> {
        scopes.iter().map(|s| s.as_str().to_string()).collect()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum CredentialKind {
    Browser,
    Agent,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SessionRecord {
    pub id: String,
    pub kind: CredentialKind,
    pub label: String,
    pub scopes: Vec<Scope>,
    pub secret_hash: String,
    #[serde(default)]
    pub csrf_token: Option<String>,
    pub created_at: u64,
    pub last_used_at: u64,
    pub expires_at: u64,
    pub idle_timeout_s: u64,
    pub persistent: bool,
    pub revoked: bool,
}

#[derive(Debug, Clone, Serialize)]
pub struct PublicSession {
    pub id: String,
    pub kind: CredentialKind,
    pub label: String,
    pub scopes: Vec<Scope>,
    pub created_at: u64,
    pub last_used_at: u64,
    pub expires_at: u64,
    pub persistent: bool,
}

impl From<&SessionRecord> for PublicSession {
    fn from(s: &SessionRecord) -> Self {
        Self {
            id: s.id.clone(),
            kind: s.kind,
            label: s.label.clone(),
            scopes: s.scopes.clone(),
            created_at: s.created_at,
            last_used_at: s.last_used_at,
            expires_at: s.expires_at,
            persistent: s.persistent,
        }
    }
}

#[derive(Debug, Clone)]
pub struct AuthContext {
    pub session_id: String,
    pub kind: CredentialKind,
    pub label: String,
    pub scopes: Vec<Scope>,
    pub csrf_token: Option<String>,
}

impl AuthContext {
    pub fn has_scope(&self, scope: Scope) -> bool {
        self.scopes.contains(&scope)
    }
}

/// Where the token of a paired app stands, without using it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AgentStanding {
    Valid,
    /// Revoked, run out or unknown.
    Gone,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum AuthError {
    PairingRequired,
    InvalidCode,
    CodeExpired,
    SessionExpired,
    SessionRevoked,
    ManageForbidden,
    NotFound,
    Conflict(String),
    BadRequest(String),
}

#[derive(Debug, Clone)]
pub struct ActivePairing {
    pub code: String,
    pub expires_at: u64,
}

#[derive(Debug, Clone)]
pub enum AgentRequestState {
    Pending,
    AwaitingDevice {
        approved_scopes: Vec<Scope>,
        source_label: String,
    },
    Approved {
        token_once: Option<String>,
        scopes: Vec<Scope>,
        expires_at: u64,
    },
    Denied,
    Expired,
}

#[derive(Debug, Clone)]
pub struct AgentRequest {
    pub request_id: String,
    pub user_code: String,
    pub poll_secret_hash: String,
    pub name: String,
    pub requested_scopes: Vec<Scope>,
    pub expires_at: u64,
    pub state: AgentRequestState,
}

#[derive(Debug, Clone)]
pub enum PendingTokenState {
    Pending,
    Approved {
        token_once: Option<String>,
        session: PublicSession,
    },
    Denied,
    Expired,
}

#[derive(Debug, Clone)]
pub struct PendingManualToken {
    pub name: String,
    pub scopes: Vec<Scope>,
    pub source_label: String,
    pub expires_at: u64,
    pub state: PendingTokenState,
}

#[derive(Debug, Serialize, Deserialize, Default)]
struct PersistedStore {
    sessions: Vec<SessionRecord>,
}

pub struct AuthStore {
    sessions_path: PathBuf,
    audit: AuditLog,
    sessions: HashMap<String, SessionRecord>,
    active_pairing: Option<ActivePairing>,
    agent_requests: HashMap<String, AgentRequest>,
    confirm_to_agent: HashMap<String, String>,
    manual_tokens: HashMap<String, PendingManualToken>,
}

impl AuthStore {
    pub fn load(data_dir: PathBuf, audit: AuditLog) -> Self {
        let _ = fs::create_dir_all(&data_dir);
        let sessions_path = data_dir.join("sessions.json");
        let mut sessions = HashMap::new();
        if let Ok(raw) = fs::read_to_string(&sessions_path)
            && let Ok(store) = serde_json::from_str::<PersistedStore>(&raw)
        {
            let now = unix_now();
            for rec in store.sessions {
                if !rec.revoked && rec.expires_at > now {
                    sessions.insert(rec.id.clone(), rec);
                }
            }
        }
        Self {
            sessions_path,
            audit,
            sessions,
            active_pairing: None,
            agent_requests: HashMap::new(),
            confirm_to_agent: HashMap::new(),
            manual_tokens: HashMap::new(),
        }
    }

    pub fn sync_pairing_from_daemon(&mut self, active: bool, code: &str, remaining_s: u64) {
        if active && !code.is_empty() && remaining_s > 0 {
            self.active_pairing = Some(ActivePairing {
                code: code.to_string(),
                expires_at: unix_now().saturating_add(remaining_s),
            });
        } else {
            self.active_pairing = None;
        }
    }

    pub fn pairing_active(&mut self) -> bool {
        self.prune_expired();
        self.active_pairing.is_some()
    }

    /// Consume active 8-digit pairing code and mint a browser `manage` session.
    /// Returns `(cookie_value, csrf_token, max_age_opt, public_session)`.
    pub fn claim_browser(
        &mut self,
        code: &str,
        label: Option<&str>,
        remember: bool,
    ) -> Result<(String, String, Option<u64>, PublicSession), AuthError> {
        let now = unix_now();
        let active = self.active_pairing.clone().ok_or(AuthError::InvalidCode)?;
        if now >= active.expires_at {
            self.active_pairing = None;
            self.audit
                .record("browser_claim", None, label, None, "expired", None);
            return Err(AuthError::CodeExpired);
        }
        let code_ok = code.len() == active.code.len()
            && bool::from(code.as_bytes().ct_eq(active.code.as_bytes()));
        if !code_ok {
            self.audit
                .record("browser_claim", None, label, None, "invalid_code", None);
            return Err(AuthError::InvalidCode);
        }
        // Single-use pairing code consumed immediately.
        self.active_pairing = None;

        let id = random_hex(12)?;
        let secret = random_hex(32)?;
        let csrf = random_hex(24)?;
        let ttl = if remember {
            BROWSER_REMEMBER_TTL_S
        } else {
            BROWSER_SESSION_ABS_TTL_S
        };
        let scopes = vec![
            Scope::Read,
            Scope::Control,
            Scope::Write,
            Scope::Delete,
            Scope::Manage,
        ];
        let label_s = sanitize_label(label.unwrap_or("Browser"));
        let rec = SessionRecord {
            id: id.clone(),
            kind: CredentialKind::Browser,
            label: label_s.clone(),
            scopes: scopes.clone(),
            secret_hash: sha256_hex(secret.as_bytes()),
            csrf_token: Some(csrf.clone()),
            created_at: now,
            last_used_at: now,
            expires_at: now + ttl,
            idle_timeout_s: if remember { ttl } else { BROWSER_IDLE_TTL_S },
            persistent: remember,
            revoked: false,
        };
        let pub_sess = PublicSession::from(&rec);
        self.sessions.insert(id.clone(), rec);
        self.persist();

        let scope_strs = Scope::to_strings(&scopes);
        self.audit.record(
            "browser_claim",
            Some(&id),
            Some(&label_s),
            Some(&scope_strs),
            "ok",
            if remember {
                Some("remember=true")
            } else {
                Some("remember=false")
            },
        );
        let cookie_val = format!("{id}.{secret}");
        let max_age = if remember { Some(ttl) } else { None };
        Ok((cookie_val, csrf, max_age, pub_sess))
    }

    pub fn verify_cookie(&mut self, cookie_val: &str) -> Result<AuthContext, AuthError> {
        let Some((id, secret)) = cookie_val.split_once('.') else {
            return Err(AuthError::PairingRequired);
        };
        let now = unix_now();
        let rec = self
            .sessions
            .get_mut(id)
            .ok_or(AuthError::PairingRequired)?;
        if rec.kind != CredentialKind::Browser {
            return Err(AuthError::PairingRequired);
        }
        if rec.revoked {
            return Err(AuthError::SessionRevoked);
        }
        if now >= rec.expires_at || now.saturating_sub(rec.last_used_at) >= rec.idle_timeout_s {
            rec.revoked = true;
            return Err(AuthError::SessionExpired);
        }
        let got_hash = sha256_hex(secret.as_bytes());
        if !ct_eq_str(&got_hash, &rec.secret_hash) {
            return Err(AuthError::PairingRequired);
        }
        rec.last_used_at = now;
        Ok(AuthContext {
            session_id: rec.id.clone(),
            kind: rec.kind,
            label: rec.label.clone(),
            scopes: rec.scopes.clone(),
            csrf_token: rec.csrf_token.clone(),
        })
    }

    pub fn verify_bearer(&mut self, token: &str) -> Result<AuthContext, AuthError> {
        let rest = token
            .strip_prefix("wmk_")
            .ok_or(AuthError::PairingRequired)?;
        let Some((id, secret)) = rest.split_once('_') else {
            return Err(AuthError::PairingRequired);
        };
        let now = unix_now();
        let rec = self
            .sessions
            .get_mut(id)
            .ok_or(AuthError::PairingRequired)?;
        if rec.kind != CredentialKind::Agent {
            return Err(AuthError::PairingRequired);
        }
        if rec.revoked {
            return Err(AuthError::SessionRevoked);
        }
        if now >= rec.expires_at {
            rec.revoked = true;
            return Err(AuthError::SessionExpired);
        }
        let got_hash = sha256_hex(secret.as_bytes());
        if !ct_eq_str(&got_hash, &rec.secret_hash) {
            return Err(AuthError::PairingRequired);
        }
        rec.last_used_at = now;
        Ok(AuthContext {
            session_id: rec.id.clone(),
            kind: rec.kind,
            label: rec.label.clone(),
            scopes: rec.scopes.clone(),
            csrf_token: None,
        })
    }

    /// Re-verify that an existing session (browser or agent) is still active and not revoked/expired.
    /// Used to validate derived short-lived upload session tokens (`wmu_...`).
    pub fn verify_active_session(&mut self, session_id: &str) -> Result<AuthContext, AuthError> {
        let now = unix_now();
        let rec = self
            .sessions
            .get_mut(session_id)
            .ok_or(AuthError::PairingRequired)?;
        if rec.revoked {
            return Err(AuthError::SessionRevoked);
        }
        if now >= rec.expires_at
            || (rec.kind == CredentialKind::Browser
                && now.saturating_sub(rec.last_used_at) >= rec.idle_timeout_s)
        {
            rec.revoked = true;
            return Err(AuthError::SessionExpired);
        }
        rec.last_used_at = now;
        Ok(AuthContext {
            session_id: rec.id.clone(),
            kind: rec.kind,
            label: rec.label.clone(),
            scopes: rec.scopes.clone(),
            csrf_token: rec.csrf_token.clone(),
        })
    }

    pub fn agent_standing(&self, id: &str) -> AgentStanding {
        match self.sessions.get(id) {
            Some(r)
                if r.kind == CredentialKind::Agent
                    && !r.revoked
                    && unix_now() < r.expires_at =>
            {
                AgentStanding::Valid
            }
            _ => AgentStanding::Gone,
        }
    }

    pub fn agent_expiry(&self, id: &str) -> Option<u64> {
        self.sessions.get(id).map(|r| r.expires_at)
    }

    pub fn request_agent(
        &mut self,
        name: &str,
        scopes: Vec<Scope>,
    ) -> Result<(String, String, String, u64), AuthError> {
        self.prune_expired();
        if scopes.contains(&Scope::Manage) {
            return Err(AuthError::ManageForbidden);
        }
        let active_pending = self
            .agent_requests
            .values()
            .filter(|r| {
                matches!(
                    r.state,
                    AgentRequestState::Pending | AgentRequestState::AwaitingDevice { .. }
                )
            })
            .count();
        if active_pending >= MAX_PENDING_AGENT_REQUESTS {
            return Err(AuthError::Conflict(
                "too many pending agent pairing requests".to_string(),
            ));
        }

        let now = unix_now();
        let request_id = random_hex(12)?;
        let user_code = random_8_digits()?;
        let poll_secret = random_hex(24)?;
        let clean_name = sanitize_label(name);
        let req = AgentRequest {
            request_id: request_id.clone(),
            user_code: user_code.clone(),
            poll_secret_hash: sha256_hex(poll_secret.as_bytes()),
            name: clean_name.clone(),
            requested_scopes: scopes.clone(),
            expires_at: now + AGENT_REQUEST_TTL_S,
            state: AgentRequestState::Pending,
        };
        self.agent_requests.insert(request_id.clone(), req);

        let scope_strs = Scope::to_strings(&scopes);
        self.audit.record(
            "agent_request",
            Some(&request_id),
            Some(&clean_name),
            Some(&scope_strs),
            "pending",
            None,
        );
        Ok((request_id, user_code, poll_secret, AGENT_REQUEST_TTL_S))
    }

    pub fn lookup_agent_by_code(&mut self, code: &str) -> Option<&AgentRequest> {
        self.prune_expired();
        self.agent_requests
            .values()
            .find(|r| ct_eq_str(&r.user_code, code))
    }

    /// Begin approving an agent request. When `high_security` is true, returns
    /// `(confirm_id, agent_name, None)` so the HTTP handler can ask `musicosd`
    /// for device confirmation; otherwise mints the token immediately.
    pub fn approve_agent(
        &mut self,
        code: &str,
        scopes: Vec<Scope>,
        source_label: &str,
        high_security: bool,
    ) -> Result<(String, String, bool), AuthError> {
        self.prune_expired();
        if scopes.contains(&Scope::Manage) {
            return Err(AuthError::ManageForbidden);
        }
        let req_id = self
            .agent_requests
            .values()
            .find(|r| ct_eq_str(&r.user_code, code))
            .map(|r| r.request_id.clone())
            .ok_or(AuthError::NotFound)?;

        let req = self.agent_requests.get(&req_id).ok_or(AuthError::NotFound)?;
        if !matches!(req.state, AgentRequestState::Pending) {
            return Err(AuthError::Conflict(
                "agent request already processed".to_string(),
            ));
        }
        let name = req.name.clone();
        let confirm_id = random_hex(12)?;

        if high_security {
            if let Some(r) = self.agent_requests.get_mut(&req_id) {
                r.state = AgentRequestState::AwaitingDevice {
                    approved_scopes: scopes.clone(),
                    source_label: source_label.to_string(),
                };
            }
            self.confirm_to_agent
                .insert(confirm_id.clone(), req_id.clone());
            let scope_strs = Scope::to_strings(&scopes);
            self.audit.record(
                "agent_approve",
                Some(&confirm_id),
                Some(&name),
                Some(&scope_strs),
                "awaiting_device",
                Some(source_label),
            );
            Ok((confirm_id, name, true))
        } else {
            let (raw_token, sess) = self.mint_agent_token(&name, scopes.clone())?;
            if let Some(r) = self.agent_requests.get_mut(&req_id) {
                r.state = AgentRequestState::Approved {
                    token_once: Some(raw_token),
                    scopes: scopes.clone(),
                    expires_at: sess.expires_at,
                };
            }
            self.confirm_to_agent
                .insert(confirm_id.clone(), req_id.clone());
            let scope_strs = Scope::to_strings(&scopes);
            self.audit.record(
                "agent_approve",
                Some(&sess.id),
                Some(&name),
                Some(&scope_strs),
                "approved",
                Some("high_security=0"),
            );
            Ok((confirm_id, name, false))
        }
    }

    pub fn cancel_agent_approval(&mut self, confirm_id: &str) {
        if let Some(req_id) = self.confirm_to_agent.remove(confirm_id)
            && let Some(r) = self.agent_requests.get_mut(&req_id)
            && matches!(r.state, AgentRequestState::AwaitingDevice { .. })
        {
            r.state = AgentRequestState::Pending;
        }
    }

    pub fn poll_agent_request(
        &mut self,
        request_id: &str,
        poll_secret: &str,
    ) -> Result<AgentPollOutcome, AuthError> {
        self.prune_expired();
        let req = self
            .agent_requests
            .get_mut(request_id)
            .ok_or(AuthError::NotFound)?;
        let got_hash = sha256_hex(poll_secret.as_bytes());
        if !ct_eq_str(&got_hash, &req.poll_secret_hash) {
            return Err(AuthError::PairingRequired);
        }
        match &mut req.state {
            AgentRequestState::Pending | AgentRequestState::AwaitingDevice { .. } => {
                Ok(AgentPollOutcome::Pending)
            }
            AgentRequestState::Approved {
                token_once,
                scopes,
                expires_at,
            } => {
                if let Some(tok) = token_once.take() {
                    Ok(AgentPollOutcome::Approved {
                        token: tok,
                        scopes: scopes.clone(),
                        expires_at: *expires_at,
                    })
                } else {
                    Ok(AgentPollOutcome::Expired)
                }
            }
            AgentRequestState::Denied => Ok(AgentPollOutcome::Denied),
            AgentRequestState::Expired => Ok(AgentPollOutcome::Expired),
        }
    }

    pub fn poll_agent_approval(&mut self, confirm_id: &str) -> Result<&'static str, AuthError> {
        self.prune_expired();
        let req_id = self
            .confirm_to_agent
            .get(confirm_id)
            .ok_or(AuthError::NotFound)?;
        let req = self.agent_requests.get(req_id).ok_or(AuthError::NotFound)?;
        Ok(match req.state {
            AgentRequestState::Pending | AgentRequestState::AwaitingDevice { .. } => "pending",
            AgentRequestState::Approved { .. } => "approved",
            AgentRequestState::Denied => "denied",
            AgentRequestState::Expired => "expired",
        })
    }

    /// Manual token creation (`POST /api/v1/auth/tokens`).
    pub fn create_manual_token(
        &mut self,
        name: &str,
        scopes: Vec<Scope>,
        source_label: &str,
        high_security: bool,
    ) -> Result<ManualTokenCreate, AuthError> {
        self.prune_expired();
        if scopes.contains(&Scope::Manage) {
            return Err(AuthError::ManageForbidden);
        }
        let clean_name = sanitize_label(name);
        if high_security {
            let confirm_id = random_hex(12)?;
            let now = unix_now();
            self.manual_tokens.insert(
                confirm_id.clone(),
                PendingManualToken {
                    name: clean_name.clone(),
                    scopes: scopes.clone(),
                    source_label: source_label.to_string(),
                    expires_at: now + 90,
                    state: PendingTokenState::Pending,
                },
            );
            let scope_strs = Scope::to_strings(&scopes);
            self.audit.record(
                "manual_token",
                Some(&confirm_id),
                Some(&clean_name),
                Some(&scope_strs),
                "awaiting_device",
                Some(source_label),
            );
            Ok(ManualTokenCreate::AwaitingDevice {
                confirm_id,
                name: clean_name,
            })
        } else {
            let (token, session) = self.mint_agent_token(&clean_name, scopes.clone())?;
            let scope_strs = Scope::to_strings(&scopes);
            self.audit.record(
                "manual_token",
                Some(&session.id),
                Some(&clean_name),
                Some(&scope_strs),
                "approved",
                Some("high_security=0"),
            );
            Ok(ManualTokenCreate::Issued { token, session })
        }
    }

    pub fn cancel_manual_token(&mut self, confirm_id: &str) {
        self.manual_tokens.remove(confirm_id);
    }

    pub fn poll_manual_token(&mut self, confirm_id: &str) -> Result<ManualTokenPoll, AuthError> {
        self.prune_expired();
        let entry = self
            .manual_tokens
            .get_mut(confirm_id)
            .ok_or(AuthError::NotFound)?;
        match &mut entry.state {
            PendingTokenState::Pending => Ok(ManualTokenPoll::Pending),
            PendingTokenState::Approved {
                token_once,
                session,
            } => {
                if let Some(tok) = token_once.take() {
                    Ok(ManualTokenPoll::Issued {
                        token: tok,
                        session: session.clone(),
                    })
                } else {
                    Ok(ManualTokenPoll::Expired)
                }
            }
            PendingTokenState::Denied => Ok(ManualTokenPoll::Denied),
            PendingTokenState::Expired => Ok(ManualTokenPoll::Expired),
        }
    }

    /// Apply device confirmation decision delivered by `musicosd` (`web.confirm_result`).
    pub fn apply_device_confirm_result(&mut self, confirm_id: &str, decision: &str) {
        if let Some(req_id) = self.confirm_to_agent.get(confirm_id).cloned()
            && let Some(req) = self.agent_requests.get(&req_id).cloned()
            && let AgentRequestState::AwaitingDevice {
                approved_scopes,
                source_label,
                ..
            } = req.state
        {
            match decision {
                "approved" => {
                    if let Ok((raw_token, sess)) =
                        self.mint_agent_token(&req.name, approved_scopes.clone())
                    {
                        if let Some(r) = self.agent_requests.get_mut(&req_id) {
                            r.state = AgentRequestState::Approved {
                                token_once: Some(raw_token),
                                scopes: approved_scopes.clone(),
                                expires_at: sess.expires_at,
                            };
                        }
                        let scope_strs = Scope::to_strings(&approved_scopes);
                        self.audit.record(
                            "device_confirm",
                            Some(&sess.id),
                            Some(&req.name),
                            Some(&scope_strs),
                            "approved",
                            Some(&source_label),
                        );
                    }
                }
                "expired" => {
                    if let Some(r) = self.agent_requests.get_mut(&req_id) {
                        r.state = AgentRequestState::Expired;
                    }
                    self.audit.record(
                        "device_confirm",
                        Some(confirm_id),
                        Some(&req.name),
                        None,
                        "expired",
                        Some(&source_label),
                    );
                }
                _ => {
                    if let Some(r) = self.agent_requests.get_mut(&req_id) {
                        r.state = AgentRequestState::Denied;
                    }
                    self.audit.record(
                        "device_confirm",
                        Some(confirm_id),
                        Some(&req.name),
                        None,
                        "denied",
                        Some(&source_label),
                    );
                }
            }
            return;
        }

        if let Some(tok_req) = self.manual_tokens.get(confirm_id).cloned()
            && matches!(tok_req.state, PendingTokenState::Pending)
        {
            match decision {
                "approved" => {
                    if let Ok((token, session)) =
                        self.mint_agent_token(&tok_req.name, tok_req.scopes.clone())
                    {
                        if let Some(e) = self.manual_tokens.get_mut(confirm_id) {
                            e.state = PendingTokenState::Approved {
                                token_once: Some(token),
                                session: session.clone(),
                            };
                        }
                        let scope_strs = Scope::to_strings(&tok_req.scopes);
                        self.audit.record(
                            "device_confirm",
                            Some(&session.id),
                            Some(&tok_req.name),
                            Some(&scope_strs),
                            "approved",
                            Some(&tok_req.source_label),
                        );
                    }
                }
                "expired" => {
                    if let Some(e) = self.manual_tokens.get_mut(confirm_id) {
                        e.state = PendingTokenState::Expired;
                    }
                    self.audit.record(
                        "device_confirm",
                        Some(confirm_id),
                        Some(&tok_req.name),
                        None,
                        "expired",
                        Some(&tok_req.source_label),
                    );
                }
                _ => {
                    if let Some(e) = self.manual_tokens.get_mut(confirm_id) {
                        e.state = PendingTokenState::Denied;
                    }
                    self.audit.record(
                        "device_confirm",
                        Some(confirm_id),
                        Some(&tok_req.name),
                        None,
                        "denied",
                        Some(&tok_req.source_label),
                    );
                }
            }
        }
    }

    pub fn list_sessions(&mut self) -> Vec<PublicSession> {
        self.prune_expired();
        let mut list: Vec<PublicSession> = self
            .sessions
            .values()
            .filter(|s| !s.revoked)
            .map(PublicSession::from)
            .collect();
        list.sort_by_key(|s| std::cmp::Reverse(s.created_at));
        list
    }

    pub fn revoke_session(&mut self, id: &str, actor: &str) -> Result<(), AuthError> {
        let rec = self.sessions.get_mut(id).ok_or(AuthError::NotFound)?;
        rec.revoked = true;
        let label = rec.label.clone();
        self.persist();
        self.audit
            .record("revoke_session", Some(id), Some(&label), None, "ok", Some(actor));
        Ok(())
    }

    pub fn revoke_all(&mut self, reason: &str) {
        for rec in self.sessions.values_mut() {
            rec.revoked = true;
        }
        self.active_pairing = None;
        self.agent_requests.clear();
        self.confirm_to_agent.clear();
        self.manual_tokens.clear();
        self.persist();
        self.audit
            .record("revoke_all", None, None, None, "ok", Some(reason));
    }

    fn mint_agent_token(
        &mut self,
        name: &str,
        scopes: Vec<Scope>,
    ) -> Result<(String, PublicSession), AuthError> {
        let now = unix_now();
        let id = random_hex(12)?;
        let secret = random_hex(32)?;
        let rec = SessionRecord {
            id: id.clone(),
            kind: CredentialKind::Agent,
            label: sanitize_label(name),
            scopes,
            secret_hash: sha256_hex(secret.as_bytes()),
            csrf_token: None,
            created_at: now,
            last_used_at: now,
            expires_at: now + AGENT_TOKEN_TTL_S,
            idle_timeout_s: AGENT_TOKEN_TTL_S,
            persistent: true,
            revoked: false,
        };
        let pub_sess = PublicSession::from(&rec);
        self.sessions.insert(id.clone(), rec);
        self.persist();
        Ok((format!("wmk_{id}_{secret}"), pub_sess))
    }

    fn prune_expired(&mut self) {
        let now = unix_now();
        if let Some(ref p) = self.active_pairing
            && now >= p.expires_at
        {
            self.active_pairing = None;
        }
        for req in self.agent_requests.values_mut() {
            if now >= req.expires_at
                && matches!(
                    req.state,
                    AgentRequestState::Pending | AgentRequestState::AwaitingDevice { .. }
                )
            {
                req.state = AgentRequestState::Expired;
            }
        }
        self.agent_requests
            .retain(|_, r| now < r.expires_at.saturating_add(600));
        for tok in self.manual_tokens.values_mut() {
            if now >= tok.expires_at && matches!(tok.state, PendingTokenState::Pending) {
                tok.state = PendingTokenState::Expired;
            }
        }
        self.manual_tokens
            .retain(|_, t| now < t.expires_at.saturating_add(600));
    }

    fn persist(&self) {
        let now = unix_now();
        let active: Vec<SessionRecord> = self
            .sessions
            .values()
            .filter(|s| !s.revoked && s.expires_at > now)
            .cloned()
            .collect();
        let store = PersistedStore { sessions: active };
        let Ok(body) = serde_json::to_vec_pretty(&store) else {
            return;
        };
        let tmp = self.sessions_path.with_extension("json.tmp");
        let open_res = OpenOptions::new()
            .create(true)
            .write(true)
            .truncate(true)
            .mode(0o600)
            .open(&tmp);
        if let Ok(mut f) = open_res
            && f.write_all(&body).is_ok()
            && f.sync_all().is_ok()
        {
            let _ = fs::rename(&tmp, &self.sessions_path);
        }
    }
}

pub enum AgentPollOutcome {
    Pending,
    Approved {
        token: String,
        scopes: Vec<Scope>,
        expires_at: u64,
    },
    Denied,
    Expired,
}

pub enum ManualTokenCreate {
    AwaitingDevice {
        confirm_id: String,
        name: String,
    },
    Issued {
        token: String,
        session: PublicSession,
    },
}

pub enum ManualTokenPoll {
    Pending,
    Issued {
        token: String,
        session: PublicSession,
    },
    Denied,
    Expired,
}

fn unix_now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

fn sha256_hex(data: &[u8]) -> String {
    hex_lower(&Sha256::digest(data))
}

fn ct_eq_str(a: &str, b: &str) -> bool {
    a.len() == b.len() && bool::from(a.as_bytes().ct_eq(b.as_bytes()))
}

fn random_hex(n_bytes: usize) -> Result<String, AuthError> {
    let mut buf = vec![0u8; n_bytes];
    getrandom::fill(&mut buf).map_err(|e| AuthError::BadRequest(format!("entropy: {e}")))?;
    Ok(hex_lower(&buf))
}

fn random_8_digits() -> Result<String, AuthError> {
    let mut buf = [0u8; 8];
    getrandom::fill(&mut buf).map_err(|e| AuthError::BadRequest(format!("entropy: {e}")))?;
    let mut s = String::with_capacity(8);
    for b in buf {
        s.push((b'0' + (b % 10)) as char);
    }
    Ok(s)
}

fn hex_lower(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

fn sanitize_label(raw: &str) -> String {
    let trimmed = raw.trim();
    let cleaned: String = trimmed
        .chars()
        .filter(|c| !c.is_control())
        .take(48)
        .collect();
    if cleaned.is_empty() {
        "unnamed".to_string()
    } else {
        cleaned
    }
}
