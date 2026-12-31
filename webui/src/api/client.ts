export type Scope = "read" | "control" | "write" | "delete" | "manage";
export type ExposureMode = "off" | "lan" | "tunnel";
export type RootName = "sd" | "internal";

export class ApiError extends Error {
  status: number;
  code: string;
  details?: Record<string, unknown>;

  constructor(
    status: number,
    code: string,
    message: string,
    details?: Record<string, unknown>
  ) {
    super(message);
    this.name = "ApiError";
    this.status = status;
    this.code = code;
    this.details = details;
  }
}

export interface StatusResponse {
  api: number;
  model: string;
  serial: string;
  name: string;
  mode: ExposureMode;
  auth: {
    pairing: boolean;
    high_security: boolean;
    all_apis_authenticated: boolean;
    oauth2: boolean;
  };
  limits: {
    max_concurrent_uploads: number;
  };
}

export interface AuthMeResponse {
  session_id: string;
  kind: "browser" | "agent";
  label: string;
  scopes: Scope[];
  csrf_token: string | null;
  high_security: boolean;
  hostname?: string;
  lan_ip?: string | null;
}

export interface PublicSession {
  id: string;
  kind: "browser" | "agent";
  label: string;
  scopes: Scope[];
  created_at: number;
  last_used_at: number;
  expires_at: number;
  persistent: boolean;
}

export interface RootStatus {
  name: RootName;
  virtual_path: string;
  fs_path: string;
  mounted: boolean;
  writable: boolean;
  total_bytes: number;
  used_bytes: number;
  available_bytes: number;
}

export interface StorageResponse {
  quiescing: boolean;
  roots: {
    sd: RootStatus;
    internal: RootStatus;
  };
  daemon?: Record<string, unknown> | null;
}

export interface DirEntryItem {
  name: string;
  path: string;
  kind: "dir" | "file";
  size: number;
  mtime: number;
}

export interface FilesListResponse {
  path: string;
  entries: DirEntryItem[];
  total: number;
  offset: number;
  limit: number;
}

export interface UploadInfo {
  upload_id: string;
  path: string;
  offset: number;
  size: number;
  chunk_size: number;
  sync_id?: string;
}

export interface UploadCompleteResult {
  path: string;
  size: number;
  sha256: string;
  sync_id?: string;
}

export interface TrashEntry {
  id: string;
  root: RootName;
  original_path: string;
  name: string;
  kind: string;
  size: number;
  deleted_at: number;
}

export interface SyncSessionInfo {
  sync_id: string;
  root: RootName;
  label: string;
  mutated_files: number;
  started_at: number;
  idle_timeout_s: number;
}

export interface SyncStatusResponse {
  active_session: SyncSessionInfo | null;
  active_uploads: number;
  quiescing: boolean;
}

export interface SyncPlanDiffItem {
  path: string;
  size: number;
  device_size?: number;
  reason: string;
}

export interface SyncPlanExtraItem {
  path: string;
  size: number;
  mtime: number;
}

export interface SyncPlanResponse {
  root: RootName;
  missing: SyncPlanDiffItem[];
  changed: SyncPlanDiffItem[];
  unchanged_count: number;
  extra: SyncPlanExtraItem[];
  space: {
    required_bytes: number;
    available_bytes: number;
    reserve_bytes: number;
    fits: boolean;
  };
}

export interface LibraryTrack {
  id?: number;
  title?: string;
  artist?: string;
  album?: string;
  album_artist?: string;
  duration?: number;
  path?: string;
  track?: number;
  disc?: number;
}

export interface LibraryAlbum {
  album: string;
  album_artist: string;
  track_count: number;
  total_duration_s: number;
}

export interface LibraryArtist {
  artist: string;
  track_count: number;
  album_count: number;
}

export interface LibraryStatsResponse {
  summary: {
    total: number;
    visible: number;
    scanning: boolean;
    scan_done: number;
    scan_total: number;
  };
  total_duration_s: number;
  storage: {
    sd: RootStatus;
    internal: RootStatus;
  };
}

