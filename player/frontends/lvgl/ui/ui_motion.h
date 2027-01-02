/* ui_motion.h - the only place animation times and easings are declared.
 *
 * A page picks a role, never a number.  The visualizers have their own group:
 * they follow the sound instead of running from A to B, and all of them are
 * set in time, so the picture is the same at 30 and 60 fps.
 *
 * No LVGL types here: visualizer/spectrum.c is built without LVGL by its test.
 */
#ifndef PLAYER_UI_MOTION_H
#define PLAYER_UI_MOTION_H

/* Times, ms. */
#define UI_T_FAST  120   /* press, switch, a label that fades              */
#define UI_T_BASE  200   /* fades, pages and bars that slide in            */
#define UI_T_SLOW  280   /* large parts that move, wheels that start/stop  */
#define UI_T_WIND  900   /* tape winding across a whole song               */
#define UI_T_STAY  4000  /* visualizer controls stay on screen             */

/* A line too long for its place (ui_ticker.h). */
#define UI_TICKER_IDLE   1500  /* starts this long after the last touch, ms */
#define UI_TICKER_HOLD   1000  /* stands still between two passes, ms       */
#define UI_TICKER_PX_S   40    /* as fast as a long song title              */
#define UI_TICKER_PASSES 3     /* then it rests until the next touch        */

/* Easings, for lv_anim_set_path_cb(). */
#define UI_EASE_OUT    lv_anim_path_ease_out      /* arrives or stops      */
#define UI_EASE_IN_OUT lv_anim_path_ease_in_out   /* winding               */
#define UI_EASE_NONE   lv_anim_path_linear        /* wheels while playing  */

/* How the visualizers follow the sound.  Times are time constants. */
#define UI_M_RISE_S   0.030  /* a bar follows a louder sound, s            */
#define UI_M_FALL_S   0.260  /* a bar or wave sinks when it gets quiet, s  */
#define UI_M_LEVEL_S  0.125  /* level meters, up and down, s               */
#define UI_M_HOLD_S   0.600  /* a peak mark waits before it drops, s       */
#define UI_M_DROP_DB  24.0   /* then it drops, dB per second               */
#define UI_M_TAPE_MM  47.6   /* tape speed of a real cassette, mm/s        */
#define UI_M_SPIN     12.0   /* fastest wheel while winding, rad/s         */

#endif /* PLAYER_UI_MOTION_H */
