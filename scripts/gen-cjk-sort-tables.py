#!/usr/bin/env python3
"""gen-cjk-sort-tables.py - generate compact CJK reading tables for ui_sortname.

Data source: Unicode Character Database (Unihan_Readings.txt and
Unihan_OtherMappings.txt), distributed under the Unicode License v3.

Generates:
  player/frontends/lvgl/ui/ui_sortname_cjk.h
  player/frontends/lvgl/ui/ui_sortname_pinyin.c
  player/frontends/lvgl/ui/ui_sortname_jp.c

Usage:
  python3 scripts/gen-cjk-sort-tables.py --unihan-dir /path/to/unihan
"""
from __future__ import annotations

import argparse
import os
import unicodedata

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "player", "frontends", "lvgl", "ui")

# Mandarin single-character default adjustments for music libraries where the
# Unihan primary reading is less common at the start of song/artist names.
MANDARIN_OVERRIDES = {
    "长": "chang",
    "長": "chang",
}

# Japanese single-kanji reading overrides (Hepburn romaji) used when a name is
# detected as Japanese context. Unihan kJapaneseKun/On supplies the remaining
# ~3,000 Joyo + JIS Level 1 kanji.
JP_KANJI_OVERRIDES = {
    "愛": "ai", "世": "se", "空": "sora", "初": "hatsu", "音": "oto",
    "天": "ten", "残": "zan", "紅": "kurenai", "宇": "u", "東": "to",
    "千": "sen", "百": "hyaku", "万": "man", "僕": "boku", "死": "shi",
    "駅": "eki", "真": "ma", "大": "oo", "小": "chii", "新": "shin",
    "生": "i", "一": "hito", "二": "futa", "三": "mi", "四": "yon",
    "五": "go", "六": "roku", "七": "nana", "八": "hachi", "九": "kyuu",
    "十": "juu", "月": "tsuki", "心": "kokoro", "夜": "yoru", "君": "kimi",
    "風": "kaze", "恋": "koi", "春": "haru", "夏": "natsu", "秋": "aki",
    "冬": "fuyu", "桜": "sakura", "雪": "yuki", "花": "hana", "星": "hoshi",
    "海": "umi", "光": "hikari", "夢": "yume", "涙": "namida", "雨": "ame",
    "青": "ao", "白": "shiro", "黒": "kuro", "赤": "aka", "神": "kami",
    "声": "koe", "歌": "uta", "時": "toki", "今": "ima", "明": "aka",
    "朝": "asa", "夕": "yuu", "雲": "kumo", "川": "kawa", "山": "yama",
    "森": "mori", "鳥": "tori", "猫": "neko", "犬": "inu", "人": "hito",
    "私": "watashi", "誰": "dare", "何": "nani", "好": "suki", "忘": "wasu",
    "笑": "wara", "泣": "na", "優": "yasa", "悲": "kana", "寂": "sabi",
    "美": "utsuku", "遠": "too", "静": "shizu", "命": "inochi", "瞳": "hitomi",
    "手": "te", "目": "me", "翼": "tsubasa", "影": "kage", "炎": "honoo",
    "火": "hi", "水": "mizu", "氷": "koori", "霧": "kiri", "虹": "niji",
    "嵐": "arashi", "波": "nami", "道": "michi", "街": "machi", "町": "machi",
    "扉": "tobira", "鍵": "kagi", "鏡": "kagami", "龍": "ryuu", "坂": "saka",
    "本": "moto", "久": "hisa", "石": "ishi", "米": "yone", "津": "tsu",
    "中": "naka", "島": "shima", "林": "hayashi", "藤": "fuji", "井": "i",
    "沢": "sawa", "澤": "sawa", "野": "no", "田": "ta", "高": "taka",
    "橋": "hashi", "松": "matsu", "竹": "take", "宮": "miya", "崎": "zaki",
    "浜": "hama", "倉": "kura", "木": "ki", "平": "hira", "玉": "tama",
    "尾": "o", "吉": "yoshi", "佐": "sa", "伊": "i", "渡": "wata",
    "鈴": "suzu", "加": "ka", "斉": "sai", "斎": "sai", "譲": "jou",
    "玄": "gen", "師": "shi", "多": "ta", "椎": "shii", "名": "na",
    "檎": "go", "梶": "kaji", "浦": "ura", "菅": "kan", "福": "fuku",
    "安": "a", "室": "muro", "徳": "toku", "永": "naga", "弘": "hiro",
    "之": "yuki", "源": "gen", "堅": "ken", "美": "mi", "嘉": "ka",
    "陽": "yo", "子": "ko", "誠": "makoto", "駿": "hayao", "暁": "satoru",
    "伸": "nobu", "夫": "o", "浩": "ko", "治": "ji", "将": "sho",
    "司": "ji", "康": "yasu", "典": "nori", "憲": "ken", "次": "ji",
    "琢": "taku", "克": "masaru", "輔": "suke", "晴": "haru", "臣": "omi",
    "幸": "yuki", "宏": "hiro", "貫": "nuki", "妙": "tae", "敏": "toshi",
    "詠": "ei", "豊": "yutaka", "布": "ho", "袋": "tei", "寅": "tomo",
    "泰": "yasu", "里": "ri", "緑": "ryoku", "黄": "ou", "色": "iro",
    "社": "sha", "会": "kai",
}

