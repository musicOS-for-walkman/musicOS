import { useState, type ReactNode } from "react";
import { NavLink, useLocation } from "react-router";
import {
  Disc3,
  FolderOpen,
  LayoutDashboard,
  ListMusic,
  Lock,
  Menu,
  Moon,
  RefreshCw,
  Settings,
  ShieldCheck,
  SlidersHorizontal,
  Sun,
  Trash2,
  Wifi,
  X,
} from "lucide-react";
import type { OverviewSnapshot } from "../data/mockDevice";
import { useI18n, type TranslationKey } from "../i18n";

export type ThemeMode = "dark" | "light";

interface NavItemDef {
  to: string;
  labelKey: TranslationKey;
  shortLabelKey: TranslationKey;
  icon: typeof LayoutDashboard;
  group: "overview" | "media" | "system";
  end?: boolean;
}

export const NAV_ITEMS: NavItemDef[] = [
  {
    to: "/",
    labelKey: "nav.overview",
    shortLabelKey: "nav.overviewShort",
    icon: LayoutDashboard,
    group: "overview",
    end: true,
  },
  {
    to: "/files",
    labelKey: "nav.files",
    shortLabelKey: "nav.filesShort",
    icon: FolderOpen,
    group: "media",
  },
  {
    to: "/library",
    labelKey: "nav.library",
    shortLabelKey: "nav.libraryShort",
    icon: Disc3,
    group: "media",
  },
  {
    to: "/playlists",
    labelKey: "nav.playlists",
    shortLabelKey: "nav.playlistsShort",
    icon: ListMusic,
    group: "media",
  },
  {
    to: "/sync",
    labelKey: "nav.sync",
    shortLabelKey: "nav.syncShort",
    icon: RefreshCw,
    group: "media",
  },
  {
    to: "/trash",
    labelKey: "nav.trash",
    shortLabelKey: "nav.trashShort",
    icon: Trash2,
    group: "media",
  },
  {
    to: "/eq",
    labelKey: "nav.eq",
    shortLabelKey: "nav.eqShort",
    icon: SlidersHorizontal,
    group: "system",
  },
  {
    to: "/settings",
    labelKey: "nav.settings",
    shortLabelKey: "nav.settingsShort",
    icon: Settings,
    group: "system",
  },
  {
    to: "/security",
    labelKey: "nav.security",
    shortLabelKey: "nav.securityShort",
    icon: ShieldCheck,
    group: "system",
  },
];

interface AppShellProps {
  theme: ThemeMode;
  onToggleTheme: () => void;
  snapshot: OverviewSnapshot;
  activeUploads?: number;
  children: ReactNode;
}

