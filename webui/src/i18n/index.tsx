import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useState,
  type ReactNode,
} from "react";
import { en } from "./en";
import { localizeDaemonToken, type Lang } from "./tokens";
import { zh, type TranslationKey } from "./zh";

export type { Lang } from "./tokens";
export type { TranslationKey } from "./zh";
export { localizeDaemonToken } from "./tokens";

export const LANG_STORAGE_KEY = "musicos.lang";

export type TranslationParams = Record<string, string | number>;
export type TranslateFn = (
  key: TranslationKey,
  params?: TranslationParams
) => string;

export function normalizeLang(raw: string | null | undefined): Lang | null {
  if (!raw) return null;
  const lower = raw.trim().toLowerCase();
  if (lower === "en" || lower.startsWith("en-") || lower.startsWith("en_")) {
    return "en-US";
  }
  if (lower === "zh" || lower.startsWith("zh-") || lower.startsWith("zh_")) {
    return "zh-CN";
  }
  return null;
}

function detectInitialLang(): Lang {
  try {
    const saved = normalizeLang(window.localStorage.getItem(LANG_STORAGE_KEY));
    if (saved) return saved;
  } catch {
    // Ignore restricted storage environments.
  }
  const navLang = typeof navigator !== "undefined" ? navigator.language : "";
  if (/^zh\b/i.test(navLang)) {
    return "zh-CN";
  }
  return "en-US";
}

export function translate(
  lang: Lang,
  key: TranslationKey,
  params?: TranslationParams
): string {
  const dict = lang === "en-US" ? en : zh;
  let out: string = dict[key];
  if (!params) return out;
  return out.replace(/\{([a-zA-Z0-9_]+)\}/g, (whole, name: string) => {
    const val = params[name];
    return val === undefined ? whole : String(val);
  });
}

interface I18nContextValue {
  lang: Lang;
  setLang: (next: Lang) => void;
  toggleLang: () => void;
  t: TranslateFn;
  localizeToken: (raw: string | null | undefined) => string;
}

const I18nContext = createContext<I18nContextValue | null>(null);

export function I18nProvider({ children }: { children: ReactNode }) {
  const [lang, setLangState] = useState<Lang>(detectInitialLang);

  const setLang = useCallback((next: Lang) => {
    setLangState(next);
  }, []);

  const toggleLang = useCallback(() => {
    setLangState((prev) => (prev === "zh-CN" ? "en-US" : "zh-CN"));
  }, []);

  useEffect(() => {
    document.documentElement.lang = lang;
    document.title = translate(lang, "app.docTitle");
    try {
      window.localStorage.setItem(LANG_STORAGE_KEY, lang);
    } catch {
      // Ignore storage failure.
    }
  }, [lang]);

  const t = useCallback<TranslateFn>(
    (key, params) => translate(lang, key, params),
    [lang]
  );

  const localizeToken = useCallback(
    (raw: string | null | undefined) => localizeDaemonToken(raw, lang),
    [lang]
  );

  const value = useMemo<I18nContextValue>(
    () => ({ lang, setLang, toggleLang, t, localizeToken }),
    [lang, setLang, toggleLang, t, localizeToken]
  );

  return <I18nContext.Provider value={value}>{children}</I18nContext.Provider>;
}

export function useI18n(): I18nContextValue {
  const ctx = useContext(I18nContext);
  if (!ctx) throw new Error("useI18n must be used inside I18nProvider");
  return ctx;
}