# Verified Japanese-only Shinjitai and Kokuji characters (absent from both
# GB2312 Simplified Chinese and Big5 Traditional Chinese) used as script hints.
JP_HINT_CHARS = sorted(set(
    "仏仮価働処凪剣匂営図塁壊壌壱売変奨嬢実対専峠巌帯帰庁広廃弐弾従徳応恵"
    "悪懐戦戯戻払抜択拝拠拡挙挿揺摂撃斉斎暁暦枠栄桜桟検榊様権歩歳気沢浄涙"
    "渋渓満滝焼犠猟獣畠発砕竜経絵絶続総緑聴脳臓舗蛍覚観訳読譲転軽辺辻込逓"
    "遅酔釈鉄鉱銭録関閲闘陥険隠雑霊顕駅験黒黙齢"
))

# High-confidence phrase overrides.
# mode:
#   0 = ALWAYS (unambiguous Japanese proper names / Vocaloid / iconic JP titles
#       even without kana, e.g. "初音miku" -> H, "坂本龍一" -> S)
#   1 = JP_ONLY (Japanese compounds when Japanese context is detected)
#   2 = ZH_ONLY (Chinese polyphone compounds when not in Japanese context)
PHRASES: list[tuple[int, str, str]] = [
    # --- Mode 0: Unambiguous Japanese artist / work prefixes ---
    (0, "初音", "hatsune"),
    (0, "鏡音", "kagamine"),
    (0, "镜音", "kagamine"),
    (0, "巡音", "megurine"),
    (0, "重音", "kasane"),
    (0, "坂本龍一", "sakamotoryuichi"),
    (0, "坂本龙一", "sakamotoryuichi"),
    (0, "坂本", "sakamoto"),
    (0, "久石譲", "hisaishijoe"),
    (0, "久石让", "hisaishijoe"),
    (0, "久石", "hisaishi"),
    (0, "米津玄師", "yonezukenshi"),
    (0, "米津玄师", "yonezukenshi"),
    (0, "米津", "yonezu"),
    (0, "宇多田光", "utadahikaru"),
    (0, "宇多田", "utada"),
    (0, "椎名林檎", "shiinaringo"),
    (0, "椎名", "shiina"),
    (0, "中島美嘉", "nakashimamika"),
    (0, "中岛美嘉", "nakashimamika"),
    (0, "中島", "nakajima"),
    (0, "中岛", "nakajima"),
    (0, "澤野弘之", "sawanohiroyuki"),
    (0, "泽野弘之", "sawanohiroyuki"),
    (0, "澤野", "sawano"),
    (0, "泽野", "sawano"),
    (0, "梶浦由記", "kajiurayuki"),
    (0, "梶浦由记", "kajiurayuki"),
    (0, "梶浦", "kajiura"),
    (0, "菅野", "kanno"),
    (0, "山下達郎", "yamashitatatsuro"),
    (0, "山下达郎", "yamashitatatsuro"),
    (0, "山下", "yamashita"),
    (0, "竹内", "takeuchi"),
    (0, "松任谷", "matsutoya"),
    (0, "福山", "fukuyama"),
    (0, "星野源", "hoshinogen"),
    (0, "星野", "hoshino"),
    (0, "藤井風", "fujiikaze"),
    (0, "藤井风", "fujiikaze"),
    (0, "藤井", "fujii"),
    (0, "浜崎", "hamasaki"),
    (0, "滨崎", "hamasaki"),
    (0, "濱崎", "hamasaki"),
    (0, "安室", "amuro"),
    (0, "倉木", "kuraki"),
    (0, "仓木", "kuraki"),
    (0, "平井", "hirai"),
    (0, "玉置", "tamaki"),
    (0, "徳永", "tokunaga"),
    (0, "德永", "tokunaga"),
    (0, "安全地帯", "anzenchitai"),
    (0, "東京事変", "tokyojihen"),
    (0, "东京事变", "tokyojihen"),
    (0, "千本桜", "senbonzakura"),
    (0, "千本樱", "senbonzakura"),
    (0, "紅蓮華", "gurenge"),
    (0, "红莲华", "gurenge"),
    (0, "乃木坂", "nogizaka"),
    (0, "櫻坂", "sakurazaka"),
    (0, "樱坂", "sakurazaka"),
    (0, "日向坂", "hinatazaka"),
    (0, "緑黄色社会", "ryokuoushoku"),
    (0, "绿黄色社会", "ryokuoushoku"),
    (0, "小田和正", "odakazumasa"),
    (0, "桑田佳祐", "kuwatakeisuke"),
    (0, "植松伸夫", "uematsunobuo"),
    (0, "下村陽子", "shimomurayoko"),
    (0, "下村阳子", "shimomurayoko"),
    (0, "神前暁", "kousakisatoru"),
    (0, "神前晓", "kousakisatoru"),
    (0, "細野晴臣", "hosonoharuomi"),
    (0, "细野晴臣", "hosonoharuomi"),
    (0, "大貫妙子", "onukitaeko"),
    (0, "大贯妙子", "onukitaeko"),
    (0, "高橋", "takahashi"),
    (0, "高桥", "takahashi"),
    (0, "尾崎", "ozaki"),
    (0, "美空", "misora"),
    (0, "川井憲次", "kawaikenji"),
    (0, "川井宪次", "kawaikenji"),
    (0, "光田康典", "mitsudayasunori"),
    (0, "目黒将司", "meguroshoji"),
    (0, "目黑将司", "meguroshoji"),
    (0, "宮崎駿", "miyazakihayao"),
    (0, "宫崎骏", "miyazakihayao"),
    (0, "新海誠", "shinkaimakoto"),
    (0, "新海诚", "shinkaimakoto"),
    (0, "矢沢永吉", "yazawaeikichi"),
    (0, "布袋寅泰", "hoteitomoyasu"),
    (0, "角松敏生", "kadomatsutoshiki"),
    (0, "松原みき", "matsubaramiki"),
    (0, "松原美纪", "matsubaramiki"),
    (0, "大滝詠一", "otakieiichi"),
    (0, "大泷咏一", "otakieiichi"),
    (0, "近藤浩治", "kondokoji"),
    (0, "高梨康治", "takanashiyasuharu"),
    (0, "鷺巣詩郎", "sagisushiro"),
    (0, "鹭巢诗郎", "sagisushiro"),
    (0, "牛尾憲輔", "ushiokensuke"),
    (0, "牛尾宪辅", "ushiokensuke"),
    (0, "横山克", "yokoyamamasaru"),
    (0, "岩崎琢", "iwasakitaku"),
    (0, "優里", "yuuri"),
    (0, "嵐", "arashi"),
    (0, "花澤", "hanazawa"),
    (0, "花泽", "hanazawa"),
    (0, "水樹", "mizuki"),
    (0, "水树", "mizuki"),
    (0, "早見", "hayami"),
    (0, "早见", "hayami"),
    (0, "茅原", "chihara"),
    (0, "雨宮", "amamiya"),
    (0, "雨宫", "amamiya"),
    (0, "佐倉", "sakura"),
    (0, "佐仓", "sakura"),
    (0, "藍井", "aoi"),
    (0, "蓝井", "aoi"),
    (0, "蒼井", "aoi"),
    (0, "苍井", "aoi"),
    (0, "黒崎", "kurosaki"),
    (0, "黑崎", "kurosaki"),
    (0, "鈴木", "suzuki"),
    (0, "铃木", "suzuki"),
    (0, "佐藤", "sato"),
    (0, "伊藤", "ito"),
    (0, "渡邊", "watanabe"),
    (0, "渡辺", "watanabe"),
    (0, "渡边", "watanabe"),
    (0, "斉藤", "saito"),
    (0, "斎藤", "saito"),
    (0, "齋藤", "saito"),
    (0, "加藤", "kato"),
    (0, "吉田", "yoshida"),
    (0, "山田", "yamada"),
    (0, "佐々木", "sasaki"),
    (0, "佐佐木", "sasaki"),
    (0, "山口", "yamaguchi"),
    (0, "松本", "matsumoto"),
    (0, "井上", "inoue"),
    (0, "木村", "kimura"),

    # --- Mode 1: Japanese context compounds ---
    (1, "世界", "sekai"),
    (1, "未来", "mirai"),
    (1, "明日", "ashita"),
    (1, "今日", "kyou"),
    (1, "昨日", "kinou"),
    (1, "毎日", "mainichi"),
    (1, "東京", "tokyo"),
    (1, "京都", "kyoto"),
    (1, "大阪", "osaka"),
    (1, "渋谷", "shibuya"),
    (1, "新宿", "shinjuku"),
    (1, "銀座", "ginza"),
    (1, "残酷", "zankoku"),
    (1, "天使", "tenshi"),
    (1, "悪魔", "akuma"),
    (1, "約束", "yakusoku"),
    (1, "物語", "monogatari"),
    (1, "記憶", "kioku"),
    (1, "永遠", "eien"),
    (1, "奇跡", "kiseki"),
    (1, "魔法", "mahou"),
    (1, "秘密", "himitsu"),
    (1, "青春", "seishun"),
    (1, "卒業", "sotsugyou"),
    (1, "時計", "tokei"),
    (1, "手紙", "tegami"),
    (1, "太陽", "taiyou"),
    (1, "宇宙", "uchuu"),
    (1, "銀河", "ginga"),
    (1, "流星", "ryuusei"),
    (1, "大好き", "daisuki"),
    (1, "大丈夫", "daijoubu"),
    (1, "初恋", "hatsukoi"),
    (1, "恋愛", "renai"),
    (1, "失恋", "shitsuren"),
    (1, "片思い", "kataomoi"),
    (1, "真夜中", "mayonaka"),

    # --- Mode 2: Chinese context polyphone compounds ---
    (2, "音乐", "yinyue"),
    (2, "音樂", "yinyue"),
    (2, "乐队", "yuedui"),
    (2, "樂隊", "yuedui"),
    (2, "乐团", "yuetuan"),
    (2, "樂團", "yuetuan"),
    (2, "乐章", "yuezhang"),
    (2, "樂章", "yuezhang"),
    (2, "乐曲", "yuequ"),
    (2, "樂曲", "yuequ"),
    (2, "乐器", "yueqi"),
    (2, "樂器", "yueqi"),
    (2, "重庆", "chongqing"),
    (2, "重慶", "chongqing"),
    (2, "重复", "chongfu"),
    (2, "重複", "chongfu"),
    (2, "重来", "chonglai"),
    (2, "重來", "chonglai"),
    (2, "重逢", "chongfeng"),
    (2, "重生", "chongsheng"),
    (2, "重新", "chongxin"),
    (2, "成长", "chengzhang"),
    (2, "成長", "chengzhang"),
    (2, "长大", "zhangda"),
    (2, "長大", "zhangda"),
    (2, "校长", "xiaozhang"),
    (2, "校長", "xiaozhang"),
    (2, "单依纯", "shanyichun"),
    (2, "單依純", "shanyichun"),
    (2, "曾轶可", "zengyike"),
    (2, "曾軼可", "zengyike"),
    (2, "曾沛慈", "zengpeici"),
    (2, "什么", "shenme"),
    (2, "什麼", "shenme"),
]


