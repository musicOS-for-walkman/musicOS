/**
 * Direct TypeScript port of musicOS `player/shared/wire/eq_math.c`
 * (CXD3778GF 5-band hardware biquad PEQ @ 176.4 kHz / 192 kHz tone clock).
 */

import type { TranslationKey } from "../i18n";

export type EqFilterType =
  | "low_shelf"
  | "peak"
  | "high_shelf"
  | "notch"
  | "all_pass";

export interface EqBand {
  index: number;
  type: EqFilterType;
  fc: number;
  q: number;
  gain: number;
  on: boolean;
}

export interface EqCoef {
  b0: number;
  b1: number;
  b2: number;
  a1: number;
  a2: number;
}

export interface EqChain {
  fs: number;
  grid: number[];
  coef: EqCoef[];
  sectionDb: number[][];
  combined: number[];
  preamp: number;
  rawPeak: number;
  peak: number;
  bandValid: boolean[];
  allValid: boolean;
}

export const EQ_BANDS = 5;
export const EQ_GRID_N = 241;
const EQ_Q37_SCALE = 137438953472.0; // 2^37
const EQ_Q39_LIMIT = 549755813888.0; // 2^39

export const FILTER_TYPE_LABEL_KEYS: Record<EqFilterType, TranslationKey> = {
  low_shelf: "eq.filterLowShelf",
  peak: "eq.filterPeak",
  high_shelf: "eq.filterHighShelf",
  notch: "eq.filterNotch",
  all_pass: "eq.filterAllPass",
};

export function clamp(v: number, lo: number, hi: number): number {
  return Math.min(hi, Math.max(lo, v));
}

export function defaultBands(): EqBand[] {
  return [
    { index: 0, type: "low_shelf", fc: 80, q: 0.7, gain: 0, on: true },
    { index: 1, type: "peak", fc: 250, q: 1.0, gain: 0, on: true },
    { index: 2, type: "peak", fc: 1000, q: 1.0, gain: 0, on: true },
    { index: 3, type: "peak", fc: 4000, q: 1.0, gain: 0, on: true },
    { index: 4, type: "high_shelf", fc: 12000, q: 0.7, gain: 0, on: true },
  ];
}

export function demoBands(): EqBand[] {
  return [
    { index: 0, type: "low_shelf", fc: 70, q: 0.7, gain: 4.0, on: true },
    { index: 1, type: "peak", fc: 320, q: 1.2, gain: -2.0, on: true },
    { index: 2, type: "peak", fc: 1100, q: 1.0, gain: 1.5, on: true },
    { index: 3, type: "peak", fc: 5200, q: 2.2, gain: -3.0, on: true },
    { index: 4, type: "high_shelf", fc: 10500, q: 0.7, gain: 2.0, on: true },
  ];
}

export const BUILTIN_PRESETS: Array<{
  id: string;
  labelKey: TranslationKey;
  bands: () => EqBand[];
}> = [
  {
    id: "flat",
    labelKey: "eq.presetFlat",
    bands: () => defaultBands(),
  },
  {
    id: "bass",
    labelKey: "eq.presetBass",
    bands: () => {
      const b = defaultBands();
      b[0].gain = 5.0;
      b[1].gain = 2.5;
      return b;
    },
  },
  {
    id: "vocal",
    labelKey: "eq.presetVocal",
    bands: () => {
      const b = defaultBands();
      b[0].gain = -1.0;
      b[1].gain = -0.5;
      b[2].gain = 2.5;
      b[3].gain = 0.5;
      b[4].gain = 1.0;
      return b;
    },
  },
  {
    id: "treble",
    labelKey: "eq.presetTreble",
    bands: () => {
      const b = defaultBands();
      b[3].gain = 2.0;
      b[4].gain = 4.0;
      return b;
    },
  },
];

