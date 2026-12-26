import { useEffect, useState } from "react";
import {
  BrowserRouter,
  Navigate,
  Route,
  Routes,
  useLocation,
} from "react-router";
import { AppShell, type ThemeMode } from "./components/AppShell";
import { AuthProvider, useAuth } from "./context/AuthContext";
import { TransferProvider, useTransfer } from "./context/TransferContext";
import { buildScenarios, type PrototypeScenarioId } from "./data/mockDevice";
import { I18nProvider, useI18n } from "./i18n";
import { EqPage } from "./pages/EqPage";
import { FilesPage } from "./pages/FilesPage";
import { HomePage } from "./pages/HomePage";
import { LibraryPage } from "./pages/LibraryPage";
import { PairAgentPage } from "./pages/PairAgentPage";
import { PairPage } from "./pages/PairPage";
import { PlaylistsPage } from "./pages/PlaylistsPage";
import { SecurityPage } from "./pages/SecurityPage";
import { SettingsPage } from "./pages/SettingsPage";
import { SyncPage } from "./pages/SyncPage";
import { TrashPage } from "./pages/TrashPage";

const THEME_STORAGE_KEY = "musicos-webui-theme";

function loadInitialTheme(): ThemeMode {
  try {
    const saved = window.localStorage.getItem(THEME_STORAGE_KEY);
    if (saved === "light" || saved === "dark") return saved;
  } catch {
    // Ignore restricted storage environments.
  }
  return "dark";
}

function AppRoutes({
  theme,
  onToggleTheme,
}: {
  theme: ThemeMode;
  onToggleTheme: () => void;
}) {
  const { reachability, authenticated, status, me, demoMode } = useAuth();
  const { syncStatus, syncRunning, syncProgress, activeFileUploadCount } =
    useTransfer();
  const { t } = useI18n();
  const location = useLocation();
  const [scenario, setScenario] = useState<PrototypeScenarioId>("ready_lan");

  if (reachability === "checking") {
    return (
      <div className="auth-center">
        <span className="mono" style={{ fontSize: 12.5, color: "var(--c-dim)" }}>
          musicOS…
        </span>
      </div>
    );
  }

  // When live backend is reachable and browser is unauthenticated, gate on /pair.
  if (!demoMode && !authenticated) {
    if (location.pathname !== "/pair") {
      const next = encodeURIComponent(location.pathname + location.search);
      return <Navigate to={`/pair?next=${next}`} replace />;
    }
    return <PairPage theme={theme} onToggleTheme={onToggleTheme} />;
  }

  const demoSnap = buildScenarios(t)[scenario].snapshot;
  const liveSync =
    syncRunning && syncProgress
      ? {
          active: true,
          syncId: syncProgress.syncId,
          clientName: "webui-folder-sync",
          completedFiles: syncProgress.done,
          totalFiles: syncProgress.total,
          uploadedBytes: syncProgress.uploadedBytes,
          totalBytes: syncProgress.totalBytes,
          currentFile: syncProgress.current,
          rateMBps:
            syncProgress.speedBps > 0
              ? syncProgress.speedBps / (1024 * 1024)
              : undefined,
        }
      : syncStatus?.active_session
      ? {
          active: true,
          syncId: syncStatus.active_session.sync_id,
          clientName: syncStatus.active_session.label,
          completedFiles: syncStatus.active_session.mutated_files,
          totalFiles:
            syncStatus.active_session.mutated_files + syncStatus.active_uploads,
          uploadedBytes: 0,
          totalBytes: 0,
          currentFile: `/${syncStatus.active_session.root}`,
        }
      : {
          active: false,
          completedFiles: 0,
          totalFiles: 0,
          uploadedBytes: 0,
          totalBytes: 0,
        };

  const shellSnapshot =
    !demoMode && status
      ? {
          ...demoSnap,
          source: "live" as const,
          model: status.model,
          serial: status.serial,
          hostname: me?.hostname
            ? `${me.hostname}.local`
            : window.location.hostname,
          ipAddress: me?.lan_ip || window.location.hostname,
          port: Number(window.location.port) || 8080,
          apiVersion: status.api,
          mode: (status.mode === "tunnel" ? "tunnel" : "lan") as "lan" | "tunnel",
          highSecurity: status.auth.high_security,
          storageState: (syncStatus?.quiescing ? "quiesced" : "ready") as
            | "ready"
            | "quiesced",
          avahiPublished: status.mode === "lan",
          volumes: [],
          sync: liveSync,
        }
      : demoSnap;

  return (
    <Routes>
      <Route
        path="/pair"
        element={<PairPage theme={theme} onToggleTheme={onToggleTheme} />}
      />
      <Route
        path="*"
        element={
          <AppShell
            theme={theme}
            onToggleTheme={onToggleTheme}
            snapshot={shellSnapshot}
            activeUploads={demoMode ? 0 : activeFileUploadCount}
          >
            <Routes>
              <Route
                path="/"
                element={
                  <HomePage
                    scenario={scenario}
                    onChangeScenario={setScenario}
                    demoSnapshot={demoSnap}
                  />
                }
              />
              <Route path="/files" element={<FilesPage />} />
              <Route path="/library" element={<LibraryPage />} />
              <Route path="/playlists" element={<PlaylistsPage />} />
              <Route path="/sync" element={<SyncPage />} />
              <Route path="/trash" element={<TrashPage />} />
              <Route path="/eq" element={<EqPage />} />
              <Route path="/settings" element={<SettingsPage />} />
              <Route path="/security" element={<SecurityPage />} />
              <Route path="/pair-agent" element={<PairAgentPage />} />
              <Route path="*" element={<Navigate to="/" replace />} />
            </Routes>
          </AppShell>
        }
      />
    </Routes>
  );
}

export function App() {
  const [theme, setTheme] = useState<ThemeMode>(loadInitialTheme);

  useEffect(() => {
    document.documentElement.setAttribute("data-theme", theme);
    try {
      window.localStorage.setItem(THEME_STORAGE_KEY, theme);
    } catch {
      // Ignore storage failure.
    }
  }, [theme]);

  return (
    <I18nProvider>
      <BrowserRouter>
        <AuthProvider>
          <TransferProvider>
            <AppRoutes
              theme={theme}
              onToggleTheme={() =>
                setTheme((prev) => (prev === "dark" ? "light" : "dark"))
              }
            />
          </TransferProvider>
        </AuthProvider>
      </BrowserRouter>
    </I18nProvider>
  );
}
