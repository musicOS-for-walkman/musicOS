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

export type ThemeMode = "dark" | "light";

interface NavItemDef {
  to: string;
  label: string;
  shortLabel: string;
  icon: typeof LayoutDashboard;
  group: "overview" | "media" | "system";
  end?: boolean;
}

export const NAV_ITEMS: NavItemDef[] = [
  {
    to: "/",
    label: "概览",
    shortLabel: "概览",
    icon: LayoutDashboard,
    group: "overview",
    end: true,
  },
  {
    to: "/files",
    label: "文件",
    shortLabel: "文件",
    icon: FolderOpen,
    group: "media",
  },
  {
    to: "/library",
    label: "曲库",
    shortLabel: "曲库",
    icon: Disc3,
    group: "media",
  },
  {
    to: "/playlists",
    label: "歌单",
    shortLabel: "歌单",
    icon: ListMusic,
    group: "media",
  },
  {
    to: "/sync",
    label: "同步",
    shortLabel: "同步",
    icon: RefreshCw,
    group: "media",
  },
  {
    to: "/trash",
    label: "回收站",
    shortLabel: "回收站",
    icon: Trash2,
    group: "media",
  },
  {
    to: "/eq",
    label: "硬件 EQ",
    shortLabel: "EQ",
    icon: SlidersHorizontal,
    group: "system",
  },
  {
    to: "/settings",
    label: "设备设置",
    shortLabel: "设置",
    icon: Settings,
    group: "system",
  },
  {
    to: "/security",
    label: "凭据与接入",
    shortLabel: "凭据",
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
              <span className="nav-item-label">{item.label}</span>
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

      <aside className={`sidebar${drawerOpen ? " open" : ""}`} aria-label="主导航">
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
          {renderGroup("media", "媒体")}
          {renderGroup("system", "系统")}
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
              aria-label={drawerOpen ? "关闭导航" : "打开导航"}
            >
              {drawerOpen ? <X size={17} /> : <Menu size={17} />}
            </button>
            <h1 className="topbar-title">{currentNav.label}</h1>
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
              className="icon-btn"
              onClick={onToggleTheme}
              title={theme === "dark" ? "浅色主题" : "暗色主题"}
              aria-label="切换主题"
            >
              {theme === "dark" ? <Sun size={15} /> : <Moon size={15} />}
            </button>
          </div>
        </header>

        <main className="page-content">{children}</main>
      </div>

      <nav className="mobile-bottom-nav" aria-label="快捷导航">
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
              <span>{item.shortLabel}</span>
            </NavLink>
          );
        })}
        <button
          type="button"
          className={`mobile-tab${drawerOpen ? " active" : ""}`}
          onClick={() => setDrawerOpen(true)}
        >
          <Menu size={18} strokeWidth={1.8} />
          <span>更多</span>
        </button>
      </nav>
    </div>
  );
}
