/* visualizer/cassette.h - the cassette as pictures: what never changes, the
 * window with the two reels of tape, and one wheel.
 *
 * Everything is in the cassette's own units, CASSETTE_W x CASSETTE_H.
 */
#ifndef PLAYER_VISUALIZER_CASSETTE_H
#define PLAYER_VISUALIZER_CASSETTE_H

#include "frontends/lvgl/visualizer/scene.h"

#define CASSETTE_W 752
#define CASSETTE_H 476
#define CASSETTE_LX 217     /* centre of the left and right wheel */
#define CASSETTE_RX 535
#define CASSETTE_CY 215
#define CASSETTE_MM 7.48f   /* units in a millimetre: wheels are 42.5 mm apart */

/* Inside the label: title lines above the band, format and times below it. */
#define CASSETTE_LABEL_X 43
#define CASSETTE_LABEL_W 666

/* The smoked glass over both wheels; its upper half catches the light. */
#define CASSETTE_GLASS_X 115
#define CASSETTE_GLASS_Y 160
#define CASSETTE_GLASS_W 524
#define CASSETTE_GLASS_H 56

typedef struct {
    float scale;            /* picture pixels in one unit */
    float top;              /* first unit row in `shell` */
    VisImage shell, window, wheel;
    float packs[2];         /* radii drawn in `window` */
} Cassette;

/* Rows `top`..`bottom` only; 0, CASSETTE_H for all of it.  0 when ready. */
int   cassette_open(Cassette *c, float scale, float top, float bottom);
void  cassette_close(Cassette *c);
/* Radius of a reel that holds `share` (0..1) of the tape. */
float cassette_pack(float share);
/* Draws the window again when a radius changed enough to see. */
void  cassette_set_tape(Cassette *c, float progress);

/* `to_panel` maps cassette units to the panel: (x, y) lands on
 * (a*x + c*y + e, b*x + d*y + f). */
void  cassette_draw(Cassette *c, VisScene *s, const VisPlace *to_panel,
                    const float turn[2]);
/* A picture over the unit box (x, y, w, h), for the label texts. */
VisPlace cassette_place(const VisPlace *to_panel, float x, float y, float w,
                        float h);

#endif /* PLAYER_VISUALIZER_CASSETTE_H */