def strip_tones(s: str) -> str:
    out = []
    for ch in unicodedata.normalize("NFD", s.lower()):
        if unicodedata.category(ch) == "Mn":
            continue
        if "a" <= ch <= "z":
            out.append(ch)
    return "".join(out)


def parse_unihan(unihan_dir: str):
    readings_path = os.path.join(unihan_dir, "Unihan_Readings.txt")
    other_path = os.path.join(unihan_dir, "Unihan_OtherMappings.txt")

    mand: dict[int, str] = {}
    tghz: dict[int, str] = {}
    xhc: dict[int, str] = {}
    hanyu: dict[int, str] = {}
    jp_kun: dict[int, str] = {}
    jp_on: dict[int, str] = {}

    with open(readings_path, encoding="utf-8") as f:
        for line in f:
            if not line or line.startswith("#") or "\t" not in line:
                continue
            cp_s, key, val = line.rstrip("\n").split("\t", 2)
            cp = int(cp_s[2:], 16)
            if not (0x4E00 <= cp <= 0x9FFF):
                continue
            if key == "kMandarin":
                py = strip_tones(val.split()[0])
                if py:
                    mand[cp] = py
            elif key == "kTGHZ2013":
                py = strip_tones(val.split()[0].split(":")[-1])
                if py:
                    tghz[cp] = py
            elif key == "kXHC1983":
                py = strip_tones(val.split()[0].split(":")[-1])
                if py:
                    xhc[cp] = py
            elif key == "kHanyuPinyin":
                py = strip_tones(val.split()[0].split(":")[-1].split(",")[0])
                if py:
                    hanyu[cp] = py
            elif key == "kJapaneseKun":
                rk = strip_tones(val.split()[0])
                if rk:
                    jp_kun[cp] = rk
            elif key == "kJapaneseOn":
                ro = strip_tones(val.split()[0])
                if ro:
                    jp_on[cp] = ro

    jp_set: set[int] = set()
    with open(other_path, encoding="utf-8") as f:
        for line in f:
            if not line or line.startswith("#") or "\t" not in line:
                continue
            cp_s, key, val = line.rstrip("\n").split("\t", 2)
            cp = int(cp_s[2:], 16)
            if not (0x4E00 <= cp <= 0x9FFF):
                continue
            if key == "kJoyoKanji":
                jp_set.add(cp)
            elif key == "kJis0":
                val0 = val.split()[0]
                if len(val0) >= 2 and val0[:2].isdigit():
                    ku = int(val0[:2])
                    if 16 <= ku <= 47:
                        jp_set.add(cp)

    for ch in JP_KANJI_OVERRIDES:
        jp_set.add(ord(ch))
    for ch in JP_HINT_CHARS:
        jp_set.add(ord(ch))

    pinyin_map: list[str] = []
    for cp in range(0x4E00, 0xA000):
        ch = chr(cp)
        py = (
            MANDARIN_OVERRIDES.get(ch)
            or mand.get(cp)
            or tghz.get(cp)
            or xhc.get(cp)
            or hanyu.get(cp)
            or ""
        )
        pinyin_map.append(py)

    jp_entries: list[tuple[int, str]] = []
    for cp in sorted(jp_set):
        ch = chr(cp)
        rom = JP_KANJI_OVERRIDES.get(ch) or jp_kun.get(cp) or jp_on.get(cp)
        if rom:
            jp_entries.append((cp, rom))

    return pinyin_map, jp_entries


