import type { TranslateFn } from "../i18n";

export type ExposureMode = "lan" | "tunnel";
export type StorageState = "ready" | "quiesced";
export type PrototypeScenarioId =
  | "ready_lan"
  | "syncing"
  | "ums_quiesced"
  | "tunnel_ssh";

export interface StorageVolume {
  id: "sd" | "internal";
  label: string;
  mountPath: string;
  fsType: string;
  mounted: boolean;
  writable: boolean;
  totalBytes: number;
  usedBytes: number;
  freeBytes: number;
  trashItems: number;
}

export interface ActiveSyncState {
  active: boolean;
  syncId?: string;
  clientName?: string;
  completedFiles: number;
  totalFiles: number;
  uploadedBytes: number;
  totalBytes: number;
  currentFile?: string;
  rateMBps?: number;
  leaseRemainingSec?: number;
}

export interface ClientCredential {
  id: string;
  name: string;
  kind: "browser" | "agent";
  scopes: string[];
  lastSeen: string;
  current?: boolean;
}

export interface OverviewSnapshot {
  source: "mock" | "live";
  model: string;
  serial: string;
  hostname: string;
  ipAddress: string;
  port: number;
  apiVersion: number;
  mode: ExposureMode;
  highSecurity: boolean;
  storageState: StorageState;
  avahiPublished: boolean;
  library: {
    tracks: number;
    albums: number;
    artists: number;
    playlists: number;
    totalDurationHours: number;
    lastScanLabel: string;
  };
  volumes: StorageVolume[];
  sync: ActiveSyncState;
  lastSyncSummary: string;
  clients: ClientCredential[];
}

const GB = 1024 ** 3;
const MB = 1024 ** 2;

