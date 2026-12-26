/* platform.h - per-target capability switches.
 *
 * The player has three targets:
 *   - device: the NW-ZX300A build (player/Makefile default)
 *   - host:   a plain single-window desktop App (player/Makefile `host`,
 *             compiled with -DMUSICOS_HOST)
 *   - wasm:   the browser experience build (player/Makefile `wasm`), which is
 *             a host-like port with the device storage layout.  ADR-0059.
 *
 * Everything that needs a kernel driver or a device-only helper is listed
 * here so the UI can degrade honestly instead of pretending it worked.  The
 * host build keeps the media library, playback and UI; features that need
 * the Sony kernel (hardware volume, USB DAC gadget, Bluetooth transport,
 * SD-card mount helpers, adb, WDT) are unavailable or emulated in software.
 */
#ifndef PLAYER_PLATFORM_H
#define PLAYER_PLATFORM_H

#if defined(MUSICOS_SIM)
/* Virtual device (ADR-0059): the capability exists, the backend is a state
 * machine in sim/ instead of a kernel interface.  Host and wasm both use this
 * profile so the two demo entries behave the same. */
#define MUSICOS_FEATURE_HW_VOLUME   0  /* software volume in audio.c */
#define MUSICOS_FEATURE_USBDAC      1  /* sim state machine in usbdac/sim.c */
#define MUSICOS_FEATURE_BLUETOOTH   1  /* sim state machine in bt/sim.c */
#define MUSICOS_FEATURE_BTSINK      1  /* sim state machine in btsink/sim.c */
#define MUSICOS_FEATURE_SDCARD      0  /* no mount, the demo has one root */
#define MUSICOS_FEATURE_ADB         0
#define MUSICOS_FEATURE_WDT         0
#define MUSICOS_FEATURE_BATTERY     1  /* sim battery: drains and charges */

#elif defined(MUSICOS_HOST)

#define MUSICOS_FEATURE_HW_VOLUME   0  /* software volume in audio.c */
#define MUSICOS_FEATURE_USBDAC      0  /* no UAC gadget / audio bridge */
#define MUSICOS_FEATURE_BLUETOOTH   0  /* no MTK Blueangel/STP stack */
#define MUSICOS_FEATURE_SDCARD      0  /* no exfat mount / mmc hotplug */
#define MUSICOS_FEATURE_ADB         0
#define MUSICOS_FEATURE_WDT         0
#define MUSICOS_FEATURE_BATTERY     0  /* /sys/class/power_supply absent */

#else

#define MUSICOS_FEATURE_HW_VOLUME   1
#define MUSICOS_FEATURE_USBDAC      1
#define MUSICOS_FEATURE_BLUETOOTH   1
#define MUSICOS_FEATURE_SDCARD      1
#define MUSICOS_FEATURE_ADB         1
#define MUSICOS_FEATURE_WDT         1
#define MUSICOS_FEATURE_BATTERY     1

#endif

#endif /* PLAYER_PLATFORM_H */
