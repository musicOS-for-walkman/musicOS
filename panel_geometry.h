// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: player/LICENSE-EXCEPTION.md. */
/* panel_geometry.h - the one place the panel size and the 48/84 px chrome
 * are declared for every musicOS userspace binary.
 *
 * The two targets share a 480 px wide portrait panel and differ only in
 * height:
 *
 *   NW-ZX300A  480x800
 *   NW-WM1A    480x854  (+54 px)
 *
 * There is no width reflow and no user resizing, so this is a build-time
 * device profile, not a runtime layout engine.  `make DEVICE=wm1a` (player)
 * and `PANEL_H=854` (bootui/initramfs) set MUSICOS_PANEL_H; everything else
 * is derived here.
 *
 * Keep this header free of LVGL and of page-specific constants: bootui and
 * bootshow include it too.
 */
#ifndef MUSICOS_PANEL_GEOMETRY_H
#define MUSICOS_PANEL_GEOMETRY_H

#ifndef MUSICOS_PANEL_H
#define MUSICOS_PANEL_H 800
#endif

#if MUSICOS_PANEL_H != 800 && MUSICOS_PANEL_H != 854
#error "MUSICOS_PANEL_H must be 800 (ZX300A) or 854 (WM1A)"
#endif

#define PANEL_W 480
#define PANEL_H MUSICOS_PANEL_H

/* Global status bar: always on screen; every page is a child of its
 * remaining content area. */
#define PANEL_STATUS_H  48
#define PANEL_CONTENT_H (PANEL_H - PANEL_STATUS_H)   /* 752 / 806 */

/* Full-content page shell: back button at y=18, title baseline, divider,
 * then a scrollable host. */
#define PANEL_HEADER_H 84
#define PANEL_BODY_H   (PANEL_CONTENT_H - PANEL_HEADER_H)   /* 668 / 722 */

/* Bottom/centre anchoring for the layouts that cannot flow.  Both are in
 * content-area coordinates (the layer starts under the status bar). */
#define PANEL_FROM_BOTTOM(n)  (PANEL_CONTENT_H - (n))
#define PANEL_CENTER_Y(h)     ((PANEL_CONTENT_H - (h)) / 2)
#define PANEL_EXTRA_H         (PANEL_H - 800)   /* 0 for ZX300A, 54 for WM1A */

#endif /* MUSICOS_PANEL_GEOMETRY_H */
