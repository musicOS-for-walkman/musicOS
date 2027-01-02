/* home_tiles_test.c - main-menu tile order, visibility and stored form. */
#include "frontends/lvgl/page/home_tiles.h"

#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(x) do { if (!(x)) { g_fail++; \
    printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

static int is_full(const HomeTiles *t) {
    int seen[HOME_TILE_COUNT] = {0};
    for (int i = 0; i < HOME_TILE_COUNT; i++) {
        if (t->order[i] >= HOME_TILE_COUNT || seen[t->order[i]]++) return 0;
    }
    return 1;
}

int main(void) {
    HomeTiles t, u;
    unsigned char g[QUICK_TILE_SLOTS];
    char buf[HOME_TILES_TEXT];

    /* Default: every tile, Back first, nothing extra. */
    home_tiles_default(&t);
    CHECK(is_full(&t));
    CHECK(home_tiles_main(&t, g) == 14 && g[0] == QUICK_TILE_BACK && g[1] == 0 && g[12] == 11 && g[13] == QUICK_TILE_UMS);
    CHECK(home_tiles_more(&t, g) == 0);

    /* One hidden: it takes the last place itself. */
    t.hidden[5] = 1;
    CHECK(home_tiles_main(&t, g) == 14 && g[13] == 5 && g[11] == 11);
    CHECK(home_tiles_more(&t, g) == 0);

    /* Two hidden: More is last and holds both, in the user's order. */
    t.hidden[2] = 1;
    CHECK(home_tiles_main(&t, g) == 13 && g[12] == QUICK_TILE_MORE);
    CHECK(home_tiles_more(&t, g) == 3 && g[0] == QUICK_TILE_MAIN && g[1] == 2 && g[2] == 5);

    /* Moving shifts the ones between, both ways and to the same place. */
    home_tiles_default(&t);
    home_tiles_move(&t, 0, 3);
    CHECK(is_full(&t) && t.order[0] == 0 && t.order[2] == 2 && t.order[3] == QUICK_TILE_BACK);
    home_tiles_move(&t, 3, 0);
    home_tiles_default(&u);
    CHECK(home_tiles_equal(&t, &u));
    home_tiles_move(&t, 4, 4);
    home_tiles_move(&t, -1, 4);
    home_tiles_move(&t, 4, HOME_TILE_COUNT);
    CHECK(home_tiles_equal(&t, &u));

    /* Everything hidden is the longest text; it must survive a round trip. */
    memset(t.hidden, 1, sizeof(t.hidden));
    home_tiles_move(&t, 11, 1);
    CHECK(home_tiles_main(&t, g) == 1 && g[0] == QUICK_TILE_MORE);
    CHECK(home_tiles_more(&t, g) == 15);
    home_tiles_format(&t, buf, sizeof(buf));
    CHECK(strlen(buf) < sizeof(buf) - 1);
    home_tiles_parse(&u, buf);
    CHECK(home_tiles_equal(&t, &u));

    /* Damaged, partial or missing text still gives a full menu. */
    home_tiles_default(&t);
    home_tiles_parse(&u, "");
    CHECK(home_tiles_equal(&t, &u));
    home_tiles_parse(&u, NULL);
    CHECK(home_tiles_equal(&t, &u));
    home_tiles_parse(&u, ",,-,nope,eq,-files,eq,-eq,");
    CHECK(is_full(&u) && u.order[0] == 9 && u.order[1] == 2);
    CHECK(u.hidden[2] && home_tiles_hidden_count(&u) == 1);

    /* A menu saved before a tile existed keeps its order; the new one is last. */
    home_tiles_parse(&u, "back,library,playlists,-files,bluetooth,visualizer,"
                         "settings,usbdac,btsink,power,eq,airplay,sync");
    CHECK(is_full(&u) && u.order[1] == 1 && u.hidden[2]);
    CHECK(u.order[12] == 11 && !u.hidden[11]);
    CHECK(u.order[13] == QUICK_TILE_UMS && !u.hidden[QUICK_TILE_UMS]);
    home_tiles_format(&u, buf, sizeof(buf));
    CHECK(strstr(buf, "apimcp") != NULL && strstr(buf, ",sync") == NULL);

    printf("home_tiles_test: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