export function buildScenarios(
  t: TranslateFn
): Record<PrototypeScenarioId, { label: string; snapshot: OverviewSnapshot }> {
  const baseVolumes: StorageVolume[] = [
    {
      id: "sd",
      label: t("volume.sd"),
      mountPath: "/contents_ext/MUSIC",
      fsType: "exFAT",
      mounted: true,
      writable: true,
      totalBytes: 238.4 * GB,
      usedBytes: 148.6 * GB,
      freeBytes: 89.8 * GB,
      trashItems: 3,
    },
    {
      id: "internal",
      label: t("volume.internal"),
      mountPath: "/contents/Music",
      fsType: "VFAT",
      mounted: true,
      writable: true,
      totalBytes: 52.8 * GB,
      usedBytes: 18.2 * GB,
      freeBytes: 34.6 * GB,
      trashItems: 0,
    },
  ];

  const baseClients: ClientCredential[] = [
    {
      id: "sess_current",
      name: "Firefox · Linux",
      kind: "browser",
      scopes: ["read", "write", "delete", "manage"],
      lastSeen: t("common.justNow"),
      current: true,
    },
    {
      id: "tok_beets",
      name: "beets-sync",
      kind: "agent",
      scopes: ["read", "write"],
      lastSeen: "32m",
    },
    {
      id: "tok_mcp",
      name: "Claude Desktop",
      kind: "agent",
      scopes: ["read", "write"],
      lastSeen: t("common.yesterday"),
    },
  ];

  return {
    ready_lan: {
      label: t("demo.labelReady"),
      snapshot: {
        source: "mock",
        model: "NW-ZX300A",
        serial: "000001",
        hostname: "walkman-demo.local",
        ipAddress: "192.168.1.42",
        port: 8080,
        apiVersion: 1,
        mode: "lan",
        highSecurity: true,
        storageState: "ready",
        avahiPublished: true,
        library: {
          tracks: 1284,
          albums: 112,
          artists: 68,
          playlists: 14,
          totalDurationHours: 96.4,
          lastScanLabel: "00:45",
        },
        volumes: baseVolumes,
        sync: {
          active: false,
          completedFiles: 0,
          totalFiles: 0,
          uploadedBytes: 0,
          totalBytes: 0,
        },
        lastSyncSummary: t("demo.lastSyncSample"),
        clients: baseClients,
      },
    },
    syncing: {
      label: t("demo.labelSyncing"),
      snapshot: {
        source: "mock",
        model: "NW-ZX300A",
        serial: "000001",
        hostname: "walkman-demo.local",
        ipAddress: "192.168.1.42",
        port: 8080,
        apiVersion: 1,
        mode: "lan",
        highSecurity: true,
        storageState: "ready",
        avahiPublished: true,
        library: {
          tracks: 1284,
          albums: 112,
          artists: 68,
          playlists: 14,
          totalDurationHours: 96.4,
          lastScanLabel: t("demo.scanAfterSync"),
        },
        volumes: baseVolumes,
        sync: {
          active: true,
          syncId: "sync_7f9a2c",
          clientName: "beets-sync",
          completedFiles: 9,
          totalFiles: 16,
          uploadedBytes: 248 * MB,
          totalBytes: 420 * MB,
          currentFile: "/sd/Ryuichi Sakamoto/1996/10 - Merry Christmas Mr. Lawrence.flac",
          rateMBps: 1.54,
          leaseRemainingSec: 274,
        },
        lastSyncSummary: t("demo.lastSyncRunning"),
        clients: baseClients,
      },
    },
    ums_quiesced: {
      label: t("demo.labelUms"),
      snapshot: {
        source: "mock",
        model: "NW-ZX300A",
        serial: "000001",
        hostname: "walkman-demo.local",
        ipAddress: "192.168.1.42",
        port: 8080,
        apiVersion: 1,
        mode: "lan",
        highSecurity: true,
        storageState: "quiesced",
        avahiPublished: true,
        library: {
          tracks: 1284,
          albums: 112,
          artists: 68,
          playlists: 14,
          totalDurationHours: 96.4,
          lastScanLabel: "00:45",
        },
        volumes: baseVolumes.map((v) => ({ ...v, mounted: false, writable: false })),
        sync: {
          active: false,
          completedFiles: 0,
          totalFiles: 0,
          uploadedBytes: 0,
          totalBytes: 0,
        },
        lastSyncSummary: t("demo.lastSyncUms"),
        clients: baseClients,
      },
    },
    tunnel_ssh: {
      label: t("demo.labelTunnel"),
      snapshot: {
        source: "mock",
        model: "NW-ZX300A",
        serial: "4bbe34",
        hostname: "127.0.0.1",
        ipAddress: "127.0.0.1",
        port: 8080,
        apiVersion: 1,
        mode: "tunnel",
        highSecurity: true,
        storageState: "ready",
        avahiPublished: false,
        library: {
          tracks: 1284,
          albums: 112,
          artists: 68,
          playlists: 14,
          totalDurationHours: 96.4,
          lastScanLabel: "00:45",
        },
        volumes: baseVolumes,
        sync: {
          active: false,
          completedFiles: 0,
          totalFiles: 0,
          uploadedBytes: 0,
          totalBytes: 0,
        },
        lastSyncSummary: t("demo.lastSyncSample"),
        clients: baseClients,
      },
    },
  };
}

export function formatBytes(bytes: number): string {
  if (bytes >= GB) {
    return `${(bytes / GB).toFixed(1)} GB`;
  }
  if (bytes >= MB) {
    return `${(bytes / MB).toFixed(0)} MB`;
  }
  return `${Math.max(1, Math.round(bytes / 1024))} KB`;
}

export function formatCountdown(sec: number): string {
  const m = Math.floor(sec / 60);
  const s = sec % 60;
  return `${m}:${String(s).padStart(2, "0")}`;
}

export async function probeLiveStatus(): Promise<{
  reachable: boolean;
  model?: string;
  serial?: string;
  mode?: ExposureMode;
  highSecurity?: boolean;
  quiesced?: boolean;
}> {
  try {
    const res = await fetch("/api/v1/status", {
      credentials: "same-origin",
      signal: AbortSignal.timeout(1800),
    });
    if (!res.ok) return { reachable: false };
    const data = (await res.json()) as Record<string, unknown>;
    return {
      reachable: true,
      model: typeof data.model === "string" ? data.model : undefined,
      serial: typeof data.serial === "string" ? data.serial : undefined,
      mode: data.mode === "tunnel" ? "tunnel" : "lan",
      highSecurity: Boolean(data.high_security),
      quiesced: Boolean(data.storage_quiesced),
    };
  } catch {
    return { reachable: false };
  }
}