export function eqBiquad(band: EqBand, fs: number): EqCoef {
  if (fs <= 0) return { b0: 1, b1: 0, b2: 0, a1: 0, a2: 0 };
  const gain = band.gain;
  const q = band.q > 0 ? band.q : 1.0;
  const fc = clamp(band.fc, 1.0, fs * 0.499);
  const A = Math.pow(10, gain / 40.0);
  const w0 = (2 * Math.PI * fc) / fs;
  const cw = Math.cos(w0);
  const sw = Math.sin(w0);
  const alpha = sw / (2 * q);

  let b0 = 1,
    b1 = 0,
    b2 = 0,
    a0 = 1,
    a1 = 0,
    a2 = 0;

  switch (band.type) {
    case "low_shelf": {
      const ap1 = A + 1;
      const am1 = A - 1;
      const sq = 2 * Math.sqrt(A) * alpha;
      b0 = A * (ap1 - am1 * cw + sq);
      b1 = 2 * A * (am1 - ap1 * cw);
      b2 = A * (ap1 - am1 * cw - sq);
      a0 = ap1 + am1 * cw + sq;
      a1 = -2 * (am1 + ap1 * cw);
      a2 = ap1 + am1 * cw - sq;
      break;
    }
    case "high_shelf": {
      const ap1 = A + 1;
      const am1 = A - 1;
      const sq = 2 * Math.sqrt(A) * alpha;
      b0 = A * (ap1 + am1 * cw + sq);
      b1 = -2 * A * (am1 + ap1 * cw);
      b2 = A * (ap1 + am1 * cw - sq);
      a0 = ap1 - am1 * cw + sq;
      a1 = 2 * (am1 - ap1 * cw);
      a2 = ap1 - am1 * cw - sq;
      break;
    }
    case "notch":
      b0 = 1;
      b1 = -2 * cw;
      b2 = 1;
      a0 = 1 + alpha;
      a1 = -2 * cw;
      a2 = 1 - alpha;
      break;
    case "all_pass":
      b0 = 1 - alpha;
      b1 = -2 * cw;
      b2 = 1 + alpha;
      a0 = 1 + alpha;
      a1 = -2 * cw;
      a2 = 1 - alpha;
      break;
    case "peak":
    default:
      b0 = 1 + alpha * A;
      b1 = -2 * cw;
      b2 = 1 - alpha * A;
      a0 = 1 + alpha / A;
      a1 = -2 * cw;
      a2 = 1 - alpha / A;
      break;
  }

  if (!Number.isFinite(a0) || a0 === 0) {
    return { b0: 1, b1: 0, b2: 0, a1: 0, a2: 0 };
  }
  return {
    b0: b0 / a0,
    b1: b1 / a0,
    b2: b2 / a0,
    a1: a1 / a0,
    a2: a2 / a0,
  };
}

export function eqResponseDb(c: EqCoef, f: number, fs: number): number {
  if (f <= 0 || fs <= 0) return 0;
  const w = (2 * Math.PI * f) / fs;
  const cw = Math.cos(w);
  const sw = Math.sin(w);
  const c2 = Math.cos(2 * w);
  const s2 = Math.sin(2 * w);
  const nr = c.b0 + c.b1 * cw + c.b2 * c2;
  const ni = -(c.b1 * sw + c.b2 * s2);
  const dr = 1 + c.a1 * cw + c.a2 * c2;
  const di = -(c.a1 * sw + c.a2 * s2);
  const n = Math.max(1e-24, nr * nr + ni * ni);
  const d = Math.max(1e-24, dr * dr + di * di);
  return 10 * Math.log10(n / d);
}

export function eqIsStableAndEncodable(c: EqCoef): boolean {
  const vals = [c.b0, c.b1, c.b2, c.a1, c.a2];
  for (const v of vals) {
    if (!Number.isFinite(v)) return false;
    if (Math.abs(Math.round(v * EQ_Q37_SCALE)) >= EQ_Q39_LIMIT) return false;
  }
  const disc = c.a1 * c.a1 - 4 * c.a2;
  if (disc >= 0) {
    const r1 = (-c.a1 + Math.sqrt(disc)) / 2;
    const r2 = (-c.a1 - Math.sqrt(disc)) / 2;
    return Math.abs(r1) < 1 - 1e-9 && Math.abs(r2) < 1 - 1e-9;
  }
  return Math.abs(c.a2) < 1 - 1e-9;
}

export function eqComputeChain(
  bands: EqBand[],
  preampAuto: boolean,
  preampManual: number,
  family: number
): EqChain {
  const fs = family === 1 ? 192000 : 176400;
  const grid: number[] = new Array(EQ_GRID_N);
  for (let i = 0; i < EQ_GRID_N; i++) {
    grid[i] = 20 * Math.pow(1000, i / (EQ_GRID_N - 1));
  }

  const coef: EqCoef[] = [];
  const sectionDb: number[][] = [];
  const bandValid: boolean[] = [];

  for (let b = 0; b < EQ_BANDS; b++) {
    const band = bands[b] ?? defaultBands()[b];
    const c = eqBiquad(band, fs);
    coef.push(c);
    const inRange =
      band.fc >= 20 &&
      band.fc <= 20000 &&
      band.q >= 0.1 &&
      band.q <= 10.0 &&
      band.gain >= -12 &&
      band.gain <= 12;
    bandValid.push(!band.on || (inRange && eqIsStableAndEncodable(c)));
    const resp = new Array<number>(EQ_GRID_N);
    for (let i = 0; i < EQ_GRID_N; i++) {
      resp[i] = eqResponseDb(c, grid[i], fs);
    }
    sectionDb.push(resp);
  }

  const combined = new Array<number>(EQ_GRID_N);
  let rawPeak = -Infinity;
  for (let i = 0; i < EQ_GRID_N; i++) {
    let sum = 0;
    for (let b = 0; b < EQ_BANDS; b++) {
      if (bands[b]?.on) sum += sectionDb[b][i];
    }
    combined[i] = sum;
    if (sum > rawPeak) rawPeak = sum;
  }
  if (!Number.isFinite(rawPeak)) rawPeak = 0;

  const preamp = preampAuto
    ? rawPeak > -1.0
      ? clamp(-1.0 - rawPeak, -24.0, 0.0)
      : 0.0
    : clamp(preampManual, -24.0, 0.0);

  let peak = preamp;
  for (let i = 0; i < EQ_GRID_N; i++) {
    combined[i] += preamp;
    if (combined[i] > peak) peak = combined[i];
  }

  return {
    fs,
    grid,
    coef,
    sectionDb,
    combined,
    preamp,
    rawPeak,
    peak,
    bandValid,
    allValid: bandValid.every(Boolean),
  };
}