export interface JobStatusResponse {
  job_id: string;
  status: "running" | "idle";
  done: number;
  total: number;
  tracks: number;
  visible: number;
}

export interface PlaylistSummary {
  name: string;
  path: string;
  root: RootName;
  track_count: number;
}

export interface PlaylistDetail {
  name: string;
  path: string;
  root: RootName;
  tracks: string[];
}

export interface PendingAgentInfo {
  name: string;
  user_code: string;
  requested_scopes: Scope[];
  expires_at: number;
}

export interface EqBandDto {
  index: number;
  type: "low_shelf" | "peak" | "high_shelf" | "notch" | "all_pass";
  fc: number;
  q: number;
  gain: number;
  on: number | boolean;
}

export interface EqStateDto {
  available: boolean;
  state: number;
  message: string;
  has_stock: boolean;
  applied_comp_db: number;
  family: number;
  view: number;
  preamp_auto: number | boolean;
  preamp_db: number;
  dirty: number;
  active_profile_id?: string;
  active_profile_name?: string;
  bands: EqBandDto[];
}

export interface EqProfileInfoDto {
  id: string;
  name: string;
  enabled: number;
}

export interface EqProfilesResponse {
  active_id: string;
  active_name: string;
  profiles: EqProfileInfoDto[];
}

export interface CoreSettingDto {
  group: string;
  key: string;
  title: string;
  type: "bool" | "int" | "enum";
  min: number;
  max: number;
  values?: number[];
  labels?: string[];
  value?: number;
}

export interface PowerConfigDto {
  dim_after_s: number;
  screen_off_after_s: number;
  screen_off_on_power_s: number;
  auto_shutdown_s: number;
  playback_counts_as_activity: number;
  auto_suspend: number;
  long_press_ms: number;
  perf_mode: number;
  backlight_pct: number;
  vis_high_fps: number;
  vis_keep_awake: number;
  low_battery_warn_pct: number;
  low_battery_off_pct: number;
  low_battery_off_mv: number;
  low_battery_off_delay_s: number;
}

export interface DisplayConfigDto {
  hw_accel: number;
  home: number;
  browser: number;
  playlist: number;
  settings: number;
  visualizer: number;
}

export interface RegionConfigDto {
  timezone: string;
  locale: string;
  clock_24h: number;
  ntp_auto: number;
  epoch_s?: number;
  ntp_syncing?: number;
  ntp_last_ok?: number;
  ntp_error?: string;
}

export interface FrontendPrefSettingDto {
  key: string;
  title: string;
  group?: string;
  type: "bool" | "int" | "enum" | "string";
  default?: boolean | number | string;
  min?: number;
  max?: number;
  values?: string[];
  labels?: string[];
  value?: boolean | number | string;
}

export interface FrontendPrefsGroupDto {
  namespace: string;
  title: string;
  registered: boolean;
  settings: FrontendPrefSettingDto[];
  values: Record<string, boolean | number | string>;
}

export interface DeviceSettingsResponse {
  settings: CoreSettingDto[];
  power: PowerConfigDto | null;
  display: DisplayConfigDto | null;
  region?: RegionConfigDto | null;
  frontends?: FrontendPrefsGroupDto[];
}

export type DspParamType = "bool" | "int" | "float" | "enum";

export interface DspParamDto {
  key: string;
  title: string;
  unit: string;
  group: string;
  type: DspParamType;
  min: number;
  max: number;
  step: number;
  default: boolean | number | string;
  values?: string[];
  labels?: string[];
  value: boolean | number | string;
}

export interface DspEffectDto {
  id: string;
  title: string;
  description: string;
  group: string;
  enabled: boolean;
  default_enabled: boolean;
  changes_output_rate: boolean;
  effective_state: "active" | "off" | "bypassed" | string;
  bypass_reason: string;
  headroom_db: number;
  params: DspParamDto[];
}

