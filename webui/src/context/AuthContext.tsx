import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useRef,
  useState,
  type ReactNode,
} from "react";
import {
  api,
  setCsrfToken,
  type AuthMeResponse,
  type StatusResponse,
} from "../api/client";

export type BackendReachability = "checking" | "online" | "offline";

interface AuthContextValue {
  reachability: BackendReachability;
  status: StatusResponse | null;
  me: AuthMeResponse | null;
  authenticated: boolean;
  demoMode: boolean;
  setDemoMode: (on: boolean) => void;
  refreshAuth: () => Promise<void>;
  logout: () => Promise<void>;
}

const AuthContext = createContext<AuthContextValue | null>(null);

export function AuthProvider({ children }: { children: ReactNode }) {
  const [reachability, setReachability] =
    useState<BackendReachability>("checking");
  const [status, setStatus] = useState<StatusResponse | null>(null);
  const [me, setMe] = useState<AuthMeResponse | null>(null);
  const [demoMode, setDemoMode] = useState(false);
  const reqSeqRef = useRef(0);

  const refreshAuth = useCallback(async () => {
    const seq = ++reqSeqRef.current;

    let st: StatusResponse;
    try {
      st = await api.getStatus(AbortSignal.timeout(3000));
    } catch {
      if (seq !== reqSeqRef.current) return;
      setReachability("offline");
      setStatus(null);
      setMe(null);
      setCsrfToken(null);
      setDemoMode(true);
      return;
    }

    let profile: AuthMeResponse | null = null;
    try {
      profile = await api.getMe();
    } catch {
      profile = null;
    }

    if (seq !== reqSeqRef.current) return;
    // Commit status, auth profile, and reachability together so route guards
    // never observe `online + unauthenticated` while `/auth/me` is in flight.
    setStatus(st);
    setMe(profile);
    setCsrfToken(profile?.csrf_token ?? null);
    setDemoMode(false);
    setReachability("online");
  }, []);

  useEffect(() => {
    void refreshAuth();
  }, [refreshAuth]);

  const logout = useCallback(async () => {
    reqSeqRef.current += 1;
    try {
      await api.logout();
    } catch {
      // Ignore if session already expired.
    }
    setMe(null);
    setCsrfToken(null);
  }, []);

  return (
    <AuthContext.Provider
      value={{
        reachability,
        status,
        me,
        authenticated: me !== null,
        demoMode,
        setDemoMode,
        refreshAuth,
        logout,
      }}
    >
      {children}
    </AuthContext.Provider>
  );
}

export function useAuth(): AuthContextValue {
  const ctx = useContext(AuthContext);
  if (!ctx) throw new Error("useAuth must be used inside AuthProvider");
  return ctx;
}