export function formatHz(f: number): string {
  if (f >= 1000) {
    const k = f / 1000;
    return `${Number(k.toFixed(k >= 10 ? 1 : 2))} kHz`;
  }
  return `${Math.round(f)} Hz`;
}

export function formatDb(db: number): string {
  const rounded = Math.round(db * 10) / 10;
  if (rounded > 0) return `+${rounded.toFixed(1)} dB`;
  return `${rounded.toFixed(1)} dB`;
}

/**
 * Parse EqualizerAPO / AutoEQ / Squiglink PEQ text into up to 5 hardware bands.
 */
export function parseAutoEqText(raw: string): {
  bands: EqBand[];
  preampDb: number | null;
  parsedCount: number;
  truncated: boolean;
} {
  let preampDb: number | null = null;
  const parsed: EqBand[] = [];

  for (const line of raw.split(/\r?\n/)) {
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) continue;

    const preMatch = /^Preamp:\s*([+-]?\d+(?:\.\d+)?)\s*dB/i.exec(trimmed);
    if (preMatch) {
      preampDb = clamp(Number(preMatch[1]), -24, 0);
      continue;
    }

    const fltMatch =
      /^Filter\s*\d*\s*:\s*(ON|OFF)\s+([A-Z0-9_]+)\s+Fc\s+(\d+(?:\.\d+)?)\s*Hz(?:\s+Gain\s+([+-]?\d+(?:\.\d+)?)\s*dB)?(?:\s+Q\s+(\d+(?:\.\d+)?))?/i.exec(
        trimmed
      );
    if (!fltMatch) continue;

    const on = fltMatch[1].toUpperCase() === "ON";
    const kindRaw = fltMatch[2].toUpperCase();
    let type: EqFilterType = "peak";
    if (kindRaw.startsWith("LS")) type = "low_shelf";
    else if (kindRaw.startsWith("HS")) type = "high_shelf";
    else if (kindRaw === "NO" || kindRaw === "NOTCH") type = "notch";
    else if (kindRaw === "AP") type = "all_pass";

    const fc = clamp(Number(fltMatch[3]), 20, 20000);
    const gain = clamp(fltMatch[4] != null ? Number(fltMatch[4]) : 0, -12, 12);
    const q = clamp(fltMatch[5] != null ? Number(fltMatch[5]) : 0.71, 0.1, 10.0);

    parsed.push({
      index: parsed.length,
      type,
      fc: Math.round(fc * 10) / 10,
      q: Math.round(q * 100) / 100,
      gain: Math.round(gain * 10) / 10,
      on,
    });
  }

  const truncated = parsed.length > EQ_BANDS;
  const out = defaultBands();
  for (let i = 0; i < EQ_BANDS; i++) {
    if (i < parsed.length) {
      out[i] = { ...parsed[i], index: i };
    } else {
      out[i] = { ...out[i], on: false, gain: 0 };
    }
  }

  return {
    bands: out,
    preampDb,
    parsedCount: parsed.length,
    truncated,
  };
}

export function formatAutoEqText(bands: EqBand[], preampDb: number): string {
  const lines = [`Preamp: ${preampDb.toFixed(1)} dB`];
  const typeTag: Record<EqFilterType, string> = {
    low_shelf: "LSC",
    peak: "PK",
    high_shelf: "HSC",
    notch: "NO",
    all_pass: "AP",
  };
  bands.forEach((b, i) => {
    lines.push(
      `Filter ${i + 1}: ${b.on ? "ON" : "OFF"} ${typeTag[b.type]} Fc ${b.fc} Hz Gain ${b.gain.toFixed(1)} dB Q ${b.q.toFixed(2)}`
    );
  });
  return lines.join("\n");
}
