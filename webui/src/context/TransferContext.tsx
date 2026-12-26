import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
  type ReactNode,
} from "react";
import {
  api,
  ApiError,
  type RootName,
  type SyncPlanResponse,
  type SyncStatusResponse,
} from "../api/client";
import { uploadFileChunked } from "../api/uploader";
import { useI18n } from "../i18n";
import { useAuth } from "./AuthContext";

const AUDIO_EXTS = new Set([
  ".flac",
  ".mp3",
  ".m4a",
  ".aac",
  ".wav",
  ".alac",
  ".ogg",
  ".opus",
  ".dsf",
  ".dff",
  ".aiff",
  ".aif",
  ".wv",
  ".ape",
  ".m3u",
  ".m3u8",
  ".lrc",
  ".jpg",
  ".jpeg",
  ".png",
]);

function hasAudioOrMetaExt(name: string): boolean {
  const dot = name.lastIndexOf(".");
  if (dot < 0) return false;
  return AUDIO_EXTS.has(name.slice(dot).toLowerCase());
}

export interface SyncProgress {
  syncId?: string;
  done: number;
  total: number;
  current: string;
  pct: number;
  uploadedBytes: number;
  totalBytes: number;
  speedBps: number;
}

export interface UploadTask {
  id: string;
  name: string;
  targetPath: string;
  targetDir: string;
  uploadedBytes: number;
  totalBytes: number;
  speedBps: number;
  status: "queued" | "uploading" | "done" | "error" | "canceled";
  error?: string;
}

interface QueuedUploadItem {
  id: string;
  file: File;
  targetPath: string;
  targetDir: string;
  overwrite: boolean;
}

interface TransferContextValue {
  // Batch folder sync state
  syncStatus: SyncStatusResponse | null;
  syncRoot: RootName;
  setSyncRoot: (root: RootName) => void;
  syncPlan: SyncPlanResponse | null;
  syncPlanning: boolean;
  syncRunning: boolean;
  syncProgress: SyncProgress | null;
  syncError: string | null;
  syncNotice: string | null;
  refreshSyncStatus: () => Promise<void>;
  selectSyncFolder: (files: FileList | null) => Promise<void>;
  runBatchSync: () => Promise<void>;
  abortBatchSync: () => void;
  commitExistingSync: () => Promise<void>;
  cancelExistingSync: () => Promise<void>;

  // Direct file upload queue (FilesPage)
  uploads: UploadTask[];
  activeFileUploadCount: number;
  uploadCompletionSeq: number;
  lastUploadedDir: string | null;
  enqueueFileUploads: (
    fileList: FileList | File[],
    targetDir: string,
    overwrite: boolean
  ) => string | null;
  cancelFileUpload: (id: string) => void;
  clearFinishedUploads: () => void;
}

const TransferContext = createContext<TransferContextValue | null>(null);