export interface DspProviderDto {
  id: string;
  name: string;
  version: string;
  vendor: string;
  is_addon: boolean;
  probed: boolean;
  effects: DspEffectDto[];
}

export interface DspRoutesDto {
  mix: boolean;
  usbdac: boolean;
  btsink: boolean;
}

export interface DspStateDto {
  available: boolean;
  enabled: boolean;
  selected_provider: string;
  active_provider: string;
  state: "off" | "starting" | "idle" | "active" | "bypassed" | "error" | string;
  bypass_reason: string;
  latency_frames: number;
  latency_ms: number;
  in_rate: number;
  out_rate: number;
  stream_channels: number;
  headroom_db: number;
  error: string;
  routes?: DspRoutesDto;
  providers: DspProviderDto[];
}

export interface DspPatchPayload {
  enabled?: boolean;
  provider_id?: string;
  effect_id?: string;
  params?: Record<string, boolean | number | string>;
  routes?: Partial<DspRoutesDto>;
  reset?: boolean;
}

let currentCsrfToken: string | null = null;

export function setCsrfToken(token: string | null) {
  currentCsrfToken = token;
}

export function getCsrfToken(): string | null {
  return currentCsrfToken;
}

export async function apiRequest<T>(
  path: string,
  opts: {
    method?: string;
    body?: unknown;
    rawBody?: BodyInit;
    headers?: Record<string, string>;
    signal?: AbortSignal;
  } = {}
): Promise<T> {
  const method = (opts.method ?? "GET").toUpperCase();
  const headers: Record<string, string> = { ...(opts.headers ?? {}) };

  const mutating = method !== "GET" && method !== "HEAD";
  if (mutating && currentCsrfToken && !headers["X-CSRF-Token"]) {
    headers["X-CSRF-Token"] = currentCsrfToken;
  }

  let body: BodyInit | undefined = opts.rawBody;
  if (opts.body !== undefined) {
    headers["Content-Type"] = "application/json";
    body = JSON.stringify(opts.body);
  }

  const res = await fetch(path, {
    method,
    headers,
    body,
    credentials: "same-origin",
    signal: opts.signal,
  });

  if (res.status === 204) {
    return undefined as T;
  }

  let parsed: unknown = null;
  const ct = res.headers.get("content-type") ?? "";
  if (ct.includes("application/json")) {
    try {
      parsed = await res.json();
    } catch {
      parsed = null;
    }
  } else {
    const text = await res.text().catch(() => "");
    parsed = text;
  }

  if (!res.ok) {
    const errObj =
      parsed && typeof parsed === "object" && "error" in parsed
        ? (parsed as { error?: { code?: string; message?: string; details?: Record<string, unknown> } }).error
        : undefined;
    throw new ApiError(
      res.status,
      errObj?.code ?? `http_${res.status}`,
      errObj?.message ?? `HTTP ${res.status}`,
      errObj?.details
    );
  }

  return parsed as T;
}

export function encodeVirtualPath(vpath: string): string {
  const clean = vpath.startsWith("/") ? vpath.slice(1) : vpath;
  return clean
    .split("/")
    .map((seg) => encodeURIComponent(seg))
    .join("/");
}

