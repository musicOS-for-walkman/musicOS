import { translate, type Lang } from "../i18n";

const KB = 1024;
const MB = 1024 ** 2;
const GB = 1024 ** 3;

export function formatBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes < 0) return "—";
  if (bytes >= GB) return `${(bytes / GB).toFixed(1)} GB`;
  if (bytes >= MB) return `${(bytes / MB).toFixed(1)} MB`;
  if (bytes >= KB) return `${Math.round(bytes / KB)} KB`;
  return `${bytes} B`;
}

export function formatDuration(seconds: number | undefined): string {
  if (!seconds || seconds <= 0) return "—";
  const s = Math.floor(seconds);
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const rem = s % 60;
  if (h > 0) {
    return `${h}:${String(m).padStart(2, "0")}:${String(rem).padStart(2, "0")}`;
  }
  return `${m}:${String(rem).padStart(2, "0")}`;
}

export function formatHours(seconds: number): string {
  if (!seconds || seconds <= 0) return "0 h";
  return `${(seconds / 3600).toFixed(1)} h`;
}

export function formatEpoch(ts: number, lang: Lang = "en-US"): string {
  if (!ts || ts <= 0) return "—";
  const d = new Date(ts * 1000);
  const now = Date.now();
  const diffS = Math.floor((now - d.getTime()) / 1000);
  if (diffS >= 0 && diffS < 60) return translate(lang, "common.justNow");
  if (diffS >= 60 && diffS < 3600) {
    return translate(lang, "common.minutesAgo", { n: Math.floor(diffS / 60) });
  }
  if (diffS >= 3600 && diffS < 86400) {
    return translate(lang, "common.hoursAgo", { n: Math.floor(diffS / 3600) });
  }
  const mm = String(d.getMonth() + 1).padStart(2, "0");
  const dd = String(d.getDate()).padStart(2, "0");
  const hh = String(d.getHours()).padStart(2, "0");
  const mi = String(d.getMinutes()).padStart(2, "0");
  return `${mm}-${dd} ${hh}:${mi}`;
}

export function formatCountdown(sec: number): string {
  const s = Math.max(0, Math.floor(sec));
  const m = Math.floor(s / 60);
  const rem = s % 60;
  return `${m}:${String(rem).padStart(2, "0")}`;
}
