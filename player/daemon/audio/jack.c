/* jack.c - see jack.h. */
#include "daemon/audio/jack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
#define JACK_DEFAULT_PATH ""
#else
/* drivers/switch/switch_class.c exposes "state" (0444) under the device name
 * registered by sound/soc/codecs/cxd3778gf/cxd3778gf_switch.c. */
#define JACK_DEFAULT_PATH "/sys/class/switch/cxd3778gf_h2w/state"
#endif

int jack_raw_parse(const char *text) {
    if (!text) return JACK_STATE_UNKNOWN;
    while (*text == ' ' || *text == '\t') text++;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (end == text || value < 0 || value > 5) return JACK_STATE_UNKNOWN;
    return (int)value;
}

int jack_state_parse(const char *text) {
    int raw = jack_raw_parse(text);
    if (raw < 0) return JACK_STATE_UNKNOWN;
    if (raw == 0) return JACK_STATE_UNPLUGGED;
    /* 2 = headphone, 3/4 = BTL/balanced, 5 = 3-pin <-> 5-pin transition.
     * 1 is accepted as a convenience for the host's virtual jack file.
     * This is only the raw-code parser; jack_state_read() resolves the
     * two-jack truth through jack_route_read(). */
    return JACK_STATE_PLUGGED;
}

int jack_raw_read(void) {
#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
    const char *path = getenv("MUSICOS_JACK_FILE");
#else
    const char *path = JACK_DEFAULT_PATH;
#endif
    if (!path || !*path) return JACK_STATE_UNKNOWN;
    FILE *f = fopen(path, "re");
    if (!f) return JACK_STATE_UNKNOWN;
    char buf[32];
    char *line = fgets(buf, sizeof(buf), f);
    fclose(f);
    return line ? jack_raw_parse(line) : JACK_STATE_UNKNOWN;
}

int jack_ports_parse(const char *se_text, const char *btl_text, JackPorts *out) {
    if (!se_text || !btl_text || !out) return -1;
    char *se_end = NULL;
    char *btl_end = NULL;
    long se = strtol(se_text, &se_end, 10);
    long btl = strtol(btl_text, &btl_end, 10);
    if (se_end == se_text || btl_end == btl_text) return -1;
    if (se < JACK_SE_NONE || se > JACK_SE_ANTENNA) return -1;
    if (btl < JACK_BTL_NONE || btl > JACK_BTL) return -1;
    out->se = (int)se;
    out->btl = (int)btl;
    return 0;
}

#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
/* Host/wasm: the debug harness writes "<se> <btl>" to $MUSICOS_JACK_PORTS_FILE.
 * Without it, derive the two statuses from the old single-value virtual jack so
 * the existing host workflow keeps working. */
static int host_ports_read(JackPorts *out) {
    const char *path = getenv("MUSICOS_JACK_PORTS_FILE");
    if (path && *path) {
        FILE *f = fopen(path, "re");
        if (!f) return -1;
        char buf[64];
        char *line = fgets(buf, sizeof(buf), f);
        fclose(f);
        if (!line) return -1;
        char *btl_text = NULL;
        char *se_text = line;
        while (*line) {
            if (*line == ' ' || *line == '\t') {
                *line = 0;
                btl_text = line + 1;
                while (*btl_text == ' ' || *btl_text == '\t') btl_text++;
                break;
            }
            line++;
        }
        return jack_ports_parse(se_text, btl_text, out);
    }

    int raw = jack_raw_read();
    if (raw < 0) return -1;
    out->se = JACK_SE_NONE;
    out->btl = JACK_BTL_NONE;
    if (raw == 1 || raw == 2 || raw == 5) out->se = JACK_SE_3PIN;
    if (raw == 4) out->btl = JACK_BTL;
    return 0;
}
#else
/* Device: read the codec's per-jack enum controls directly through the ALSA
 * control API.  The combined switch value only carries the last event, so both
 * jacks are queried separately.  The control device is independent of the PCM
 * and the read is a cheap ioctl; amixer would fork twice per poll. */
#include <alsa/asoundlib.h>
#include <pthread.h>

static snd_ctl_t *g_ctl;
static pthread_mutex_t g_ctl_mu = PTHREAD_MUTEX_INITIALIZER;

static int ctl_read_enum(const char *name, int *out) {
    pthread_mutex_lock(&g_ctl_mu);
    if (!g_ctl && snd_ctl_open(&g_ctl, "hw:0", 0) < 0) {
        g_ctl = NULL;
        pthread_mutex_unlock(&g_ctl_mu);
        return -1;
    }
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_value_t *value;
    snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_value_set_id(value, id);
    int err = snd_ctl_elem_read(g_ctl, value);
    if (err < 0) {
        /* The control device can disappear across suspend or a codec rebind;
         * drop the handle so the next poll reopens it. */
        snd_ctl_close(g_ctl);
        g_ctl = NULL;
        pthread_mutex_unlock(&g_ctl_mu);
        return -1;
    }
    *out = (int)snd_ctl_elem_value_get_enumerated(value, 0);
    pthread_mutex_unlock(&g_ctl_mu);
    return 0;
}

static int device_ports_read(JackPorts *out) {
    int se = -1;
    int btl = -1;
    if (ctl_read_enum("jack status se", &se) != 0) return -1;
    if (ctl_read_enum("jack status btl", &btl) != 0) return -1;
    if (se < JACK_SE_NONE || se > JACK_SE_ANTENNA) return -1;
    if (btl < JACK_BTL_NONE || btl > JACK_BTL) return -1;
    out->se = se;
    out->btl = btl;
    return 0;
}
#endif

int jack_ports_read(JackPorts *out) {
    if (!out) return -1;
#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
    return host_ports_read(out);
#else
    return device_ports_read(out);
#endif
}

int jack_route_read(void) {
    JackPorts ports;
    if (jack_ports_read(&ports) == 0) {
        /* 4.4 mm wins while it is seated: a 3.5 mm insert/remove event must
         * not move the amplifier or pause playback. */
        if (ports.btl == JACK_BTL) return JACK_ROUTE_BTL;
        if (ports.se == JACK_SE_3PIN || ports.se == JACK_SE_4PIN ||
            ports.se == JACK_SE_5PIN)
            return JACK_ROUTE_SE;
        return JACK_ROUTE_NONE;
    }

    /* Fallback when the per-jack controls cannot be read (host without a
     * virtual file, codec not loaded).  Raw 3 means "BTL removed"; without the
     * per-jack statuses nothing else is known, so treat it as unplugged. */
    int raw = jack_raw_read();
    if (raw < 0) return JACK_ROUTE_UNKNOWN;
    if (raw == 4) return JACK_ROUTE_BTL;
    if (raw == 2 || raw == 5) return JACK_ROUTE_SE;
    if (raw == 0 || raw == 3) return JACK_ROUTE_NONE;
    if (raw == 1) return JACK_ROUTE_SE;
    return JACK_ROUTE_UNKNOWN;
}

int jack_state_read(void) {
    int route = jack_route_read();
    if (route < 0) return JACK_STATE_UNKNOWN;
    return route == JACK_ROUTE_NONE ? JACK_STATE_UNPLUGGED : JACK_STATE_PLUGGED;
}