export const api = {
  getStatus: (signal?: AbortSignal) =>
    apiRequest<StatusResponse>("/api/v1/status", { signal }),

  getMe: () => apiRequest<AuthMeResponse>("/api/v1/auth/me"),

  claimBrowser: (code: string, label?: string, remember = false) =>
    apiRequest<{ session: PublicSession; csrf_token: string }>(
      "/api/v1/auth/browser/claim",
      {
        method: "POST",
        body: { code, label: label || undefined, remember },
      }
    ),

  logout: () =>
    apiRequest<{ ok: boolean }>("/api/v1/auth/logout", { method: "POST" }),

  listSessions: () =>
    apiRequest<{ sessions: PublicSession[] }>("/api/v1/auth/sessions"),

  revokeSession: (id: string) =>
    apiRequest<{ ok: boolean }>(
      `/api/v1/auth/sessions/${encodeURIComponent(id)}`,
      { method: "DELETE" }
    ),

  createManualToken: (name: string, scopes: Scope[]) =>
    apiRequest<
      | { token: string; session: PublicSession }
      | { confirmation_id: string; status: "awaiting_device" }
    >("/api/v1/auth/tokens", {
      method: "POST",
      body: { name, scopes },
    }),

  pollManualToken: (id: string) =>
    apiRequest<
      | { status: "pending" }
      | { status: "approved"; token: string; session: PublicSession }
    >(`/api/v1/auth/tokens/pending/${encodeURIComponent(id)}`),

  lookupAgentPending: (code: string) =>
    apiRequest<PendingAgentInfo>(
      `/api/v1/auth/agent/pending/${encodeURIComponent(code)}`
    ),

  approveAgent: (code: string, scopes: Scope[]) =>
    apiRequest<{ confirmation_id: string; status: "awaiting_device" | "approved" }>(
      "/api/v1/auth/agent/approve",
      { method: "POST", body: { code, scopes } }
    ),

  pollAgentApproval: (id: string) =>
    apiRequest<{ status: string }>(
      `/api/v1/auth/agent/approval/${encodeURIComponent(id)}`
    ),

  getStorage: () => apiRequest<StorageResponse>("/api/v1/storage"),

  listFiles: (path: string, offset = 0, limit = 500) => {
    const qs = new URLSearchParams({
      path,
      offset: String(offset),
      limit: String(limit),
    });
    return apiRequest<FilesListResponse>(`/api/v1/files?${qs}`);
  },

  mkdir: (path: string) =>
    apiRequest<{ path: string }>("/api/v1/files/mkdir", {
      method: "POST",
      body: { path },
    }),

  movePath: (from: string, to: string, overwrite = false) =>
    apiRequest<{ from: string; to: string }>("/api/v1/files/move", {
      method: "POST",
      body: { from, to, overwrite },
    }),

  deleteFile: (vpath: string, syncId?: string) => {
    const qs = syncId ? `?sync_id=${encodeURIComponent(syncId)}` : "";
    return apiRequest<{ trashed: TrashEntry }>(
      `/api/v1/files/${encodeVirtualPath(vpath)}${qs}`,
      { method: "DELETE" }
    );
  },

  createUpload: (body: {
    path: string;
    size: number;
    sha256?: string;
    overwrite?: boolean;
    sync_id?: string;
  }) =>
    apiRequest<UploadInfo>("/api/v1/uploads", {
      method: "POST",
      body,
    }),

  patchUpload: (
    id: string,
    offset: number,
    chunk: Blob | ArrayBuffer,
    signal?: AbortSignal
  ) =>
    apiRequest<UploadInfo>(`/api/v1/uploads/${encodeURIComponent(id)}`, {
      method: "PATCH",
      rawBody: chunk,
      headers: {
        "Content-Type": "application/octet-stream",
        "Upload-Offset": String(offset),
      },
      signal,
    }),

  completeUpload: (id: string, signal?: AbortSignal) =>
    apiRequest<UploadCompleteResult>(
      `/api/v1/uploads/${encodeURIComponent(id)}/complete`,
      { method: "POST", signal }
    ),

  cancelUpload: (id: string) =>
    apiRequest<{ ok: boolean }>(`/api/v1/uploads/${encodeURIComponent(id)}`, {
      method: "DELETE",
    }),

  listTrash: () => apiRequest<{ items: TrashEntry[] }>("/api/v1/trash"),

  restoreTrash: (id: string, overwrite = false) => {
    const qs = overwrite ? "?overwrite=1" : "";
    return apiRequest<{ restored: TrashEntry }>(
      `/api/v1/trash/${encodeURIComponent(id)}/restore${qs}`,
      { method: "POST" }
    );
  },

  emptyTrash: () =>
    apiRequest<{ ok: boolean; removed: number }>("/api/v1/trash/empty", {
      method: "POST",
    }),

  getSyncStatus: () => apiRequest<SyncStatusResponse>("/api/v1/sync/status"),

  planSync: (body: {
    root: RootName;
    files: Array<{ path: string; size: number; sha256?: string }>;
    include_extra?: boolean;
    verify_sha256?: boolean;
  }) =>
    apiRequest<SyncPlanResponse>("/api/v1/sync/plan", {
      method: "POST",
      body,
    }),

  beginSync: (root: RootName, label?: string) =>
    apiRequest<SyncSessionInfo>("/api/v1/sync/begin", {
      method: "POST",
      body: { root, label },
    }),

  commitSync: (syncId: string) =>
    apiRequest<{
      sync_id: string;
      mutated_files: number;
      scan_triggered: boolean;
      job_id: string;
    }>(`/api/v1/sync/${encodeURIComponent(syncId)}/commit`, {
      method: "POST",
    }),

  cancelSync: (syncId: string) =>
    apiRequest<{ ok: boolean; sync_id: string; mutated_files: number }>(
      `/api/v1/sync/${encodeURIComponent(syncId)}`,
      { method: "DELETE" }
    ),

  getLibraryStats: () =>
    apiRequest<LibraryStatsResponse>("/api/v1/library/stats"),

  listTracks: (params: {
    query?: string;
    album?: string;
    artist?: string;
    offset?: number;
    limit?: number;
  }) => {
    const qs = new URLSearchParams();
    if (params.query) qs.set("query", params.query);
    if (params.album) qs.set("album", params.album);
    if (params.artist) qs.set("artist", params.artist);
    if (params.offset != null) qs.set("offset", String(params.offset));
    if (params.limit != null) qs.set("limit", String(params.limit));
    return apiRequest<{
      tracks: LibraryTrack[];
      total: number;
      offset: number;
      limit: number;
    }>(`/api/v1/library/tracks?${qs}`);
  },

  listAlbums: (query?: string, offset = 0, limit = 200) => {
    const qs = new URLSearchParams({
      offset: String(offset),
      limit: String(limit),
    });
    if (query) qs.set("query", query);
    return apiRequest<{
      albums: LibraryAlbum[];
      total: number;
      offset: number;
      limit: number;
    }>(`/api/v1/library/albums?${qs}`);
  },

  listArtists: (query?: string, offset = 0, limit = 200) => {
    const qs = new URLSearchParams({
      offset: String(offset),
      limit: String(limit),
    });
    if (query) qs.set("query", query);
    return apiRequest<{
      artists: LibraryArtist[];
      total: number;
      offset: number;
      limit: number;
    }>(`/api/v1/library/artists?${qs}`);
  },

  triggerScan: () =>
    apiRequest<{ job_id: string; status: string }>("/api/v1/library/scan", {
      method: "POST",
    }),

  getJobStatus: (id = "library-scan") =>
    apiRequest<JobStatusResponse>(`/api/v1/jobs/${encodeURIComponent(id)}`),

  listPlaylists: () =>
    apiRequest<{ playlists: PlaylistSummary[] }>("/api/v1/playlists"),

  getPlaylist: (name: string) =>
    apiRequest<PlaylistDetail>(
      `/api/v1/playlists/${encodeURIComponent(name)}`
    ),

  putPlaylist: (name: string, tracks: string[], root?: RootName) =>
    apiRequest<PlaylistDetail>(
      `/api/v1/playlists/${encodeURIComponent(name)}`,
      {
        method: "PUT",
        body: { tracks, root },
      }
    ),

  addPlaylistTracks: (name: string, tracks: string[], position?: number) =>
    apiRequest<PlaylistDetail>(
      `/api/v1/playlists/${encodeURIComponent(name)}/tracks`,
      {
        method: "POST",
        body: { tracks, position },
      }
    ),

  deletePlaylist: (name: string) =>
    apiRequest<{ ok: boolean; trash_id: string }>(
      `/api/v1/playlists/${encodeURIComponent(name)}`,
      { method: "DELETE" }
    ),

  getEq: () => apiRequest<EqStateDto>("/api/v1/eq"),

  putEq: (body: {
    bands: Array<{
      index: number;
      type: string;
      fc: number;
      q: number;
      gain: number;
      on: boolean;
    }>;
    preamp_auto: boolean;
    preamp_db: number;
    apply?: boolean;
  }) =>
    apiRequest<{ eq: EqStateDto; apply?: { queued?: boolean; seq?: number } | null }>(
      "/api/v1/eq",
      { method: "PUT", body }
    ),

  applyEq: () =>
    apiRequest<{ queued?: boolean; seq?: number }>("/api/v1/eq/apply", {
      method: "POST",
    }),

  restoreEq: () =>
    apiRequest<{ queued?: boolean; seq?: number }>("/api/v1/eq/restore", {
      method: "POST",
    }),

  getEqApplyResult: (seq: number) =>
    apiRequest<{ done: boolean; ok: boolean; message: string }>(
      `/api/v1/eq/apply-result?seq=${encodeURIComponent(String(seq))}`
    ),

  listEqProfiles: () => apiRequest<EqProfilesResponse>("/api/v1/eq/profiles"),

  createEqProfile: (name: string) =>
    apiRequest<{ ok: boolean; id: string; name: string }>(
      "/api/v1/eq/profiles",
      { method: "POST", body: { name } }
    ),

  updateEqProfile: (id: string) =>
    apiRequest<{ ok: boolean; id: string }>(
      `/api/v1/eq/profiles/${encodeURIComponent(id)}`,
      { method: "PUT" }
    ),

  loadEqProfile: (id: string, apply = true) =>
    apiRequest<{
      load: { ok: boolean; id: string; name: string; queued: boolean; seq: number };
      eq?: EqStateDto | null;
    }>(`/api/v1/eq/profiles/${encodeURIComponent(id)}/load`, {
      method: "POST",
      body: { apply },
    }),

  renameEqProfile: (id: string, name: string) =>
    apiRequest<{ ok: boolean; id: string; name: string }>(
      `/api/v1/eq/profiles/${encodeURIComponent(id)}`,
      { method: "PATCH", body: { name } }
    ),

  deleteEqProfile: (id: string) =>
    apiRequest<{ ok: boolean; id: string }>(
      `/api/v1/eq/profiles/${encodeURIComponent(id)}`,
      { method: "DELETE" }
    ),

  getSettings: () => apiRequest<DeviceSettingsResponse>("/api/v1/settings"),

  patchSetting: (key: string, value: number) =>
    apiRequest<{ ok: boolean; key: string }>("/api/v1/settings", {
      method: "PATCH",
      body: { key, value },
    }),

  patchPowerSettings: (patch: Partial<PowerConfigDto>) =>
    apiRequest<PowerConfigDto>("/api/v1/settings/power", {
      method: "PATCH",
      body: patch,
    }),

  patchDisplaySettings: (patch: Partial<DisplayConfigDto>) =>
    apiRequest<DisplayConfigDto>("/api/v1/settings/display", {
      method: "PATCH",
      body: patch,
    }),

  patchRegionSettings: (
    patch: Partial<Pick<RegionConfigDto, "locale" | "timezone" | "clock_24h" | "ntp_auto">>
  ) =>
    apiRequest<RegionConfigDto>("/api/v1/settings/region", {
      method: "PATCH",
      body: patch,
    }),

  patchFrontendPrefs: (
    namespace: string,
    values: Record<string, boolean | number | string>
  ) =>
    apiRequest<{
      namespace: string;
      values: Record<string, boolean | number | string>;
    }>(`/api/v1/settings/frontend/${encodeURIComponent(namespace)}`, {
      method: "PATCH",
      body: values,
    }),

  getDsp: () => apiRequest<DspStateDto>("/api/v1/dsp"),

  patchDsp: (patch: DspPatchPayload) =>
    apiRequest<DspStateDto>("/api/v1/dsp", {
      method: "PATCH",
      body: patch,
    }),
};
