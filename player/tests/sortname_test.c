/* sortname_test.c - library name order and A-Z sections (ui_sortname.h). */
#include "frontends/lvgl/ui/ui_sortname.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; \
    printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void check_key(const char *name, const char *want) {
    char buf[160];
    ui_name_key(name, buf, sizeof buf);
    if (strcmp(buf, want) != 0) {
        fails++;
        printf("FAIL key(\"%s\") = \"%s\", want \"%s\"\n", name, buf, want);
    }
}

int main(void) {
    /* Latin, articles, accents, fullwidth, symbols */
    CHECK(ui_name_section("The Beatles") == 'B');
    CHECK(ui_name_section("the  xx") == 'X');
    CHECK(ui_name_section("The The") == 'T');
    CHECK(ui_name_section("The") == 'T');
    CHECK(ui_name_section("The ") == 'T');
    CHECK(ui_name_section("Theory") == 'T');
    CHECK(ui_name_section("A Tribe Called Quest") == 'A');
    CHECK(ui_name_section("Édith Piaf") == 'E');
    CHECK(ui_name_section("E\xCC\x81" "dith") == 'E');
    CHECK(ui_name_section("Ólafur") == 'O');
    CHECK(ui_name_section("Žižek") == 'Z');
    CHECK(ui_name_section("Łona") == 'L');
    CHECK(ui_name_section("Şebnem") == 'S');
    CHECK(ui_name_section("ＡＢＣ") == 'A');
    CHECK(ui_name_section("　心中的日月") == 'X'); /* leading fullwidth space */
    CHECK(ui_name_section("2Pac") == '#');
    CHECK(ui_name_section("~x") == '#');
    CHECK(ui_name_section("Кино") == '#');        /* Cyrillic stays in '#' */
    CHECK(ui_name_section("(What\x92s") == '#');
    CHECK(ui_name_section("") == '#');
    CHECK(ui_name_section(NULL) == '#');

    /* Mandarin Pinyin (Simplified & Traditional + polyphone phrases) */
    CHECK(ui_name_section("心中的日月") == 'X');
    check_key("心中的日月", "xinzhongderiyue");
    CHECK(ui_name_section("周杰伦") == 'Z');
    CHECK(ui_name_section("陈奕迅") == 'C');
    CHECK(ui_name_section("王菲") == 'W');
    CHECK(ui_name_section("张学友") == 'Z');
    CHECK(ui_name_section("林俊杰") == 'L');
    CHECK(ui_name_section("邓紫棋") == 'D');
    CHECK(ui_name_section("沈佳宜") == 'S');
    CHECK(ui_name_section("朴树") == 'P');
    CHECK(ui_name_section("单依纯") == 'S');
    CHECK(ui_name_section("曾轶可") == 'Z');
    CHECK(ui_name_section("长夜") == 'C');
    CHECK(ui_name_section("长大") == 'Z');
    check_key("音乐", "yinyue");
    CHECK(ui_name_section("乐队") == 'Y');
    CHECK(ui_name_section("重庆森林") == 'C');
    CHECK(ui_name_section("愛在西元前") == 'A');

    /* Japanese Kana (Hiragana, Katakana, Halfwidth, Yoon, Sokuon, Chouonpu) */
    CHECK(ui_name_section("あいみょん") == 'A');
    check_key("あいみょん", "aimyon");
    CHECK(ui_name_section("ヨルシカ") == 'Y');
    check_key("ヨルシカ", "yorushika");
    CHECK(ui_name_section("ハチ") == 'H');
    check_key("ハチ", "hachi");
    CHECK(ui_name_section("ビートルズ") == 'B');
    check_key("ビートルズ", "bitoruzu");
    CHECK(ui_name_section("ずっと真夜中でいいのに") == 'Z');
    check_key("ずっと", "zutto");
    check_key("しゃしん", "shashin");
    check_key("ファンファーレ", "fanfare");
    CHECK(ui_name_section("ﾐｸ") == 'M');
    check_key("ﾐｸ", "miku");
    CHECK(ui_name_section("ﾊﾞﾝﾄﾞ") == 'B');
    check_key("ﾊﾞﾝﾄﾞ", "bando");
    check_key("ﾊﾟﾝﾀﾞ", "panda");

    /* Japanese Kanji & mixed names (proper names + kana/Shinjitai context) */
    CHECK(ui_name_section("初音miku") == 'H');
    check_key("初音miku", "hatsunemiku");
    CHECK(ui_name_section("初音ミク") == 'H');
    check_key("初音ミク", "hatsunemiku");
    CHECK(ui_name_section("初音未来") == 'H');
    CHECK(ui_name_section("坂本龍一") == 'S');
    check_key("坂本龍一", "sakamotoryuichi");
    CHECK(ui_name_section("久石譲") == 'H');
    CHECK(ui_name_section("宇多田ヒカル") == 'U');
    CHECK(ui_name_section("米津玄師") == 'Y');
    CHECK(ui_name_section("椎名林檎") == 'S');
    CHECK(ui_name_section("中島美嘉") == 'N');
    CHECK(ui_name_section("夜に駆ける") == 'Y');
    CHECK(ui_name_section("君の名は。") == 'K');
    CHECK(ui_name_section("風の谷のナウシカ") == 'K');
    CHECK(ui_name_section("千本桜") == 'S');
    CHECK(ui_name_section("紅蓮華") == 'G');
    CHECK(ui_name_section("残酷な天使のテーゼ") == 'Z');
    CHECK(ui_name_section("春よ、来い") == 'H');
    CHECK(ui_name_section("嵐") == 'A');

    /* Korean Hangul (Revised Romanization) */
    CHECK(ui_name_section("아이유") == 'A');
    check_key("아이유", "aiyu");
    CHECK(ui_name_section("방탄소년단") == 'B');
    check_key("방탄소년단", "bangtansonyeondan");
    CHECK(ui_name_section("김광석") == 'G');
    CHECK(ui_name_section("소녀시대") == 'S');
    CHECK(ui_name_section("하현우") == 'H');
    CHECK(ui_name_section("이문세") == 'I');
    CHECK(ui_name_section("뉴진스") == 'N');
    CHECK(ui_name_section("에스파") == 'E');
    CHECK(ui_name_section("트와이스") == 'T');
    CHECK(ui_name_section("ㅋㅋ") == 'K');

    /* Expected cross-script order; packed prefix must never disagree with it. */
    static const char *const order[] = {
        "(What\x92s the Story)", "2Pac", "~x", "Кино",
        "ABBA", "あいみょん", "아이유",
        "방탄소년단", "The Beatles", "Beatles Tribute", "Björk", "Bjork 2",
        "陈奕迅",
        "Édith Piaf", "Eels",
        "김광석",
        "初音miku", "初音ミク", "久石譲",
        "君の名は。",
        "林俊杰",
        "中島美嘉",
        "坂本龍一", "소녀시대",
        "The The",
        "宇多田ヒカル",
        "王菲",
        "小苹果", "心中的日月", "雪落下的声音",
        "米津玄師", "ヨルシカ",
        "张学友", "周杰伦", "ZZ Top",
    };
    int n = (int)(sizeof order / sizeof order[0]);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            int c = ui_name_cmp(order[i], order[j]);
            CHECK(i < j ? c < 0 : i > j ? c > 0 : c == 0);
            unsigned long long a = ui_name_prefix(order[i]);
            unsigned long long b = ui_name_prefix(order[j]);
            CHECK(a == b || (a < b) == (i < j));
        }

    CHECK(ui_name_cmp("The Band", "Band") != 0);
    /* Truncation must always produce an exact prefix of the full key. */
    char small[4];
    ui_name_key("The Beatles", small, sizeof small);
    CHECK(!strcmp(small, "bea"));
    ui_name_key("初音miku", small, sizeof small);
    CHECK(!strcmp(small, "hat"));
    ui_name_key("心中的日月", small, sizeof small);
    CHECK(!strcmp(small, "xin"));
    ui_name_key("아이유", small, sizeof small);
    CHECK(!strcmp(small, "aiy"));

    /* Locale-aware CJK preference hook: ja_JP switches pure Han defaults to
     * Japanese romaji while keeping safe fallback for SC-only characters. */
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_ZH);
    CHECK(ui_name_section("未来") == 'W');
    CHECK(ui_name_section("明日") == 'M');
    CHECK(ui_name_section("東京") == 'D');
    CHECK(ui_name_section("星") == 'X');

    ui_name_set_locale("ja_JP");
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_JA);
    CHECK(ui_name_section("未来") == 'M');
    check_key("未来", "mirai");
    CHECK(ui_name_section("明日") == 'A');
    check_key("明日", "ashita");
    CHECK(ui_name_section("東京") == 'T');
    check_key("東京", "tokyo");
    CHECK(ui_name_section("世界") == 'S');
    check_key("世界", "sekai");
    CHECK(ui_name_section("星") == 'H');
    check_key("星", "hoshi");
    CHECK(ui_name_section("心") == 'K');
    CHECK(ui_name_section("月") == 'T');
    CHECK(ui_name_section("雪") == 'Y');
    CHECK(ui_name_section("爱丽丝") == 'A');   /* SC-only kanji safely falls back */

    ui_name_set_locale("ja-JP");
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_JA);
    ui_name_set_locale("JA");
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_JA);
    ui_name_set_locale("zh_CN");
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_ZH);
    CHECK(ui_name_section("心中的日月") == 'X');
    CHECK(ui_name_section("未来") == 'W');
    ui_name_set_locale("en_US");
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_ZH);
    ui_name_set_locale(NULL);
    CHECK(ui_name_cjk_pref() == UI_SORT_CJK_ZH);

    printf("sortname: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
