//! Sliding-window rate limiter and auth failure lockout (ADR-0103 D3).

use std::collections::VecDeque;
use std::time::{Duration, Instant};

#[derive(Debug, Default)]
struct Window {
    hits: VecDeque<Instant>,
}

impl Window {
    fn check_and_record(&mut self, now: Instant, span: Duration, limit: usize) -> Result<(), u64> {
        while let Some(&front) = self.hits.front() {
            if now.saturating_duration_since(front) >= span {
                self.hits.pop_front();
            } else {
                break;
            }
        }
        if self.hits.len() >= limit {
            let oldest = self.hits.front().copied().unwrap_or(now);
            let wait = span
                .saturating_sub(now.saturating_duration_since(oldest))
                .as_secs()
                .max(1);
            return Err(wait);
        }
        self.hits.push_back(now);
        Ok(())
    }
}

#[derive(Debug, Default)]
pub struct RateLimiter {
    claim_min: Window,
    claim_hour: Window,
    agent_req_min: Window,
    agent_approve_min: Window,
    manual_token_min: Window,
    auth_failures: u32,
    lockout_until: Option<Instant>,
}

impl RateLimiter {
    pub fn check_lockout(&mut self, now: Instant) -> Result<(), u64> {
        if let Some(until) = self.lockout_until {
            if now < until {
                return Err(until.saturating_duration_since(now).as_secs().max(1));
            }
            self.lockout_until = None;
            self.auth_failures = 0;
        }
        Ok(())
    }

    pub fn record_auth_failure(&mut self, now: Instant) {
        self.auth_failures = self.auth_failures.saturating_add(1);
        if self.auth_failures >= 5 {
            self.lockout_until = Some(now + Duration::from_secs(15 * 60));
            self.auth_failures = 0;
        }
    }

    pub fn record_auth_success(&mut self) {
        self.auth_failures = 0;
    }

    pub fn allow_claim(&mut self, now: Instant) -> Result<(), u64> {
        self.check_lockout(now)?;
        self.claim_min
            .check_and_record(now, Duration::from_secs(60), 5)?;
        self.claim_hour
            .check_and_record(now, Duration::from_secs(3600), 20)?;
        Ok(())
    }

    pub fn allow_agent_request(&mut self, now: Instant) -> Result<(), u64> {
        self.check_lockout(now)?;
        self.agent_req_min
            .check_and_record(now, Duration::from_secs(60), 5)
    }

    pub fn allow_agent_approve(&mut self, now: Instant) -> Result<(), u64> {
        self.agent_approve_min
            .check_and_record(now, Duration::from_secs(60), 10)
    }

    pub fn allow_manual_token(&mut self, now: Instant) -> Result<(), u64> {
        self.manual_token_min
            .check_and_record(now, Duration::from_secs(60), 5)
    }
}