def write_header():
    path = os.path.join(OUT_DIR, "ui_sortname_cjk.h")
    with open(path, "w", encoding="utf-8") as f:
        f.write(
            "/* ui_sortname_cjk.h - internal CJK reading tables for ui_sortname.c.\n"
            " * Generated by scripts/gen-cjk-sort-tables.py from Unicode Unihan (Unicode-3.0).\n"
            " */\n"
            "#ifndef PLAYER_UI_SORTNAME_CJK_H\n"
            "#define PLAYER_UI_SORTNAME_CJK_H\n"
            "\n"
            "#include <stddef.h>\n"
            "#include <stdint.h>\n"
            "\n"
            "/* Mandarin Pinyin (lowercase ASCII, no tone) for U+4E00..U+9FFF, or NULL. */\n"
            "const char *ui_sortname_pinyin(uint32_t cp);\n"
            "\n"
            "/* Japanese romaji (lowercase ASCII) for common Joyo/JIS1 kanji, or NULL. */\n"
            "const char *ui_sortname_jp_kanji(uint32_t cp);\n"
            "\n"
            "/* Non-zero if cp is a Japanese-distinct Shinjitai/Kokuji script hint. */\n"
            "int ui_sortname_is_jp_hint(uint32_t cp);\n"
            "\n"
            "/* Matches a high-confidence phrase at cps[0..len-1].\n"
            " * Returns ASCII reading and sets *consumed (>0), or NULL if no match. */\n"
            "const char *ui_sortname_phrase(const uint32_t *cps, size_t len, int is_jp,\n"
            "                               size_t *consumed);\n"
            "\n"
            "#endif /* PLAYER_UI_SORTNAME_CJK_H */\n"
        )


