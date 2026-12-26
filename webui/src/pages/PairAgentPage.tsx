import { useEffect, useState, type FormEvent } from "react";
import { useNavigate, useSearchParams } from "react-router";
import { Check, RefreshCw, ShieldCheck } from "lucide-react";
import { api, ApiError, type PendingAgentInfo, type Scope } from "../api/client";
import { useI18n } from "../i18n";

const AGENT_SCOPES: Scope[] = ["read", "write", "delete", "control"];

export function PairAgentPage() {
  const { t, localizeToken } = useI18n();
  const [params] = useSearchParams();
  const navigate = useNavigate();

  const [code, setCode] = useState(() => params.get("code") ?? "");
  const [pending, setPending] = useState<PendingAgentInfo | null>(null);
  const [scopes, setScopes] = useState<Scope[]>(["read", "write"]);
  const [loading, setLoading] = useState(false);
  const [confirmId, setConfirmId] = useState<string | null>(null);
  const [approvalState, setApprovalState] = useState<
    "idle" | "awaiting_device" | "approved" | "denied" | "expired"
  >("idle");
  const [error, setError] = useState<string | null>(null);

  const lookup = async (rawCode: string) => {
    const clean = rawCode.trim();
    if (!clean) return;
    setLoading(true);
    setError(null);
    try {
      const info = await api.lookupAgentPending(clean);
      setPending(info);
      const valid = info.requested_scopes.filter((s) =>
        AGENT_SCOPES.includes(s)
      );
      setScopes(valid.length > 0 ? valid : ["read"]);
    } catch (err) {
      setPending(null);
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("pairAgent.lookupFailed")
      );
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    const initial = params.get("code");
    if (initial) {
      void lookup(initial);
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  useEffect(() => {
    if (!confirmId || approvalState !== "awaiting_device") return;
    let alive = true;
    const timer = window.setInterval(async () => {
      try {
        const res = await api.pollAgentApproval(confirmId);
        if (!alive) return;
        if (res.status === "approved") {
          setApprovalState("approved");
        } else if (res.status === "denied") {
          setApprovalState("denied");
        } else if (res.status === "expired") {
          setApprovalState("expired");
        }
      } catch {
        // Keep polling until terminal or unmount.
      }
    }, 1500);
    return () => {
      alive = false;
      window.clearInterval(timer);
    };
  }, [confirmId, approvalState]);

  const toggleScope = (sc: Scope) => {
    setScopes((prev) =>
      prev.includes(sc) ? prev.filter((x) => x !== sc) : [...prev, sc]
    );
  };

  const handleLookupSubmit = (e: FormEvent) => {
    e.preventDefault();
    void lookup(code);
  };

  const handleApprove = async () => {
    if (!code.trim() || scopes.length === 0) return;
    setLoading(true);
    setError(null);
    try {
      const res = await api.approveAgent(code.trim(), scopes);
      setConfirmId(res.confirmation_id);
      setApprovalState(
        res.status === "approved" ? "approved" : "awaiting_device"
      );
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("pairAgent.approveFailed")
      );
    } finally {
      setLoading(false);
    }
  };

  return (
    <div className="page-stack" style={{ maxWidth: 520 }}>
      <section className="card">
        <div className="card-header">
          <h3 className="card-title">{t("pairAgent.title")}</h3>
          <ShieldCheck size={15} style={{ color: "var(--c-accent)" }} />
        </div>

        <form className="toolbar" onSubmit={handleLookupSubmit}>
          <input
            className="input mono"
            style={{ flex: 1, minWidth: 160 }}
            placeholder={t("pairAgent.codePlaceholder")}
            value={code}
            onChange={(e) => setCode(e.target.value)}
            maxLength={12}
          />
          <button type="submit" className="btn" disabled={loading || !code.trim()}>
            {t("pairAgent.lookup")}
          </button>
        </form>

        {error && (
          <div className="banner banner-warn" style={{ marginTop: 12 }}>
            {error}
          </div>
        )}

        {pending && (
          <div className="page-stack" style={{ marginTop: 14 }}>
            <div className="kv-list">
              <div className="kv-row">
                <span className="kv-label">{t("pairAgent.client")}</span>
                <span className="kv-val">{pending.name}</span>
              </div>
              <div className="kv-row">
                <span className="kv-label">{t("pairAgent.code")}</span>
                <span className="kv-val mono">{pending.user_code}</span>
              </div>
            </div>

            <div className="field">
              <span className="field-label">{t("pairAgent.grantScopes")}</span>
              <div className="scope-grid">
                {AGENT_SCOPES.map((sc) => {
                  const checked = scopes.includes(sc);
                  return (
                    <label
                      key={sc}
                      className={`scope-box${checked ? " checked" : ""}`}
                    >
                      <input
                        type="checkbox"
                        checked={checked}
                        onChange={() => toggleScope(sc)}
                      />
                      <span className="mono">{sc}</span>
                    </label>
                  );
                })}
              </div>
            </div>

            {approvalState === "awaiting_device" && (
              <div className="banner banner-accent">
                <span style={{ display: "inline-flex", alignItems: "center", gap: 8 }}>
                  <RefreshCw size={14} className="spin" />
                  {t("security.confirmOnWalkman")}
                </span>
              </div>
            )}

            {approvalState === "approved" && (
              <div className="banner banner-ok">
                <span style={{ display: "inline-flex", alignItems: "center", gap: 8 }}>
                  <Check size={14} />
                  {t("pairAgent.approved")}
                </span>
                <button
                  type="button"
                  className="btn btn-sm"
                  onClick={() => navigate("/security")}
                >
                  {t("pairAgent.viewCredentials")}
                </button>
              </div>
            )}

            {(approvalState === "denied" || approvalState === "expired") && (
              <div className="banner banner-warn">
                {approvalState === "denied"
                  ? t("pairAgent.denied")
                  : t("pairAgent.expired")}
              </div>
            )}

            {approvalState === "idle" && (
              <button
                type="button"
                className="btn btn-primary"
                disabled={loading || scopes.length === 0}
                onClick={handleApprove}
              >
                {t("pairAgent.approveAuth")}
              </button>
            )}
          </div>
        )}
      </section>
    </div>
  );
}
