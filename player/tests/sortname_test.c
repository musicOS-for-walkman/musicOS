/* sortname_test.c - library name order and A-Z sections (ui_sortname.h). */
#include "frontends/lvgl/ui/ui_sortname.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; \
    printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int main(void) {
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
    CHECK(ui_name_section("2Pac") == '#');
    CHECK(ui_name_section("~x") == '#');
    CHECK(ui_name_section("坂本龍一") == '#');
    CHECK(ui_name_section("(What\x92s") == '#');
    CHECK(ui_name_section("") == '#');
    CHECK(ui_name_section(NULL) == '#');

    /* Expected order; the packed prefix must never disagree with it. */
    static const char *const order[] = {
        "(What\x92s the Story)", "2Pac", "~x", "坂本龍一", "ABBA",
        "The Beatles", "Beatles Tribute", "Björk", "Bjork 2", "Édith Piaf",
        "Eels", "The The", "ZZ Top",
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
    char small[4];
    ui_name_key("The Beatles", small, sizeof small);
    CHECK(!strcmp(small, "bea"));
    printf("sortname: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
