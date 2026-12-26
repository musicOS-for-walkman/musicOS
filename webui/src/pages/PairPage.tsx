import { useState, type FormEvent } from "react";
import { Navigate, useNavigate, useSearchParams } from "react-router";
import { Disc3, Moon, Sun } from "lucide-react";
import { api, ApiError } from "../api/client";
import { useAuth } from "../context/AuthContext";
import type { ThemeMode } from "../components/AppShell";

interface PairPageProps {
  theme: ThemeMode;
  onToggleTheme: () => void;
}

function sanitizeNextPath(raw: string | null): string {
  if (!raw || !raw.startsWith("/") || raw.startsWith("//") || raw.startsWith("/pair")) {
    return "/";
  }
  return raw;
}

export function PairPage({ theme, onToggleTheme }: PairPageProps) {
  const { status, authenticated, demoMode, refreshAuth } = useAuth();
  const [params] = useSearchParams();
  const navigate = useNavigate();

  const [code, setCode] = useState(() => params.get("code") ?? "");
  const [label, setLabel] = useState("");
  const [remember, setRemember] = useState(true);
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const nextPath = sanitizeNextPath(params.get("next"));

  if (authenticated && !demoMode) {
    return <Navigate to={nextPath} replace />;
  }

  const handleSubmit = async (e: FormEvent) => {
    e.preventDefault();
    const clean = code.trim();
    if (!clean) return;
    setSubmitting(true);
    setError(null);
    try {
      await api.claimBrowser(clean, label.trim() || undefined, remember);
      await refreshAuth();
      navigate(nextPath, { replace: true });
    } catch (err) {
      if (err instanceof ApiError) {
        setError(err.message);
      } else {
        setError("连接失败");
      }
    } finally {
      setSubmitting(false);
    }
  };

  return (
    <div className="auth-center">
      <form className="auth-card" onSubmit={handleSubmit}>
        <div className="auth-head">
          <div className="auth-brand">
            <div className="brand-mark">
              <Disc3 size={16} />
            </div>
            <div className="brand-text">
              <span className="brand-title">musicOS</span>
              <span className="brand-sub mono">
                {status ? `${status.model} · #${status.serial}` : "Walkman"}
              </span>
            </div>
          </div>

          <button
            type="button"
            className="icon-btn"
            onClick={onToggleTheme}
            aria-label="切换主题"
          >
            {theme === "dark" ? <Sun size={15} /> : <Moon size={15} />}
          </button>
        </div>

        <div className="field">
          <label className="field-label" htmlFor="pair-code">
            8 位配对码
          </label>
          <input
            id="pair-code"
            className="input input-code"
            type="text"
            inputMode="numeric"
            maxLength={12}
            autoComplete="one-time-code"
            placeholder="00000000"
            value={code}
            onChange={(e) => setCode(e.target.value)}
            autoFocus
            required
          />
        </div>

        <div className="field">
          <label className="field-label" htmlFor="pair-label">
            设备名称（可选）
          </label>
          <input
            id="pair-label"
            className="input"
            type="text"
            maxLength={48}
            placeholder="MacBook / iPhone / Firefox"
            value={label}
            onChange={(e) => setLabel(e.target.value)}
          />
        </div>

        <label className="check-row">
          <input
            type="checkbox"
            checked={remember}
            onChange={(e) => setRemember(e.target.checked)}
          />
          <span>记住此浏览器（30 天）</span>
        </label>

        {error && <div className="banner banner-warn">{error}</div>}

        <button
          type="submit"
          className="btn btn-primary"
          disabled={submitting || !code.trim()}
          style={{ width: "100%", height: 38 }}
        >
          {submitting ? "验证中…" : "确认配对"}
        </button>
      </form>
    </div>
  );
}
