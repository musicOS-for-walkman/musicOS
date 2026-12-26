import { useCallback, useEffect, useState, type FormEvent } from "react";
import { useNavigate } from "react-router";
import {
  Check,
  Copy,
  KeyRound,
  LogOut,
  RefreshCw,
  ShieldCheck,
  Trash2,
} from "lucide-react";
import {
  api,
  ApiError,
  type PublicSession,
  type Scope,
} from "../api/client";
import { useAuth } from "../context/AuthContext";
import { formatEpoch } from "../utils/format";

const TOKEN_SCOPES: Scope[] = ["read", "write", "delete", "control"];

const DEMO_SESSIONS: PublicSession[] = [
  {
    id: "sess_current",
    kind: "browser",
    label: "Firefox · Linux",
    scopes: ["read", "write", "delete", "manage"],
    created_at: 1766500000,
    last_used_at: 1766595000,
    expires_at: 1769180000,
    persistent: true,
  },
  {
    id: "tok_beets",
    kind: "agent",
    label: "beets-sync",
    scopes: ["read", "write"],
    created_at: 1766400000,
    last_used_at: 1766592000,
    expires_at: 1768990000,
    persistent: true,
  },
];

export function SecurityPage() {
  const { me, demoMode, logout } = useAuth();
  const navigate = useNavigate();

  const [sessions, setSessions] = useState<PublicSession[]>([]);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const [tokenName, setTokenName] = useState("");
  const [tokenScopes, setTokenScopes] = useState<Scope[]>(["read", "write"]);
  const [creating, setCreating] = useState(false);
  const [pendingConfirmId, setPendingConfirmId] = useState<string | null>(null);
  const [issuedToken, setIssuedToken] = useState<string | null>(null);
  const [copied, setCopied] = useState(false);

  const loadSessions = useCallback(async () => {
    if (demoMode) {
      setSessions(DEMO_SESSIONS);
      return;
    }
    setLoading(true);
    setError(null);
    try {
      const res = await api.listSessions();
      setSessions(res.sessions);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "加载失败");
    } finally {
      setLoading(false);
    }
  }, [demoMode]);

  useEffect(() => {
    void loadSessions();
  }, [loadSessions]);

  useEffect(() => {
    if (!pendingConfirmId || demoMode) return;
    let alive = true;
    const timer = window.setInterval(async () => {
      try {
        const res = await api.pollManualToken(pendingConfirmId);
        if (!alive) return;
        if (res.status === "approved") {
          setIssuedToken(res.token);
          setPendingConfirmId(null);
          void loadSessions();
        }
      } catch (err) {
        if (!alive) return;
        setPendingConfirmId(null);
        setError(err instanceof ApiError ? err.message : "设备确认已拒绝或超时");
      }
    }, 1500);
    return () => {
      alive = false;
      window.clearInterval(timer);
    };
  }, [pendingConfirmId, demoMode, loadSessions]);

  const toggleScope = (sc: Scope) => {
    setTokenScopes((prev) =>
      prev.includes(sc) ? prev.filter((x) => x !== sc) : [...prev, sc]
    );
  };

  const handleCreateToken = async (e: FormEvent) => {
    e.preventDefault();
    const clean = tokenName.trim();
    if (!clean || tokenScopes.length === 0 || demoMode) return;
    setCreating(true);
    setError(null);
    setIssuedToken(null);
    try {
      const res = await api.createManualToken(clean, tokenScopes);
      setTokenName("");
      if ("token" in res) {
        setIssuedToken(res.token);
        void loadSessions();
      } else {
        setPendingConfirmId(res.confirmation_id);
      }
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "签发失败");
    } finally {
      setCreating(false);
    }
  };

  const handleRevoke = async (id: string) => {
    if (demoMode) return;
    setError(null);
    try {
      await api.revokeSession(id);
      if (me?.session_id === id) {
        await logout();
        navigate("/pair", { replace: true });
        return;
      }
      void loadSessions();
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "吊销失败");
    }
  };

  const handleLogout = async () => {
    await logout();
    navigate("/pair", { replace: true });
  };

  const copyText = async (text: string) => {
    try {
      await navigator.clipboard.writeText(text);
      setCopied(true);
      window.setTimeout(() => setCopied(false), 1500);
    } catch {
      // Clipboard API may be unavailable on non-HTTPS origins.
    }
  };

  const mcpUrl = `${window.location.origin}/mcp`;
  const mcpSnippet = JSON.stringify(
    {
      mcpServers: {
        walkman: {
          url: mcpUrl,
          headers: {
            Authorization: `Bearer ${issuedToken ?? "wmk_<your_token>"}`,
          },
        },
      },
    },
    null,
    2
  );

  return (
    <div className="page-stack">
      <div className="toolbar">
        <div className="toolbar-group">
          <button
            type="button"
            className="btn"
            onClick={() => navigate("/pair-agent")}
          >
            <ShieldCheck size={14} />
            审批 Agent 配对码
          </button>
        </div>
        {!demoMode && (
          <button
            type="button"
            className="btn btn-danger"
            onClick={() => void handleLogout()}
          >
            <LogOut size={14} />
            退出当前会话
          </button>
        )}
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      {/* Sessions Table */}
      <section className="table-card">
        <div
          className="toolbar"
          style={{ padding: "12px 16px", borderBottom: "1px solid var(--c-line-soft)" }}
        >
          <h3 className="card-title">活跃会话与令牌 ({sessions.length})</h3>
          <button
            type="button"
            className="btn btn-sm btn-ghost"
            onClick={() => void loadSessions()}
          >
            <RefreshCw size={13} className={loading ? "spin" : undefined} />
            刷新
          </button>
        </div>

        <div className="table-scroll">
          <table className="data-table">
            <thead>
              <tr>
                <th>名称</th>
                <th>类型</th>
                <th>权限</th>
                <th className="cell-right">最近使用</th>
                <th className="cell-right">过期</th>
                <th className="cell-right">操作</th>
              </tr>
            </thead>
            <tbody>
              {sessions.length === 0 ? (
                <tr>
                  <td colSpan={6} className="empty-state">
                    暂无会话
                  </td>
                </tr>
              ) : (
                sessions.map((s) => {
                  const isCurrent = me?.session_id === s.id;
                  return (
                    <tr key={s.id}>
                      <td>
                        <div className="cell-main">
                          <span>{s.label}</span>
                          {isCurrent && <span className="pill pill-accent">当前</span>}
                        </div>
                      </td>
                      <td>
                        <span className="pill mono">
                          {s.kind === "browser" ? "Web" : "Bearer"}
                        </span>
                      </td>
                      <td className="mono" style={{ fontSize: 12, color: "var(--c-dim)" }}>
                        {s.scopes.join(", ")}
                      </td>
                      <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                        {formatEpoch(s.last_used_at)}
                      </td>
                      <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                        {formatEpoch(s.expires_at)}
                      </td>
                      <td className="cell-right">
                        <button
                          type="button"
                          className="btn btn-sm btn-ghost"
                          onClick={() => void handleRevoke(s.id)}
                          disabled={demoMode}
                          title="吊销"
                        >
                          <Trash2 size={13} />
                          吊销
                        </button>
                      </td>
                    </tr>
                  );
                })
              )}
            </tbody>
          </table>
        </div>
      </section>

      {/* Manual Token + MCP Config */}
      <div className="home-grid">
        <section className="card">
          <div className="card-header">
            <h3 className="card-title">签发 Bearer Token</h3>
            <KeyRound size={15} style={{ color: "var(--c-accent)" }} />
          </div>

          <form className="page-stack" onSubmit={handleCreateToken}>
            <div className="field">
              <label className="field-label" htmlFor="tok-name">
                名称
              </label>
              <input
                id="tok-name"
                className="input"
                placeholder="beets / Claude Desktop / CLI"
                value={tokenName}
                onChange={(e) => setTokenName(e.target.value)}
                required
              />
            </div>

            <div className="field">
              <span className="field-label">权限</span>
              <div className="scope-grid">
                {TOKEN_SCOPES.map((sc) => {
                  const checked = tokenScopes.includes(sc);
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

            {pendingConfirmId && (
              <div className="banner banner-accent">
                <span style={{ display: "inline-flex", alignItems: "center", gap: 8 }}>
                  <RefreshCw size={14} className="spin" />
                  请在 Walkman 屏幕点击确认
                </span>
              </div>
            )}

            {issuedToken && (
              <div className="token-reveal">
                <div className="toolbar">
                  <span style={{ fontSize: 12, color: "var(--c-accent)" }}>
                    仅展示一次，请立即保存
                  </span>
                  <button
                    type="button"
                    className="btn btn-sm"
                    onClick={() => void copyText(issuedToken)}
                  >
                    {copied ? <Check size={13} /> : <Copy size={13} />}
                    {copied ? "已复制" : "复制"}
                  </button>
                </div>
                <code className="mono" style={{ fontSize: 12, wordBreak: "break-all" }}>
                  {issuedToken}
                </code>
              </div>
            )}

            <button
              type="submit"
              className="btn btn-primary"
              disabled={creating || !tokenName.trim() || tokenScopes.length === 0 || demoMode}
            >
              {creating ? "提交中…" : "生成 Token"}
            </button>
          </form>
        </section>

        <section className="card">
          <div className="card-header">
            <h3 className="card-title">MCP 配置</h3>
            <button
              type="button"
              className="btn btn-sm btn-ghost"
              onClick={() => void copyText(mcpSnippet)}
            >
              <Copy size={13} />
              复制 JSON
            </button>
          </div>
          <pre className="code-block">{mcpSnippet}</pre>
        </section>
      </div>
    </div>
  );
}
