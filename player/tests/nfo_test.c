/* nfo_test.c - album.nfo and artist.nfo (ui_nfo.h).  With file names as
 * arguments it reads those instead and prints what it found. */
#include "frontends/lvgl/ui/ui_nfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; \
    printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static UiNfo n;
static int parse(const char *root, const char *xml) {
    ui_nfo_free(&n);
    return ui_nfo_parse(xml, strlen(xml), root, &n);
}
static int text_is(const char *want) {
    if (n.text && !strcmp(n.text, want)) return 1;
    printf("  got: %s\n", n.text ? n.text : "(none)");
    return 0;
}

static void test_album(void) {
    CHECK(parse("album",
        "\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- made > by hand --><album>\n"
        "<title>T</title><review>One &amp; two.\r\n\r\n  Three\t four &#8212; &#x27;x&#x27;.</review>"
        "<year>2005</year><premiered>2005-09-20</premiered><genre>Rock</genre>"
        "<genre>Pop</genre><studio>Low Tide</studio><label>Other</label>"
        "<track><title>Song</title><genre>Wrong</genre><review>Wrong</review></track>"
        "</album>") == 0);
    CHECK(text_is("One & two.\nThree four \xE2\x80\x94 'x'."));
    CHECK(!strcmp(n.genre, "Rock, Pop"));
    CHECK(!strcmp(n.label, "Low Tide"));
    CHECK(n.year == 2005 && n.month == 9 && n.day == 20);

    /* The exact date wins in any order; a bad one is only a year. */
    CHECK(parse("album", "<album><releasedate>1999-01-02</releasedate><year>2001</year></album>") == 0);
    CHECK(n.year == 1999 && n.month == 1 && n.day == 2 && !n.text);
    CHECK(parse("album", "<album><releasedate>1999-00-00</releasedate></album>") == 0);
    CHECK(n.year == 1999 && !n.month && !n.day);

    CHECK(parse("album", "<album><releasedate>1999-01-01</releasedate></album>") == 0);
    CHECK(n.year == 1999 && !n.month && !n.day);

    /* Empty elements say nothing; the outline stands in for the review. */
    CHECK(parse("album", "<album><review /><outline /><lockdata>false</lockdata></album>") != 0);
    CHECK(parse("album", "<album><outline>Short.</outline><review/></album>") == 0);
    CHECK(text_is("Short."));
    CHECK(parse("album", "<album><outline>Short.</outline><review>Long.</review></album>") == 0);
    CHECK(text_is("Long."));
}

static void test_artist(void) {
    CHECK(parse("artist", "<artist><biography><![CDATA[A <b>big</b> band<br/>& more, 3 < 4]]>"
                          "</biography></artist>") == 0);
    CHECK(text_is("A big band\n& more, 3 < 4"));
    CHECK(parse("artist", "<artist><biography>&lt;p&gt;One&lt;/p&gt;Two</biography></artist>") == 0);
    CHECK(text_is("One\nTwo"));
    CHECK(parse("artist", "<artist><biography>A & B &unknown; C</biography></artist>") == 0);
    CHECK(text_is("A & B &unknown; C"));
}

static void test_broken(void) {
    CHECK(parse("album", "") != 0);
    CHECK(parse("album", "not xml") != 0);
    CHECK(parse("album", "<artist><biography>x</biography></artist>") != 0);
    CHECK(parse("album", "https://www.themoviedb.org/movie/1") != 0);
    CHECK(parse("album", "<album><review>never closed") != 0);
    CHECK(parse("album", "<album><review") != 0);
    CHECK(parse("album", "<album></album></album></album><album>") != 0);
    CHECK(parse("album", "<album><review>a\xFF\xC3(b\x01 &#0;&#xD800;c</review></album>") == 0);
    CHECK(parse("album", "<album><review>&#;&#x;&#99999999;&</review></album>") == 0);

    /* No cut or flipped byte may run out of the buffers (sanitizers). */
    static const char xml[] = "<?xml?><album a=\"b\"><!--c--><review>&#8212;<![CDATA[x<y>]]>&amp;\xE2\x80\x94"
                              "</review><genre>g</genre><track><t/></track><year>2000-1-1</year></album>";
    for (size_t cut = 0; cut < sizeof(xml); cut++) {
        ui_nfo_free(&n);
        ui_nfo_parse(xml, cut, "album", &n);
    }
    srand(1);
    for (int i = 0; i < 40000; i++) {
        char copy[sizeof(xml)];
        memcpy(copy, xml, sizeof(xml));
        for (int k = 0; k < 3; k++)
            copy[(size_t)rand() % (sizeof(xml) - 1)] = "<>&;/!-[]#x\xE2\x00 a"[rand() % 16];
        ui_nfo_free(&n);
        ui_nfo_parse(copy, sizeof(xml) - 1, "album", &n);
    }

    /* Long texts end at a whole character. */
    char *big = malloc(200000);
    strcpy(big, "<album><review>a");
    size_t at = strlen(big);
    for (int i = 0; i < 20000; i++, at += 3) memcpy(big + at, "\xE2\x80\x94", 3);
    strcpy(big + at, "</review></album>");
    CHECK(parse("album", big) == 0);
    CHECK(n.text && strlen(n.text) <= 32768 && strlen(n.text) % 3 == 1);
    free(big);
    ui_nfo_free(&n);
    CHECK(ui_nfo_load("/nonexistent/album.nfo", "album", &n) != 0);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        ui_nfo_free(&n);
        int rc = ui_nfo_load(argv[i], strstr(argv[i], "artist.nfo") ? "artist" : "album", &n);
        printf("%d\t%zu\t%d-%d-%d\t%s\t%s\t%s\n", rc, n.text ? strlen(n.text) : 0, n.year, n.month,
               n.day, n.genre, n.label, argv[i]);
    }
    if (argc == 1) {
        test_album();
        test_artist();
        test_broken();
        printf(fails ? "nfo_test: %d FAILED\n" : "nfo_test: ok\n", fails);
    }
    ui_nfo_free(&n);
    return fails != 0;
}
