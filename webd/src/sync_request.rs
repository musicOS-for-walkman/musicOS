//! Device-initiated sync requests (RFC-0008).
//!
//! The Walkman never connects out. A paired sync app holds
//! `POST /api/v1/sync/requests/wait` open; pressing Sync on the device answers
//! it. The app then runs its own sync and reports through
//! `POST /api/v1/sync/requests/{id}`.
//!
//! This module owns the persisted list of apps that have waited at least once
//! (`sync_hosts.json`, no secrets) and the single current request. A request
//! grants nothing: the app still needs its own token for every file operation.

use std::collections::HashMap;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use axum::extract::{Path, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use tokio::sync::Notify;

use crate::auth::{AgentStanding, AuthContext, CredentialKind, Scope};
use crate::http::{AppState, authenticate_scoped, json_err};
use crate::media::{random_hex_id, unix_now};
use crate::rpc_bridge::RpcBridgeError;

/// Mirrors `WEB_SYNC_HOSTS_MAX` in `player/daemon/web/sync_hosts.h`.
pub const MAX_HOSTS: usize = 8;
/// Bytes of UTF-8, so the daemon's 64-byte fields never cut a character.
const MAX_NAME_BYTES: usize = 63;
const MAX_MESSAGE_BYTES: usize = 95;
const WAIT_DEFAULT_S: u64 = 25;
const WAIT_MAX_S: u64 = 50;
/// Between two waits an app counts as connected for this long.
const RECONNECT_GRACE: Duration = Duration::from_secs(5);
/// Long enough to press Sync first and open the app afterwards.
pub const PICKUP_TIMEOUT: Duration = Duration::from_secs(60);
/// An app that took a request must be heard from at least this often.
/// Long, as one upload chunk over slow Wi-Fi can take minutes.
pub const SILENCE_TIMEOUT: Duration = Duration::from_secs(300);
/// How long the device stays awake for a question asked on the computer.
pub const CONFIRM_TIMEOUT: Duration = Duration::from_secs(600);
pub const REQUEST_LEASE_TTL_S: u32 = 120;
/// Often, as the end of a sync session also gives the lease back.
const LEASE_RENEW_EVERY: Duration = Duration::from_secs(10);

#[derive(Debug, Clone, Serialize, Deserialize)]
struct HostRecord {
    /// Id of the agent token it waits with.
    id: String,
    name: String,
    last_seen: u64,
    expires_at: u64,
}

#[derive(Debug, Default)]
struct Presence {
    waiting: usize,
    left_at: Option<Instant>,
}

impl Presence {
    fn connected(&self) -> bool {
        self.waiting > 0 || self.left_at.is_some_and(|t| t.elapsed() < RECONNECT_GRACE)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum RequestState {
    /// Pressed on the device; no app has taken it yet.
    Waiting,
    Syncing,
    /// The app asks something on the computer.
    Confirm,
    Done,
    Failed,
}

impl RequestState {
    fn ended(self) -> bool {
        matches!(self, RequestState::Done | RequestState::Failed)
    }
}

#[derive(Debug, Clone)]
struct SyncRequest {
    id: String,
    host_id: String,
    name: String,
    state: RequestState,
    /// Set by this service for `Failed`: no_answer | lost | storage |
    /// cancelled | revoked | app.
    reason: &'static str,
    message: String,
    done: u32,
    total: u32,
    state_since: Instant,
    heard_at: Instant,
    lease_at: Option<Instant>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum ReportError {
    NotFound,
    Ended,
}

/// What the janitor has to do about the device's sleep.
#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub enum LeaseStep {
    None,
    Renew,
    /// The request ended: let the usual check release the lease.
    HandBack,
}

pub struct SyncRequests {
    path: PathBuf,
    hosts: Vec<HostRecord>,
    presence: HashMap<String, Presence>,
    request: Option<SyncRequest>,
    lease_owed: bool,
    closing: bool,
    /// Wakes waiting apps.
    wake: Arc<Notify>,
    /// Wakes the task that tells musicosd.
    changed: Arc<Notify>,
}

fn clip(raw: &str, max: usize) -> String {
    let mut out = String::new();
    for c in raw.trim().chars().filter(|c| !c.is_control()) {
        if out.len() + c.len_utf8() > max {
            break;
        }
        out.push(c);
    }
    out
}

impl SyncRequests {
    pub fn load(data_dir: PathBuf) -> Self {
        let path = data_dir.join("sync_hosts.json");
        let mut hosts: Vec<HostRecord> = fs::read_to_string(&path)
            .ok()
            .and_then(|raw| serde_json::from_str(&raw).ok())
            .unwrap_or_default();
        hosts.truncate(MAX_HOSTS);
        Self {
            path,
            hosts,
            presence: HashMap::new(),
            request: None,
            lease_owed: false,
            closing: false,
            wake: Arc::new(Notify::new()),
            changed: Arc::new(Notify::new()),
        }
    }

    pub fn wake_handle(&self) -> Arc<Notify> {
        Arc::clone(&self.wake)
    }

    pub fn changed_handle(&self) -> Arc<Notify> {
        Arc::clone(&self.changed)
    }

    fn persist(&self) {
        let Ok(body) = serde_json::to_vec_pretty(&self.hosts) else {
            return;
        };
        let tmp = self.path.with_extension("json.tmp");
        let file = OpenOptions::new()
            .create(true)
            .write(true)
            .truncate(true)
            .mode(0o600)
            .open(&tmp);
        if let Ok(mut f) = file
            && f.write_all(&body).is_ok()
            && f.sync_all().is_ok()
        {
            let _ = fs::rename(&tmp, &self.path);
        }
    }

    fn connected(&self, id: &str) -> bool {
        self.presence.get(id).is_some_and(Presence::connected)
    }

    /// An app that took the request does not wait while it syncs.
    fn works(&self, id: &str) -> bool {
        self.request.as_ref().is_some_and(|r| {
            r.host_id == id && !r.state.ended() && r.state != RequestState::Waiting
        })
    }

    /// An app started to wait.
    pub fn arrive(&mut self, id: &str, name: &str, expires_at: u64) {
        let name = match clip(name, MAX_NAME_BYTES) {
            n if n.is_empty() => "unnamed".to_string(),
            n => n,
        };
        let known = self
            .hosts
            .iter()
            .any(|h| h.id == id && h.name == name && h.expires_at == expires_at);
        if !known {
            // The same app paired again gets a new token id.
            let gone: Vec<String> = self
                .hosts
                .iter()
                .filter(|h| h.id == id || (h.name == name && !self.connected(&h.id)))
                .map(|h| h.id.clone())
                .collect();
            self.hosts.retain(|h| !gone.contains(&h.id));
            while self.hosts.len() >= MAX_HOSTS {
                let oldest = self
                    .hosts
                    .iter()
                    .enumerate()
                    .min_by_key(|(_, h)| (self.connected(&h.id), h.last_seen))
                    .map(|(i, _)| i)
                    .unwrap_or(0);
                self.hosts.remove(oldest);
            }
            self.hosts.push(HostRecord {
                id: id.to_string(),
                name,
                last_seen: unix_now(),
                expires_at,
            });
            self.persist();
        }
        self.presence.entry(id.to_string()).or_default().waiting += 1;
        self.changed.notify_one();
    }

    /// A wait ended, answered or not.
    pub fn leave(&mut self, id: &str) {
        let p = self.presence.entry(id.to_string()).or_default();
        p.waiting = p.waiting.saturating_sub(1);
        p.left_at = Some(Instant::now());
        if let Some(h) = self.hosts.iter_mut().find(|h| h.id == id) {
            h.last_seen = unix_now();
        }
    }

    /// The request waiting for this app. Repeated until the app reports, as an
    /// answer can get lost on the way.
    pub fn pending_for(&self, id: &str) -> Option<String> {
        self.request
            .as_ref()
            .filter(|r| r.host_id == id && r.state == RequestState::Waiting)
            .map(|r| r.id.clone())
    }

    /// Sync was pressed on the device. False when one is still running, or the
    /// app is not known.
    pub fn start(&mut self, host_id: &str) -> bool {
        if self.active() {
            return false;
        }
        let Some(name) = self
            .hosts
            .iter()
            .find(|h| h.id == host_id)
            .map(|h| h.name.clone())
        else {
            return false;
        };
        let Ok(id) = random_hex_id() else {
            return false;
        };
        let now = Instant::now();
        self.request = Some(SyncRequest {
            id,
            host_id: host_id.to_string(),
            name,
            state: RequestState::Waiting,
            reason: "",
            message: String::new(),
            done: 0,
            total: 0,
            state_since: now,
            heard_at: now,
            lease_at: None,
        });
        self.wake.notify_waiters();
        self.changed.notify_one();
        true
    }

    pub fn active(&self) -> bool {
        self.request.as_ref().is_some_and(|r| !r.state.ended())
    }

    /// Ends the current request from this side.
    pub fn fail(&mut self, reason: &'static str) {
        if let Some(r) = self.request.as_mut().filter(|r| !r.state.ended()) {
            r.state = RequestState::Failed;
            r.reason = reason;
            r.message.clear();
            r.state_since = Instant::now();
            self.lease_owed = true;
            self.changed.notify_one();
        }
    }

    pub fn report(
        &mut self,
        host_id: &str,
        request_id: &str,
        body: &ReportBody,
    ) -> Result<(), ReportError> {
        let r = self
            .request
            .as_mut()
            .filter(|r| r.id == request_id && r.host_id == host_id)
            .ok_or(ReportError::NotFound)?;
        if r.state.ended() {
            return Err(ReportError::Ended);
        }
        let state = body.state.into();
        let now = Instant::now();
        if r.state != state {
            r.state_since = now;
        }
        r.heard_at = now;
        r.state = state;
        r.reason = if state == RequestState::Failed { "app" } else { "" };
        r.message = clip(body.message.as_deref().unwrap_or(""), MAX_MESSAGE_BYTES);
        r.total = body.total.unwrap_or(0).min(9_999_999);
        r.done = body.done.unwrap_or(0).min(r.total);
        if state.ended() {
            self.lease_owed = true;
        }
        self.changed.notify_one();
        Ok(())
    }

    /// Any authenticated call of the app shows that it is still there.
    pub fn heard(&mut self, host_id: &str) {
        if let Some(r) = self.request.as_mut()
            && r.host_id == host_id
        {
            r.heard_at = Instant::now();
        }
    }

    /// Every 2 s: forgets revoked apps and ends requests nobody works on.
    pub fn maintain(&mut self, standing: impl Fn(&str) -> AgentStanding) -> LeaseStep {
        let now = Instant::now();
        let now_unix = unix_now();
        let before = self.hosts.len();
        // An expired approval stays listed, so the device can say what to do.
        self.hosts.retain(|h| {
            h.expires_at <= now_unix || standing(&h.id) == AgentStanding::Valid
        });
        if self.hosts.len() != before {
            self.persist();
            self.changed.notify_one();
        }
        let hosts = &self.hosts;
        self.presence
            .retain(|id, p| p.waiting > 0 || hosts.iter().any(|h| h.id == *id));

        let verdict = self.request.as_ref().and_then(|r| {
            let in_state = now.duration_since(r.state_since);
            if r.state.ended() {
                None
            } else if !hosts.iter().any(|h| h.id == r.host_id) {
                Some("revoked")
            } else if r.state == RequestState::Waiting {
                (in_state >= PICKUP_TIMEOUT).then_some("no_answer")
            } else if r.state == RequestState::Confirm && in_state >= CONFIRM_TIMEOUT {
                Some("no_answer")
            } else {
                (now.duration_since(r.heard_at) >= SILENCE_TIMEOUT).then_some("lost")
            }
        });
        if let Some(reason) = verdict {
            self.fail(reason);
        }

        if let Some(r) = self.request.as_mut().filter(|r| !r.state.ended()) {
            if r.lease_at.is_none_or(|t| t.elapsed() >= LEASE_RENEW_EVERY) {
                r.lease_at = Some(now);
                return LeaseStep::Renew;
            }
            return LeaseStep::None;
        }
        if std::mem::take(&mut self.lease_owed) {
            return LeaseStep::HandBack;
        }
        LeaseStep::None
    }

    /// `web.revoke_all`: also forgets apps whose approval had run out.
    pub fn forget_all(&mut self) {
        self.fail("revoked");
        self.hosts.clear();
        self.persist();
        self.wake.notify_waiters();
        self.changed.notify_one();
    }

    /// Lets waiting apps go, so that a stop does not have to wait for them.
    /// Also saves when each app was last seen: a wait alone writes nothing.
    pub fn close(&mut self) {
        self.closing = true;
        self.wake.notify_waiters();
        let now = unix_now();
        for h in &mut self.hosts {
            if self.presence.get(&h.id).is_some_and(Presence::connected) {
                h.last_seen = now;
            }
        }
        if !self.hosts.is_empty() {
            self.persist();
        }
    }

    /// Parameters of `web.sync_hosts`. The time is left out for connected apps:
    /// it would change with every wait.
    pub fn report_doc(&self) -> Value {
        let now = unix_now();
        let mut hosts: Vec<(&HostRecord, bool)> = self
            .hosts
            .iter()
            .map(|h| (h, self.connected(&h.id) || self.works(&h.id)))
            .collect();
        hosts.sort_by_key(|(h, on)| (!on, std::cmp::Reverse(h.last_seen), h.name.clone()));
        let hosts: Vec<Value> = hosts
            .iter()
            .map(|(h, on)| {
                let expired = h.expires_at <= now;
                json!({
                    "id": h.id,
                    "name": h.name,
                    "ready": i32::from(*on && !expired),
                    "expired": i32::from(expired),
                    "last_seen": if *on { 0 } else { h.last_seen },
                })
            })
            .collect();
        let request = self.request.as_ref().map(|r| {
            json!({
                "host_id": r.host_id,
                "name": r.name,
                "state": r.state,
                "reason": r.reason,
                "message": r.message,
                "done": r.done,
                "total": r.total,
            })
        });
        json!({ "hosts": hosts, "request": request })
    }

    #[cfg(test)]
    pub fn age_request(&mut self, by: Duration) {
        if let Some(r) = self.request.as_mut() {
            r.state_since -= by;
            r.heard_at -= by;
        }
    }
}

/// `web.sync_request` from musicosd: the user pressed Sync or Cancel.
pub fn on_device_event(state: &Arc<AppState>, data: &Value) {
    let host = data.get("host_id").and_then(Value::as_str).unwrap_or("");
    let mut reqs = state.sync_requests.lock().unwrap();
    match data.get("action").and_then(Value::as_str) {
        Some("start") => {
            let _ = reqs.start(host);
        }
        Some("cancel") => reqs.fail("cancelled"),
        _ => {}
    }
}

/// Tells musicosd about apps and the request, at most once a second and only
/// what changed.
pub async fn publish_loop(
    state: Arc<AppState>,
    mut shutdown: tokio::sync::watch::Receiver<bool>,
) {
    let changed = state.sync_requests.lock().unwrap().changed_handle();
    let mut sent = Value::Null;
    let mut link = 0;
    loop {
        tokio::select! {
            _ = changed.notified() => {}
            // Also notices an app that left without a word.
            _ = tokio::time::sleep(Duration::from_secs(2)) => {}
            _ = shutdown.wait_for(|&stop| stop) => return,
        }
        let doc = state.sync_requests.lock().unwrap().report_doc();
        let now_link = state.rpc_link.load(std::sync::atomic::Ordering::SeqCst);
        // Link 0: never connected to musicosd.
        if now_link == 0 || (doc == sent && now_link == link) {
            continue;
        }
        let rpc = state.rpc_handle();
        // A refusal would be the same again; a lost connection would not.
        let told = rpc.call("web.sync_hosts", doc.clone(), false).await;
        if matches!(told, Ok(_) | Err(RpcBridgeError::Rejected(_))) {
            sent = doc;
            link = now_link;
        }
        tokio::select! {
            _ = tokio::time::sleep(Duration::from_secs(1)) => {}
            _ = shutdown.wait_for(|&stop| stop) => return,
        }
    }
}

#[derive(Debug, Deserialize)]
pub struct WaitBody {
    /// Shown on the device, such as "Desktop Sync (Studio)". Without it,
    /// the name the app was paired under.
    #[serde(default)]
    pub name: Option<String>,
    #[serde(default)]
    pub timeout_s: Option<u64>,
}

#[derive(Debug, Clone, Copy, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ReportedState {
    Syncing,
    Confirm,
    Done,
    Failed,
}

impl From<ReportedState> for RequestState {
    fn from(s: ReportedState) -> Self {
        match s {
            ReportedState::Syncing => RequestState::Syncing,
            ReportedState::Confirm => RequestState::Confirm,
            ReportedState::Done => RequestState::Done,
            ReportedState::Failed => RequestState::Failed,
        }
    }
}

#[derive(Debug, Deserialize)]
pub struct ReportBody {
    pub state: ReportedState,
    #[serde(default)]
    pub message: Option<String>,
    #[serde(default)]
    pub done: Option<u32>,
    #[serde(default)]
    pub total: Option<u32>,
}

fn sync_app(state: &AppState, headers: &HeaderMap) -> Result<AuthContext, Response> {
    let ctx = authenticate_scoped(state, headers, Scope::Write, true)?;
    if ctx.kind != CredentialKind::Agent {
        return Err(json_err(
            StatusCode::FORBIDDEN,
            "agent_required",
            "only a paired app can answer sync requests",
        ));
    }
    Ok(ctx)
}

/// Counts the app as connected until the answer is sent or the connection drops.
struct Waiting {
    state: Arc<AppState>,
    id: String,
}

impl Drop for Waiting {
    fn drop(&mut self) {
        if let Ok(mut r) = self.state.sync_requests.lock() {
            r.leave(&self.id);
        }
    }
}

pub async fn post_wait(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<WaitBody>,
) -> Response {
    let ctx = match sync_app(&state, &headers) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let expires_at = state
        .auth
        .lock()
        .unwrap()
        .agent_expiry(&ctx.session_id)
        .unwrap_or(0);
    let wake = {
        let mut reqs = state.sync_requests.lock().unwrap();
        reqs.arrive(
            &ctx.session_id,
            body.name.as_deref().unwrap_or(&ctx.label),
            expires_at,
        );
        reqs.wake_handle()
    };
    let guard = Waiting {
        state: Arc::clone(&state),
        id: ctx.session_id.clone(),
    };
    let wait = Duration::from_secs(body.timeout_s.unwrap_or(WAIT_DEFAULT_S).clamp(1, WAIT_MAX_S));
    let deadline = tokio::time::Instant::now() + wait;

    let request = loop {
        let mut woken = std::pin::pin!(wake.notified());
        // Listen before looking, or a press in between would be missed.
        woken.as_mut().enable();
        {
            // The approval may have been taken back during the wait.
            let standing = state.auth.lock().unwrap().agent_standing(&guard.id);
            if standing != AgentStanding::Valid {
                break None;
            }
            let reqs = state.sync_requests.lock().unwrap();
            if let Some(id) = reqs.pending_for(&guard.id) {
                break Some(id);
            }
            if reqs.closing {
                break None;
            }
        }
        if tokio::time::timeout_at(deadline, woken).await.is_err() {
            break None;
        }
    };
    let request = request.map(|id| json!({ "id": id }));
    (StatusCode::OK, axum::Json(json!({ "request": request }))).into_response()
}

pub async fn post_report(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<ReportBody>,
) -> Response {
    let ctx = match sync_app(&state, &headers) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let res = state
        .sync_requests
        .lock()
        .unwrap()
        .report(&ctx.session_id, &id, &body);
    match res {
        Ok(()) => (StatusCode::OK, axum::Json(json!({ "ok": true }))).into_response(),
        Err(ReportError::NotFound) => {
            json_err(StatusCode::NOT_FOUND, "not_found", "no such sync request")
        }
        Err(ReportError::Ended) => json_err(
            StatusCode::GONE,
            "request_ended",
            "the request was cancelled or has ended; stop this sync",
        ),
    }
}

pub fn new_shared(data_dir: PathBuf) -> Mutex<SyncRequests> {
    Mutex::new(SyncRequests::load(data_dir))
}

#[cfg(test)]
mod tests {
    use super::*;

    const FAR: u64 = u64::MAX / 2;

    fn fresh() -> SyncRequests {
        let dir = std::env::temp_dir().join(format!("webd-sync-req-{}", random_hex_id().unwrap()));
        fs::create_dir_all(&dir).unwrap();
        SyncRequests::load(dir)
    }

    fn valid(_: &str) -> AgentStanding {
        AgentStanding::Valid
    }

    fn say(state: ReportedState) -> ReportBody {
        ReportBody { state, message: None, done: None, total: None }
    }

    fn reason(r: &SyncRequests) -> String {
        r.report_doc()["request"]["reason"].as_str().unwrap().to_string()
    }

    #[test]
    fn apps_are_kept_and_the_same_app_replaces_itself() {
        let mut r = fresh();
        r.arrive("a", "Desktop Sync (Mac)", FAR);
        r.leave("a");
        r.arrive("b", "Desktop Sync (PC)", FAR);
        // Paired again: a new id under the old name.
        r.presence.get_mut("a").unwrap().left_at = None;
        r.arrive("c", "Desktop Sync (Mac)", FAR);
        let again = SyncRequests::load(r.path.parent().unwrap().to_path_buf());
        let ids: Vec<&str> = again.hosts.iter().map(|h| h.id.as_str()).collect();
        assert_eq!(ids, ["b", "c"]);
        // After a restart nobody is connected, and the time shows.
        let doc = again.report_doc();
        assert_eq!(doc["hosts"][0]["ready"], 0);
        assert!(doc["hosts"][0]["last_seen"].as_u64().unwrap() > 0);
    }

    #[test]
    fn a_stop_saves_when_apps_were_last_seen() {
        let mut r = fresh();
        r.arrive("here", "Here", FAR);
        r.arrive("away", "Away", FAR);
        r.hosts[0].last_seen = 5;
        r.presence.remove("away");
        r.hosts[1].last_seen = 7;
        r.close();
        let again = SyncRequests::load(r.path.parent().unwrap().to_path_buf());
        assert!(again.hosts[0].last_seen > 7, "connected until the stop");
        assert_eq!(again.hosts[1].last_seen, 7);
    }

    #[test]
    fn the_list_is_bounded_and_drops_the_oldest_that_is_away() {
        let mut r = fresh();
        for i in 0..MAX_HOSTS + 3 {
            r.arrive(&format!("id{i}"), &format!("App {i}"), FAR);
            if i == 1 {
                r.leave("id1");
                r.presence.get_mut("id1").unwrap().left_at = None;
            }
        }
        assert_eq!(r.hosts.len(), MAX_HOSTS);
        assert!(!r.hosts.iter().any(|h| h.id == "id1"));
    }

    #[test]
    fn long_names_are_cut_between_characters() {
        let mut r = fresh();
        r.arrive("a", &format!("x{}", "音".repeat(60)), FAR);
        let name = &r.hosts[0].name;
        assert!(name.len() <= MAX_NAME_BYTES && name.ends_with('音'));
        r.arrive("b", "\u{7}\n ", FAR);
        assert_eq!(r.hosts[1].name, "unnamed");
    }

    #[test]
    fn a_request_goes_to_its_app_only_and_ends_once() {
        let mut r = fresh();
        r.arrive("a", "A", FAR);
        r.arrive("b", "B", FAR);
        assert!(!r.start("nobody"));
        assert!(r.start("a"));
        assert!(!r.start("b"), "one at a time");
        assert_eq!(r.pending_for("b"), None);
        let id = r.pending_for("a").unwrap();
        assert_eq!(r.report("b", &id, &say(ReportedState::Done)), Err(ReportError::NotFound));
        r.report("a", &id, &say(ReportedState::Syncing)).unwrap();
        assert_eq!(r.pending_for("a"), None, "taken");
        r.leave("a");
        r.presence.get_mut("a").unwrap().left_at = None;
        assert_eq!(r.report_doc()["hosts"][0]["ready"], 1, "busy, not away");
        r.report("a", &id, &say(ReportedState::Done)).unwrap();
        assert_eq!(r.report("a", &id, &say(ReportedState::Syncing)), Err(ReportError::Ended));
        assert!(r.start("b"), "a new one after the end");
    }

    #[test]
    fn cancelling_tells_the_app_with_its_next_report() {
        let mut r = fresh();
        r.arrive("a", "A", FAR);
        r.start("a");
        let id = r.pending_for("a").unwrap();
        r.report("a", &id, &say(ReportedState::Syncing)).unwrap();
        r.fail("cancelled");
        assert_eq!(r.report("a", &id, &say(ReportedState::Syncing)), Err(ReportError::Ended));
        assert_eq!(reason(&r), "cancelled");
    }

    #[test]
    fn requests_time_out_by_state() {
        let cases = [
            (None, PICKUP_TIMEOUT, "no_answer"),
            (Some(ReportedState::Syncing), SILENCE_TIMEOUT, "lost"),
            (Some(ReportedState::Confirm), CONFIRM_TIMEOUT, "no_answer"),
        ];
        for (state, limit, want) in cases {
            let mut r = fresh();
            r.arrive("a", "A", FAR);
            r.start("a");
            if let Some(s) = state {
                let id = r.pending_for("a").unwrap();
                r.report("a", &id, &say(s)).unwrap();
            }
            assert_eq!(r.maintain(valid), LeaseStep::Renew);
            r.age_request(limit - Duration::from_secs(1));
            r.heard("a");
            r.maintain(valid);
            assert!(r.active(), "{want} too early");
            r.age_request(limit);
            assert_eq!(r.maintain(valid), LeaseStep::HandBack);
            assert_eq!(reason(&r), want);
            assert_eq!(r.maintain(valid), LeaseStep::None);
        }
    }

    #[test]
    fn revoked_apps_go_and_expired_ones_stay_marked() {
        let mut r = fresh();
        r.arrive("old", "Old", 5);
        r.arrive("a", "A", FAR);
        r.start("a");
        r.maintain(|_| AgentStanding::Gone);
        assert_eq!(reason(&r), "revoked");
        let doc = r.report_doc();
        assert_eq!(doc["hosts"].as_array().unwrap().len(), 1);
        assert_eq!((&doc["hosts"][0]["expired"], &doc["hosts"][0]["ready"]), (&json!(1), &json!(0)));
        r.forget_all();
        assert_eq!(r.report_doc()["hosts"], json!([]));
    }

    #[test]
    fn progress_never_exceeds_its_total() {
        let mut r = fresh();
        r.arrive("a", "A", FAR);
        r.start("a");
        let id = r.pending_for("a").unwrap();
        let body = ReportBody { done: Some(9), total: Some(4), message: Some("m".repeat(500)), ..say(ReportedState::Syncing) };
        r.report("a", &id, &body).unwrap();
        let q = &r.report_doc()["request"];
        assert_eq!((&q["done"], &q["total"]), (&json!(4), &json!(4)));
        assert_eq!(q["message"].as_str().unwrap().len(), MAX_MESSAGE_BYTES);
    }
}
