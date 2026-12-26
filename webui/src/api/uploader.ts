import { api, type UploadCompleteResult } from "./client";

const DEFAULT_CHUNK_SIZE = 256 * 1024;

export interface UploadProgress {
  uploadId?: string;
  uploadedBytes: number;
  totalBytes: number;
  speedBps: number;
}

/**
 * Resumable chunked uploader over `/api/v1/uploads`.
 * Works reliably over plain LAN HTTP (never depends on `crypto.subtle` which
 * browsers disable on non-HTTPS non-localhost origins).
 */
export async function uploadFileChunked(
  file: File,
  targetVirtualPath: string,
  opts: {
    overwrite?: boolean;
    syncId?: string;
    signal?: AbortSignal;
    onProgress?: (p: UploadProgress) => void;
  } = {}
): Promise<UploadCompleteResult> {
  const created = await api.createUpload({
    path: targetVirtualPath,
    size: file.size,
    overwrite: opts.overwrite ?? false,
    sync_id: opts.syncId,
  });

  const chunkSize = Math.max(64 * 1024, created.chunk_size || DEFAULT_CHUNK_SIZE);
  let offset = created.offset;
  const startedAt = performance.now();

  opts.onProgress?.({
    uploadId: created.upload_id,
    uploadedBytes: offset,
    totalBytes: file.size,
    speedBps: 0,
  });

  try {
    while (offset < file.size) {
      if (opts.signal?.aborted) {
        throw new DOMException("Upload aborted", "AbortError");
      }
      const end = Math.min(offset + chunkSize, file.size);
      const slice = file.slice(offset, end);
      const updated = await api.patchUpload(
        created.upload_id,
        offset,
        slice,
        opts.signal
      );
      offset = updated.offset;
      const elapsedS = Math.max(0.05, (performance.now() - startedAt) / 1000);
      opts.onProgress?.({
        uploadId: created.upload_id,
        uploadedBytes: offset,
        totalBytes: file.size,
        speedBps: offset / elapsedS,
      });
    }

    return await api.completeUpload(created.upload_id, opts.signal);
  } catch (err) {
    // Best-effort server cleanup so concurrency slot (max 2) is freed immediately.
    await api.cancelUpload(created.upload_id).catch(() => {});
    throw err;
  }
}