def write_pinyin_c(pinyin_map: list[str]):
    syls = sorted({s for s in pinyin_map if s})
    syl_to_idx = {s: i + 1 for i, s in enumerate(syls)}
    idxs = [syl_to_idx.get(s, 0) for s in pinyin_map]

    path = os.path.join(OUT_DIR, "ui_sortname_pinyin.c")
    lines = [
        "/* ui_sortname_pinyin.c - Mandarin Pinyin table for U+4E00..U+9FFF.",
        " * Generated by scripts/gen-cjk-sort-tables.py from Unicode Unihan (Unicode-3.0).",
        " */",
        '#include "frontends/lvgl/ui/ui_sortname_cjk.h"',
        "",
        f"static const char *const PY_SYLS[{len(syls)}] = {{",
    ]
    for off in range(0, len(syls), 16):
        chunk = ",".join(f'"{s}"' for s in syls[off : off + 16])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint16_t PY_IDX[{len(idxs)}] = {{")
    for off in range(0, len(idxs), 48):
        chunk = ",".join(str(v) for v in idxs[off : off + 48])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append("const char *ui_sortname_pinyin(uint32_t cp) {")
    lines.append("    if (cp < 0x4E00u || cp > 0x9FFFu) return NULL;")
    lines.append("    uint16_t idx = PY_IDX[cp - 0x4E00u];")
    lines.append("    return idx ? PY_SYLS[idx - 1] : NULL;")
    lines.append("}")
    lines.append("")

    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"Wrote {path}: {len(lines)} lines, {len(syls)} syllables")


def write_jp_c(jp_entries: list[tuple[int, str]]):
    readings = sorted({r for _, r in jp_entries})
    r_to_idx = {r: i for i, r in enumerate(readings)}

    seen = set()
    phrase_rows = []
    for mode, text, reading in PHRASES:
        cps = [ord(c) for c in text]
        assert 1 <= len(cps) <= 6, f"phrase too long: {text}"
        key = (mode, tuple(cps))
        if key in seen:
            continue
        seen.add(key)
        phrase_rows.append((cps[0], -len(cps), mode, cps, reading))
    phrase_rows.sort()

    hint_cps = [ord(c) for c in JP_HINT_CHARS]

    path = os.path.join(OUT_DIR, "ui_sortname_jp.c")
    lines = [
        "/* ui_sortname_jp.c - Japanese kanji romaji, script hints, and CJK phrase table.",
        " * Generated by scripts/gen-cjk-sort-tables.py from Unicode Unihan (Unicode-3.0).",
        " */",
        '#include "frontends/lvgl/ui/ui_sortname_cjk.h"',
        "",
        f"static const char *const JP_READS[{len(readings)}] = {{",
    ]
    for off in range(0, len(readings), 16):
        chunk = ",".join(f'"{r}"' for r in readings[off : off + 16])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint16_t JP_CP[{len(jp_entries)}] = {{")
    for off in range(0, len(jp_entries), 36):
        chunk = ",".join(f"0x{cp:04X}" for cp, _ in jp_entries[off : off + 36])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint16_t JP_RIDX[{len(jp_entries)}] = {{")
    for off in range(0, len(jp_entries), 44):
        chunk = ",".join(str(r_to_idx[r]) for _, r in jp_entries[off : off + 44])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint16_t JP_HINTS[{len(hint_cps)}] = {{")
    for off in range(0, len(hint_cps), 20):
        chunk = ",".join(f"0x{cp:04X}" for cp in hint_cps[off : off + 20])
        lines.append("    " + chunk + ",")
    lines.append("};")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    uint8_t mode;   /* 0=always, 1=jp_only, 2=zh_only */")
    lines.append("    uint8_t len;")
    lines.append("    uint16_t cps[6];")
    lines.append("    const char *reading;")
    lines.append("} CjkPhrase;")
    lines.append("")
    lines.append(f"static const CjkPhrase PHRASES[{len(phrase_rows)}] = {{")
    formatted = []
    for _, _, mode, cps, reading in phrase_rows:
        padded = cps + [0] * (6 - len(cps))
        cp_str = ",".join(f"0x{c:04X}" if c else "0" for c in padded)
        formatted.append(f'{{{mode},{len(cps)},{{{cp_str}}},"{reading}"}}')
    for off in range(0, len(formatted), 2):
        lines.append("    " + ", ".join(formatted[off : off + 2]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("const char *ui_sortname_jp_kanji(uint32_t cp) {")
    lines.append("    if (cp < 0x4E00u || cp > 0x9FFFu) return NULL;")
    lines.append("    size_t lo = 0, hi = sizeof(JP_CP) / sizeof(JP_CP[0]);")
    lines.append("    while (lo < hi) {")
    lines.append("        size_t mid = lo + (hi - lo) / 2;")
    lines.append("        if (JP_CP[mid] == cp) return JP_READS[JP_RIDX[mid]];")
    lines.append("        if (JP_CP[mid] < cp) lo = mid + 1;")
    lines.append("        else hi = mid;")
    lines.append("    }")
    lines.append("    return NULL;")
    lines.append("}")
    lines.append("")
    lines.append("int ui_sortname_is_jp_hint(uint32_t cp) {")
    lines.append("    if (cp < 0x4E00u || cp > 0x9FFFu) return 0;")
    lines.append("    size_t lo = 0, hi = sizeof(JP_HINTS) / sizeof(JP_HINTS[0]);")
    lines.append("    while (lo < hi) {")
    lines.append("        size_t mid = lo + (hi - lo) / 2;")
    lines.append("        if (JP_HINTS[mid] == cp) return 1;")
    lines.append("        if (JP_HINTS[mid] < cp) lo = mid + 1;")
    lines.append("        else hi = mid;")
    lines.append("    }")
    lines.append("    return 0;")
    lines.append("}")
    lines.append("")
    lines.append("const char *ui_sortname_phrase(const uint32_t *cps, size_t len, int is_jp,")
    lines.append("                               size_t *consumed) {")
    lines.append("    if (!cps || !len) return NULL;")
    lines.append("    uint32_t first = cps[0];")
    lines.append("    size_t n = sizeof(PHRASES) / sizeof(PHRASES[0]);")
    lines.append("    size_t lo = 0, hi = n;")
    lines.append("    while (lo < hi) {")
    lines.append("        size_t mid = lo + (hi - lo) / 2;")
    lines.append("        if (PHRASES[mid].cps[0] < first) lo = mid + 1;")
    lines.append("        else hi = mid;")
    lines.append("    }")
    lines.append("    for (size_t i = lo; i < n && PHRASES[i].cps[0] == first; i++) {")
    lines.append("        const CjkPhrase *p = &PHRASES[i];")
    lines.append("        if (p->mode == 1 && !is_jp) continue;")
    lines.append("        if (p->mode == 2 && is_jp) continue;")
    lines.append("        if (p->len > len) continue;")
    lines.append("        int ok = 1;")
    lines.append("        for (size_t j = 1; j < p->len; j++) {")
    lines.append("            if (cps[j] != p->cps[j]) { ok = 0; break; }")
    lines.append("        }")
    lines.append("        if (ok) {")
    lines.append("            if (consumed) *consumed = p->len;")
    lines.append("            return p->reading;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return NULL;")
    lines.append("}")
    lines.append("")

    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"Wrote {path}: {len(lines)} lines, {len(jp_entries)} jp kanji, {len(readings)} readings, {len(phrase_rows)} phrases")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--unihan-dir", required=True)
    args = ap.parse_args()
    pinyin_map, jp_entries = parse_unihan(args.unihan_dir)
    write_header()
    write_pinyin_c(pinyin_map)
    write_jp_c(jp_entries)


if __name__ == "__main__":
    main()
