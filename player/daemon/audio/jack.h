/* jack.h - headphone jack presence from the CXD3778GF switch class.
 *
 * The stock codec driver registers an Android-style switch device
 * ("cxd3778gf_h2w") and updates it from the jack EINT (TYPE_A/interrupt) or
 * its 2 s polling thread (TYPE_Z).  Reading one small sysfs file is much
 * cheaper than opening the ALSA control interface, and it is the same state
 * Sony's SoundServiceFw consumes.
 *
 * The switch class only remembers the *last* event: plugging the 3.5 mm jack
 * while the 4.4 mm Pentaconn is in use writes 2, and pulling the 4.4 mm jack
 * writes 3 even when the 3.5 mm plug is still seated.  Presence and amplifier
 * selection therefore cannot be derived from that value alone.  The codec
 * exposes both jacks separately as ALSA enum controls ("jack status se" and
 * "jack status btl"); jack_ports_read() reads them and jack_route_read()
 * resolves the output priority (BTL wins while plugged).
 *
 * The desktop/wasm build has no codec.  $MUSICOS_JACK_FILE points at a plain
 * text file containing 0 (unplugged) or 1/2 (plugged); $MUSICOS_JACK_PORTS_FILE
 * points at a file with "<se> <btl>" for the two-jack tests.  The debug harness
 * can rewrite them while the player runs.  Without either variable the state is
 * unknown and the player never auto-pauses.
 */
#ifndef PLAYER_AUDIO_JACK_H
#define PLAYER_AUDIO_JACK_H

#define JACK_STATE_UNKNOWN   (-1)
#define JACK_STATE_UNPLUGGED 0
#define JACK_STATE_PLUGGED   1

/* Per-jack status values, matching the codec's "jack status se" /
 * "jack status btl" enum controls. */
#define JACK_SE_NONE     0
#define JACK_SE_3PIN     1
#define JACK_SE_4PIN     2
#define JACK_SE_5PIN     3
#define JACK_SE_ANTENNA  4

#define JACK_BTL_NONE    0
#define JACK_BTL         1

/* Resolved output route.  4.4 mm (BTL) has priority over 3.5 mm (SE) while
 * both are plugged, so SE insert/remove events are ignored in that state. */
#define JACK_ROUTE_UNKNOWN (-1)
#define JACK_ROUTE_NONE    0
#define JACK_ROUTE_SE      1
#define JACK_ROUTE_BTL     2

typedef struct {
    int se;   /* JACK_SE_* */
    int btl;  /* JACK_BTL_* */
} JackPorts;

/* Raw switch-class value 0..5, or -1 when unavailable.  The driver distinguishes
 * 2 = single-ended, 4 = balanced/BTL, 3 = BTL removed, 0 = none; the player needs
 * the raw value to notice a change and to fall back when the per-jack controls
 * are unavailable. */
int jack_raw_read(void);
int jack_raw_parse(const char *text);

/* Read both per-jack statuses ("jack status se"/"jack status btl" ALSA enum
 * controls on the device; $MUSICOS_JACK_PORTS_FILE on host/wasm).  Returns 0 on
 * success, -1 when the status is unavailable. */
int jack_ports_read(JackPorts *out);

/* Parse "<se> <btl>" (e.g. "3 0").  Exposed for the host unit test. */
int jack_ports_parse(const char *se_text, const char *btl_text, JackPorts *out);

/* Resolve the current output route from the per-jack statuses, falling back to
 * the combined switch value when they are unavailable.  JACK_ROUTE_UNKNOWN
 * means "cannot tell", which never pauses or changes the amplifier. */
int jack_route_read(void);

/* Current headphone presence, JACK_STATE_*; -1 when unavailable.  Derived from
 * jack_route_read(): a removed BTL plug with nothing else seated is unplugged. */
int jack_state_read(void);

/* Parse a switch-class value: 0 = unplugged, 1/2/3/4/5 = a plug event
 * (2/3/4/5 are the driver's headphone / 3-pin <-> 5-pin / BTL values; 1 is the
 * host's virtual-jack convenience).  This only parses the raw code; use
 * jack_route_read()/jack_state_read() for the two-jack truth.  Exposed for the
 * host unit test; returns JACK_STATE_UNKNOWN for anything else. */
int jack_state_parse(const char *text);

#endif /* PLAYER_AUDIO_JACK_H */