export function AppShell({
  theme,
  onToggleTheme,
  snapshot,
  activeUploads = 0,
  children,
}: AppShellProps) {
  const { lang, toggleLang, t } = useI18n();
  const [drawerOpen, setDrawerOpen] = useState(false);
  const location = useLocation();

  const currentNav =
    NAV_ITEMS.find((item) =>
      item.end ? location.pathname === item.to : location.pathname.startsWith(item.to)
    ) ?? NAV_ITEMS[0];

  const trashTotal = snapshot.volumes.reduce((sum, v) => sum + v.trashItems, 0);

  const badgeFor = (to: string): { text: string; live?: boolean } | null => {
    if (to === "/sync" && snapshot.sync.active) {
      return {
        text:
          snapshot.sync.totalFiles > 0
            ? `${snapshot.sync.completedFiles}/${snapshot.sync.totalFiles}`
            : String(snapshot.sync.completedFiles),
        live: true,
      };
    }
    if (to === "/files" && activeUploads > 0) {
      return { text: String(activeUploads), live: true };
    }
    if (to === "/trash" && trashTotal > 0) {
      return { text: String(trashTotal) };
    }
    return null;
  };

  const renderGroup = (group: NavItemDef["group"], heading?: string) => {
    const items = NAV_ITEMS.filter((i) => i.group === group);
    return (
      <div className="nav-group" key={group}>
        {heading && <div className="nav-group-label">{heading}</div>}
        {items.map((item) => {
          const Icon = item.icon;
          const badge = badgeFor(item.to);
          return (
            <NavLink
              key={item.to}
              to={item.to}
              end={item.end}
              className={({ isActive }) =>
                `nav-item${isActive ? " active" : ""}`
              }
              onClick={() => setDrawerOpen(false)}
            >
              <Icon size={16} strokeWidth={1.8} />
              <span className="nav-item-label">{t(item.labelKey)}</span>
              {badge && (
                <span
                  className={`nav-badge${badge.live ? " nav-badge-live" : ""}`}
                >
                  {badge.text}
                </span>
              )}
            </NavLink>
          );
        })}
      </div>
    );
  };

  const mobileTabs = [NAV_ITEMS[0], NAV_ITEMS[1], NAV_ITEMS[6], NAV_ITEMS[7]];

  return (
    <div className="shell">
      <div
        className={`drawer-scrim${drawerOpen ? " open" : ""}`}
        onClick={() => setDrawerOpen(false)}
        aria-hidden="true"
      />

      <aside
        className={`sidebar${drawerOpen ? " open" : ""}`}
        aria-label={t("nav.mainAria")}
      >
        <div className="sidebar-brand">
          <div className="brand-mark" aria-hidden="true">
            <Disc3 size={16} strokeWidth={2} />
          </div>
          <div className="brand-text">
            <span className="brand-title">musicOS</span>
            <span className="brand-sub mono">{snapshot.model}</span>
          </div>
        </div>

        <nav className="sidebar-nav">
          {renderGroup("overview")}
          {renderGroup("media", t("nav.groupMedia"))}
          {renderGroup("system", t("nav.groupSystem"))}
        </nav>

        <div className="sidebar-footer">
          <div className="device-foot-card">
            <div className="device-foot-top">
              <span className="device-foot-host mono">{snapshot.hostname}</span>
              <span
                className={`status-dot ${
                  snapshot.storageState === "quiesced"
                    ? "dot-warn"
                    : snapshot.sync.active
                    ? "dot-accent pulse-dot"
                    : "dot-ok"
                }`}
              />
            </div>
            <span className="device-foot-meta mono">
              {snapshot.mode === "tunnel"
                ? `127.0.0.1:${snapshot.port}`
                : `${snapshot.ipAddress}:${snapshot.port}`}
            </span>
          </div>
        </div>
      </aside>

      <div className="main-col">
        <header className="topbar">
          <div className="topbar-left">
            <button
              type="button"
              className="menu-btn"
              onClick={() => setDrawerOpen((v) => !v)}
              aria-label={drawerOpen ? t("nav.closeMenu") : t("nav.openMenu")}
            >
              {drawerOpen ? <X size={17} /> : <Menu size={17} />}
            </button>
            <h1 className="topbar-title">{t(currentNav.labelKey)}</h1>
          </div>

          <div className="topbar-right">
            {snapshot.storageState === "quiesced" ? (
              <span className="pill pill-warn">
                <span className="status-dot" />
                UMS
              </span>
            ) : snapshot.mode === "tunnel" ? (
              <span className="pill pill-scope">
                <Lock size={12} />
                Tunnel
              </span>
            ) : (
              <span className="pill">
                <Wifi size={12} />
                LAN · HTTP
              </span>
            )}

            <button
              type="button"
              className="lang-btn"
              onClick={toggleLang}
              title={t("shell.switchLang")}
              aria-label={t("shell.switchLang")}
            >
              <span className={lang === "zh-CN" ? "lang-active" : undefined}>
                {t("lang.zhLabel")}
              </span>
              <span className="lang-sep">/</span>
              <span className={lang === "en-US" ? "lang-active" : undefined}>
                {t("lang.enLabel")}
              </span>
            </button>

            <button
              type="button"
              className="icon-btn"
              onClick={onToggleTheme}
              title={
                theme === "dark" ? t("shell.themeLight") : t("shell.themeDark")
              }
              aria-label={t("shell.toggleTheme")}
            >
              {theme === "dark" ? <Sun size={15} /> : <Moon size={15} />}
            </button>
          </div>
        </header>

        <main className="page-content">{children}</main>
      </div>

      <nav className="mobile-bottom-nav" aria-label={t("nav.quickAria")}>
        {mobileTabs.map((item) => {
          const Icon = item.icon;
          return (
            <NavLink
              key={item.to}
              to={item.to}
              end={item.end}
              className={({ isActive }) =>
                `mobile-tab${isActive ? " active" : ""}`
              }
            >
              <Icon size={18} strokeWidth={1.8} />
              <span>{t(item.shortLabelKey)}</span>
            </NavLink>
          );
        })}
        <button
          type="button"
          className={`mobile-tab${drawerOpen ? " active" : ""}`}
          onClick={() => setDrawerOpen(true)}
        >
          <Menu size={18} strokeWidth={1.8} />
          <span>{t("nav.more")}</span>
        </button>
      </nav>
    </div>
  );
}