export function TransferProvider({ children }: { children: ReactNode }) {
  const { authenticated, demoMode } = useAuth();
  const { t, localizeToken } = useI18n();

  // --- Batch sync state ---
  const [syncStatus, setSyncStatus] = useState<SyncStatusResponse | null>(null);
  const [syncRoot, setSyncRoot] = useState<RootName>("sd");
  const [syncPlan, setSyncPlan] = useState<SyncPlanResponse | null>(null);
  const [syncPlanning, setSyncPlanning] = useState(false);
  const [syncRunning, setSyncRunning] = useState(false);
  const [syncProgress, setSyncProgress] = useState<SyncProgress | null>(null);
  const [syncError, setSyncError] = useState<string | null>(null);
  const [syncNotice, setSyncNotice] = useState<string | null>(null);

  const localFilesRef = useRef<Map<string, File>>(new Map());
  const manifestRef = useRef<{
    root: RootName;
    files: Array<{ path: string; size: number }>;
  } | null>(null);
  const syncAbortRef = useRef<AbortController | null>(null);
  const syncRunningRef = useRef(false);

  // --- FilesPage upload queue state ---
  const [uploads, setUploads] = useState<UploadTask[]>([]);
  const [uploadCompletionSeq, setUploadCompletionSeq] = useState(0);
  const [lastUploadedDir, setLastUploadedDir] = useState<string | null>(null);

  const uploadQueueRef = useRef<QueuedUploadItem[]>([]);
  const uploadControllersRef = useRef<Map<string, AbortController>>(new Map());
  const canceledUploadIdsRef = useRef<Set<string>>(new Set());
  const uploadWorkerRunningRef = useRef(false);
  const uploadSeqRef = useRef(0);

  const refreshSyncStatus = useCallback(async () => {
    if (demoMode) {
      setSyncStatus({
        active_session: null,
        active_uploads: 0,
        quiescing: false,
      });
      return;
    }
    if (!authenticated) return;
    try {
      const s = await api.getSyncStatus();
      setSyncStatus(s);
    } catch (err) {
      setSyncError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("transfer.statusFailed")
      );
    }
  }, [authenticated, demoMode, localizeToken, t]);

  // Reset and abort all in-flight browser transfers when session logs out.
  useEffect(() => {
    if (authenticated || demoMode) return;
    syncAbortRef.current?.abort();
    syncAbortRef.current = null;
    syncRunningRef.current = false;
    localFilesRef.current = new Map();
    manifestRef.current = null;
    setSyncStatus(null);
    setSyncPlan(null);
    setSyncPlanning(false);
    setSyncRunning(false);
    setSyncProgress(null);
    setSyncError(null);
    setSyncNotice(null);

    uploadQueueRef.current = [];
    for (const ctrl of uploadControllersRef.current.values()) {
      ctrl.abort();
    }
    uploadControllersRef.current.clear();
    canceledUploadIdsRef.current.clear();
    setUploads([]);
  }, [authenticated, demoMode]);

  // Initial sync status fetch on login / demo switch.
  useEffect(() => {
    if (authenticated || demoMode) {
      void refreshSyncStatus();
    }
  }, [authenticated, demoMode, refreshSyncStatus]);

  // Poll sync status while a batch sync or remote sync session is active.
  useEffect(() => {
    if (demoMode || !authenticated || (!syncStatus?.active_session && !syncRunning)) {
      return;
    }
    const timer = window.setInterval(() => void refreshSyncStatus(), 2500);
    return () => window.clearInterval(timer);
  }, [demoMode, authenticated, syncStatus?.active_session, syncRunning, refreshSyncStatus]);

  const selectSyncFolder = useCallback(
    async (files: FileList | null) => {
      if (!files || files.length === 0) return;
      setSyncError(null);
      setSyncNotice(null);

      const targetRoot = syncRoot;
      const map = new Map<string, File>();
      const manifest: Array<{ path: string; size: number }> = [];

      for (const file of Array.from(files)) {
        if (!hasAudioOrMetaExt(file.name)) continue;
        const rawRel = file.webkitRelativePath || file.name;
        // Strip top-level chosen folder name so subdirectories map cleanly under /<root>.
        const parts = rawRel.split("/").filter(Boolean);
        const rel = parts.length > 1 ? parts.slice(1).join("/") : parts[0];
        if (!rel) continue;
        const vpath = `/${targetRoot}/${rel}`;
        map.set(vpath, file);
        manifest.push({ path: rel, size: file.size });
      }

      localFilesRef.current = map;
      manifestRef.current = { root: targetRoot, files: manifest };

      if (manifest.length === 0) {
        setSyncPlan(null);
        setSyncError(t("transfer.noMediaInFolder"));
        return;
      }

      if (demoMode) {
        setSyncPlan({
          root: targetRoot,
          missing: manifest.slice(0, 5).map((m) => ({
            path: `/${targetRoot}/${m.path}`,
            size: m.size,
            reason: "missing",
          })),
          changed: [],
          unchanged_count: Math.max(0, manifest.length - 5),
          extra: [],
          space: {
            required_bytes: manifest.slice(0, 5).reduce((a, b) => a + b.size, 0),
            available_bytes: 89.8 * 1024 ** 3,
            reserve_bytes: 8 * 1024 ** 2,
            fits: true,
          },
        });
        return;
      }

      setSyncPlanning(true);
      try {
        const res = await api.planSync({
          root: targetRoot,
          files: manifest,
          include_extra: true,
          verify_sha256: false,
        });
        setSyncPlan(res);
      } catch (err) {
        setSyncPlan(null);
        setSyncError(
          err instanceof ApiError
            ? localizeToken(err.message)
            : t("transfer.planFailed")
        );
      } finally {
        setSyncPlanning(false);
      }
    },
    [demoMode, localizeToken, syncRoot, t]
  );

  const runBatchSync = useCallback(async () => {
    if (!syncPlan || demoMode || syncRunningRef.current) return;
    const planSnapshot = syncPlan;
    const queue = [...planSnapshot.missing, ...planSnapshot.changed];
    if (queue.length === 0) return;

    syncRunningRef.current = true;
    setSyncRunning(true);
    setSyncError(null);
    setSyncNotice(null);
    const controller = new AbortController();
    syncAbortRef.current = controller;

    const totalBytes = queue.reduce(
      (sum, item) => sum + (localFilesRef.current.get(item.path)?.size ?? item.size),
      0
    );
    let completedBytes = 0;

    let syncId: string | null = null;
    try {
      const session = await api.beginSync(planSnapshot.root, "webui-folder-sync");
      syncId = session.sync_id;
      void refreshSyncStatus();

      for (let i = 0; i < queue.length; i++) {
        if (controller.signal.aborted) {
          throw new DOMException("Sync canceled", "AbortError");
        }
        const item = queue[i];
        const file = localFilesRef.current.get(item.path);
        if (!file) continue;

        setSyncProgress({
          syncId,
          done: i,
          total: queue.length,
          current: item.path,
          pct: 0,
          uploadedBytes: completedBytes,
          totalBytes,
          speedBps: 0,
        });

        const isChanged = planSnapshot.changed.some((c) => c.path === item.path);
        const activeSyncId = syncId;
        await uploadFileChunked(file, item.path, {
          overwrite: isChanged,
          syncId: activeSyncId,
          signal: controller.signal,
          onProgress: (p) => {
            const pct =
              p.totalBytes > 0
                ? Math.round((p.uploadedBytes / p.totalBytes) * 100)
                : 100;
            setSyncProgress({
              syncId: activeSyncId,
              done: i,
              total: queue.length,
              current: item.path,
              pct,
              uploadedBytes: completedBytes + p.uploadedBytes,
              totalBytes,
              speedBps: p.speedBps,
            });
          },
        });
        completedBytes += file.size;
      }

      const committed = await api.commitSync(syncId);
      syncId = null;
      setSyncProgress(null);
      setSyncNotice(
        committed.scan_triggered
          ? t("transfer.syncCompleteScan", { count: committed.mutated_files })
          : t("transfer.syncComplete", { count: committed.mutated_files })
      );
      setSyncPlan(null);
      localFilesRef.current = new Map();
      manifestRef.current = null;
    } catch (err) {
      if (syncId) {
        await api.cancelSync(syncId).catch(() => {});
      }
      const aborted = err instanceof DOMException && err.name === "AbortError";
      setSyncError(
        aborted
          ? t("transfer.syncCanceled")
          : err instanceof ApiError
          ? localizeToken(err.message)
          : t("transfer.syncAborted")
      );
      setSyncProgress(null);
      // Best-effort refresh of diff plan so already-uploaded files drop out of the queue.
      const savedManifest = manifestRef.current;
      if (savedManifest && savedManifest.files.length > 0) {
        api
          .planSync({
            root: savedManifest.root,
            files: savedManifest.files,
            include_extra: true,
            verify_sha256: false,
          })
          .then((updated) => setSyncPlan(updated))
          .catch(() => {});
      }
    } finally {
      syncAbortRef.current = null;
      syncRunningRef.current = false;
      setSyncRunning(false);
      void refreshSyncStatus();
    }
  }, [demoMode, localizeToken, refreshSyncStatus, syncPlan, t]);

  const abortBatchSync = useCallback(() => {
    syncAbortRef.current?.abort();
  }, []);

  const commitExistingSync = useCallback(async () => {
    if (!syncStatus?.active_session || demoMode || syncRunningRef.current) return;
    setSyncError(null);
    try {
      await api.commitSync(syncStatus.active_session.sync_id);
      setSyncNotice(t("transfer.committedAndScanning"));
      void refreshSyncStatus();
    } catch (err) {
      setSyncError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("transfer.commitFailed")
      );
    }
  }, [demoMode, localizeToken, refreshSyncStatus, syncStatus?.active_session, t]);

  const cancelExistingSync = useCallback(async () => {
    if (!syncStatus?.active_session || demoMode || syncRunningRef.current) return;
    setSyncError(null);
    try {
      await api.cancelSync(syncStatus.active_session.sync_id);
      setSyncNotice(t("transfer.sessionCanceled"));
      void refreshSyncStatus();
    } catch (err) {
      setSyncError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("transfer.cancelFailed")
      );
    }
  }, [demoMode, localizeToken, refreshSyncStatus, syncStatus?.active_session, t]);

  // --- Sequential upload queue worker for FilesPage ---
  const drainUploadQueue = useCallback(async () => {
    if (uploadWorkerRunningRef.current) return;
    uploadWorkerRunningRef.current = true;
    try {
      while (uploadQueueRef.current.length > 0) {
        const item = uploadQueueRef.current.shift()!;
        if (canceledUploadIdsRef.current.delete(item.id)) {
          continue;
        }

        const controller = new AbortController();
        uploadControllersRef.current.set(item.id, controller);

        setUploads((prev) =>
          prev.map((t) => (t.id === item.id ? { ...t, status: "uploading" } : t))
        );

        try {
          await uploadFileChunked(item.file, item.targetPath, {
            overwrite: item.overwrite,
            signal: controller.signal,
            onProgress: (p) => {
              setUploads((prev) =>
                prev.map((t) =>
                  t.id === item.id
                    ? {
                        ...t,
                        uploadedBytes: p.uploadedBytes,
                        totalBytes: p.totalBytes,
                        speedBps: p.speedBps,
                      }
                    : t
                )
              );
            },
          });
          setUploads((prev) =>
            prev.map((t) =>
              t.id === item.id
                ? { ...t, status: "done", uploadedBytes: t.totalBytes }
                : t
            )
          );
          setLastUploadedDir(item.targetDir);
          setUploadCompletionSeq((seq) => seq + 1);
        } catch (err) {
          const aborted = err instanceof DOMException && err.name === "AbortError";
          const msg =
            err instanceof ApiError
              ? localizeToken(err.message)
              : aborted
              ? t("transfer.canceled")
              : t("transfer.uploadFailed");
          setUploads((prev) =>
            prev.map((t) =>
              t.id === item.id
                ? {
                    ...t,
                    status: aborted ? "canceled" : "error",
                    error: msg,
                  }
                : t
            )
          );
        } finally {
          uploadControllersRef.current.delete(item.id);
          canceledUploadIdsRef.current.delete(item.id);
        }
      }
    } finally {
      uploadWorkerRunningRef.current = false;
    }
  }, [localizeToken, t]);

  const enqueueFileUploads = useCallback(
    (
      fileList: FileList | File[],
      targetDir: string,
      overwrite: boolean
    ): string | null => {
      const files = Array.from(fileList);
      if (files.length === 0) return null;
      if (demoMode) {
        return t("transfer.offlineUploadHint");
      }

      const cleanDir = targetDir.replace(/\/+$/, "");
      const queuedItems: QueuedUploadItem[] = [];
      const newTasks: UploadTask[] = [];

      for (const file of files) {
        const id = `${Date.now()}-${++uploadSeqRef.current}-${file.name}`;
        const targetPath = `${cleanDir}/${file.name}`;
        queuedItems.push({
          id,
          file,
          targetPath,
          targetDir: cleanDir || "/",
          overwrite,
        });
        newTasks.push({
          id,
          name: file.name,
          targetPath,
          targetDir: cleanDir || "/",
          uploadedBytes: 0,
          totalBytes: file.size,
          speedBps: 0,
          status: "queued",
        });
      }

      setUploads((prev) => [...newTasks, ...prev]);
      uploadQueueRef.current.push(...queuedItems);
      void drainUploadQueue();
      return null;
    },
    [demoMode, drainUploadQueue, t]
  );

  const cancelFileUpload = useCallback(
    (id: string) => {
      canceledUploadIdsRef.current.add(id);
      const activeCtrl = uploadControllersRef.current.get(id);
      if (activeCtrl) {
        activeCtrl.abort();
        return;
      }
      uploadQueueRef.current = uploadQueueRef.current.filter((q) => q.id !== id);
      setUploads((prev) =>
        prev.map((tItem) =>
          tItem.id === id && tItem.status === "queued"
            ? { ...tItem, status: "canceled", error: t("transfer.canceled") }
            : tItem
        )
      );
    },
    [t]
  );

  const clearFinishedUploads = useCallback(() => {
    setUploads((prev) =>
      prev.filter((u) => u.status === "queued" || u.status === "uploading")
    );
  }, []);

  const activeFileUploadCount = useMemo(
    () =>
      uploads.filter((u) => u.status === "queued" || u.status === "uploading")
        .length,
    [uploads]
  );

  return (
    <TransferContext.Provider
      value={{
        syncStatus,
        syncRoot,
        setSyncRoot,
        syncPlan,
        syncPlanning,
        syncRunning,
        syncProgress,
        syncError,
        syncNotice,
        refreshSyncStatus,
        selectSyncFolder,
        runBatchSync,
        abortBatchSync,
        commitExistingSync,
        cancelExistingSync,
        uploads,
        activeFileUploadCount,
        uploadCompletionSeq,
        lastUploadedDir,
        enqueueFileUploads,
        cancelFileUpload,
        clearFinishedUploads,
      }}
    >
      {children}
    </TransferContext.Provider>
  );
}

export function useTransfer(): TransferContextValue {
  const ctx = useContext(TransferContext);
  if (!ctx) throw new Error("useTransfer must be used inside TransferProvider");
  return ctx;
}
