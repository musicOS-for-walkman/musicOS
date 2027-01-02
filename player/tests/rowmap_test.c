/* rowmap_test.c - ui_rowmap.c against a plain search, on uneven rows. */
#include "frontends/lvgl/ui/ui_rowmap.h"

#include <stdio.h>
#include <stdlib.h>

#define ROWS 3000
#define HEAD_H 44

static int g_failed;

static void same(const char *what, int at, int got, int want) {
    if (got == want || g_failed > 5) return;
    printf("FAIL %s at %d: got %d, want %d\n", what, at, got, want);
    g_failed++;
}

int main(void) {
    static int y[ROWS + 1], heads[ROWS];
    int head_count = 0;
    srand(1);
    for (int i = 0; i < ROWS; i++) {
        int head = i == 3 || (i > 3 && rand() % 9 == 0);
        if (head) heads[head_count++] = i;
        /* Headings are shorter and have space above them. */
        if (head && i) y[i] += 12;
        y[i + 1] = y[i] + (head ? HEAD_H : 76 + rand() % 2 * 16);
    }
    UiRowMap m = { .count = ROWS, .y = y, .heads = heads,
                   .head_count = head_count };

    int row = 0, h = -1;
    for (int p = 0; p < y[ROWS] + 500; p++) {
        while (row + 1 < ROWS && y[row + 1] <= p) row++;
        while (h + 1 < head_count && y[heads[h + 1]] <= p) h++;
        same("row", p, ui_rowmap_at(&m, p), row);
        same("heading", p, ui_rowmap_head(&m, p), h < 0 ? -1 : heads[h]);
        int room = h >= 0 && h + 1 < head_count ? y[heads[h + 1]] - p : HEAD_H;
        same("heading position", p, ui_rowmap_head_y(&m, p, HEAD_H),
             room < HEAD_H ? room - HEAD_H : 0);
    }
    same("above the list", -50, ui_rowmap_at(&m, -50), 0);
    same("heading above the list", -50, ui_rowmap_head(&m, -50), -1);
    same("end", ROWS, ui_rowmap_y(&m, ROWS), y[ROWS]);

    UiRowMap even = { .count = 10, .row_h = 76 };
    same("even row", 75, ui_rowmap_at(&even, 75), 0);
    same("even row", 76, ui_rowmap_at(&even, 76), 1);
    same("even row past the end", 9999, ui_rowmap_at(&even, 9999), 9);
    same("even end", 10, ui_rowmap_y(&even, 10), 760);
    same("even heading", 100, ui_rowmap_head(&even, 100), -1);
    UiRowMap none = { .row_h = 76 };
    same("empty", 0, ui_rowmap_at(&none, 0), -1);

    puts(g_failed ? "rowmap-test: FAILED" : "rowmap-test: OK");
    return g_failed != 0;
}
