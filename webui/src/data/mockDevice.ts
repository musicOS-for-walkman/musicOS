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

const BASE_VOLUMES: StorageVolume[] = [
  {
    id: "sd",
    label: "SD 卡",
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
    label: "内置存储",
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

const BASE_CLIENTS: ClientCredential[] = [
  {
    id: "sess_current",
    name: "Firefox · Linux",
    kind: "browser",
    scopes: ["read", "write", "delete", "manage"],
    lastSeen: "刚刚",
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
    lastSeen: "昨天",
  },
];

export const SCENARIOS: Record<
  PrototypeScenarioId,
  { label: string; snapshot: OverviewSnapshot }
> = {
  ready_lan: {
    label: "LAN",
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
      volumes: BASE_VOLUMES,
      sync: {
        active: false,
        completedFiles: 0,
        totalFiles: 0,
        uploadedBytes: 0,
        totalBytes: 0,
      },
      lastSyncSummary: "今天 00:42 · +14 首 · 386 MB",
      clients: BASE_CLIENTS,
    },
  },
  syncing: {
    label: "同步中",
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
        lastScanLabel: "同步后更新",
      },
      volumes: BASE_VOLUMES,
      sync: {
        active: true,
        syncId: "sync_7f9a2c",
        clientName: "beets-sync",
        completedFiles: 9,
        totalFiles: 16,
        uploadedBytes: 248 * MB,
        totalBytes: 420 * MB,
        currentFile: "/sd/坂本龍一/1996/10 - Merry Christmas Mr. Lawrence.flac",
        rateMBps: 1.54,
        leaseRemainingSec: 274,
      },
      lastSyncSummary: "进行中",
      clients: BASE_CLIENTS,
    },
  },
  ums_quiesced: {
    label: "UMS",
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
      volumes: BASE_VOLUMES.map((v) => ({ ...v, mounted: false, writable: false })),
      sync: {
        active: false,
        completedFiles: 0,
        totalFiles: 0,
        uploadedBytes: 0,
        totalBytes: 0,
      },
      lastSyncSummary: "UMS 导出中",
      clients: BASE_CLIENTS,
    },
  },
  tunnel_ssh: {
    label: "Tunnel",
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
      volumes: BASE_VOLUMES,
      sync: {
        active: false,
        completedFiles: 0,
        totalFiles: 0,
        uploadedBytes: 0,
        totalBytes: 0,
      },
      lastSyncSummary: "今天 00:42 · +14 首 · 386 MB",
      clients: BASE_CLIENTS,
    },
  },
};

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
