/* jack_test.c - host unit test for the headphone jack readers.
 *
 *   make jack-test
 *
 * The raw parser is only the low-level switch code: the kernel emits 0 when
 * the jack is empty and 2/3/4/5 for plug/transition codes.  The route policy
 * uses the two per-jack statuses ("jack status se"/"jack status btl") because
 * the switch value only remembers the last event; $MUSICOS_JACK_PORTS_FILE
 * feeds them on the host, $MUSICOS_JACK_FILE feeds the old single value.
 */
#include "daemon/audio/jack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(cond, ...)                                     \
    do {                                                     \
        if (!(cond)) {                                       \
            failures++;                                      \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                    \
            fputc('\n', stderr);                             \
        }                                                    \
    } while (0)

static int write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    int rc = fputs(text, f) < 0 ? -1 : 0;
    fclose(f);
    return rc;
}

int main(void) {
    CHECK(jack_state_parse(NULL) == JACK_STATE_UNKNOWN, "NULL");
    CHECK(jack_state_parse("") == JACK_STATE_UNKNOWN, "empty");
    CHECK(jack_state_parse("garbage") == JACK_STATE_UNKNOWN, "garbage");
    CHECK(jack_state_parse("9\n") == JACK_STATE_UNKNOWN, "9");
    CHECK(jack_state_parse("-1\n") == JACK_STATE_UNKNOWN, "-1");

    CHECK(jack_state_parse("0\n") == JACK_STATE_UNPLUGGED, "0");
    CHECK(jack_state_parse(" 0") == JACK_STATE_UNPLUGGED, "leading space");
    CHECK(jack_state_parse("1\n") == JACK_STATE_PLUGGED, "1 (virtual jack)");
    CHECK(jack_state_parse("2\n") == JACK_STATE_PLUGGED, "2 (headphone)");
    CHECK(jack_state_parse("3\n") == JACK_STATE_PLUGGED, "3 (raw parser)");
    CHECK(jack_state_parse("4\n") == JACK_STATE_PLUGGED, "4 (BTL)");
    CHECK(jack_state_parse("5\n") == JACK_STATE_PLUGGED, "5 (3/5 transition)");
    CHECK(jack_raw_parse("0\n") == 0, "raw 0");
    CHECK(jack_raw_parse("2\n") == 2, "raw SE");
    CHECK(jack_raw_parse("4\n") == 4, "raw BTL");
    CHECK(jack_raw_parse("3\n") == 3, "raw BTL removed");
    CHECK(jack_raw_parse("6\n") == JACK_STATE_UNKNOWN, "raw 6");

    JackPorts ports;
    CHECK(jack_ports_parse("3", "0", &ports) == 0 &&
              ports.se == JACK_SE_5PIN && ports.btl == JACK_BTL_NONE,
          "ports 5pin/none");
    CHECK(jack_ports_parse("0", "1", &ports) == 0 &&
              ports.se == JACK_SE_NONE && ports.btl == JACK_BTL,
          "ports none/btl");
    CHECK(jack_ports_parse("9", "0", &ports) != 0, "ports se range");
    CHECK(jack_ports_parse("0", "2", &ports) != 0, "ports btl range");
    CHECK(jack_ports_parse(NULL, "0", &ports) != 0, "ports null se");
    CHECK(jack_ports_parse("0", NULL, &ports) != 0, "ports null btl");

    char path[] = "/tmp/musicos-jack-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0, "mkstemp jack");
    if (fd >= 0) close(fd);
    char ports_path[] = "/tmp/musicos-ports-XXXXXX";
    int pfd = mkstemp(ports_path);
    CHECK(pfd >= 0, "mkstemp ports");
    if (pfd >= 0) close(pfd);

    /* Two-jack statuses: 4.4 mm (btl=1) wins while seated; pulling it falls
     * back to a seated 3.5 mm jack; both empty is unplugged. */
    setenv("MUSICOS_JACK_PORTS_FILE", ports_path, 1);
    CHECK(write_text(ports_path, "3 0\n") == 0, "write se");
    CHECK(jack_route_read() == JACK_ROUTE_SE, "route se");
    CHECK(jack_state_read() == JACK_STATE_PLUGGED, "state se");
    CHECK(write_text(ports_path, "0 1\n") == 0, "write btl");
    CHECK(jack_route_read() == JACK_ROUTE_BTL, "route btl");
    CHECK(jack_state_read() == JACK_STATE_PLUGGED, "state btl");
    CHECK(write_text(ports_path, "1 1\n") == 0, "write both");
    CHECK(jack_route_read() == JACK_ROUTE_BTL, "btl wins over se");
    CHECK(write_text(ports_path, "0 0\n") == 0, "write none");
    CHECK(jack_route_read() == JACK_ROUTE_NONE, "route none");
    CHECK(jack_state_read() == JACK_STATE_UNPLUGGED, "state none");
    CHECK(write_text(ports_path, "4 0\n") == 0, "write antenna");
    CHECK(jack_route_read() == JACK_ROUTE_NONE, "antenna none");
    unsetenv("MUSICOS_JACK_PORTS_FILE");

    /* Old single-value virtual jack, including the raw 3 = BTL removed case
     * that used to look "plugged" and never paused. */
    setenv("MUSICOS_JACK_FILE", path, 1);
    CHECK(write_text(path, "1\n") == 0, "write 1");
    CHECK(jack_state_read() == JACK_STATE_PLUGGED, "virtual plug");
    CHECK(jack_route_read() == JACK_ROUTE_SE, "virtual plug route");
    CHECK(write_text(path, "4\n") == 0, "write 4");
    CHECK(jack_route_read() == JACK_ROUTE_BTL, "raw 4 route");
    CHECK(write_text(path, "3\n") == 0, "write 3");
    CHECK(jack_route_read() == JACK_ROUTE_NONE, "raw 3 route none");
    CHECK(jack_state_read() == JACK_STATE_UNPLUGGED, "raw 3 unplugged");
    CHECK(write_text(path, "0\n") == 0, "write 0");
    CHECK(jack_state_read() == JACK_STATE_UNPLUGGED, "virtual unplug");

    unlink(path);
    unlink(ports_path);
    CHECK(jack_state_read() == JACK_STATE_UNKNOWN, "missing file");
    unsetenv("MUSICOS_JACK_FILE");
    CHECK(jack_state_read() == JACK_STATE_UNKNOWN, "no env");

    if (failures) {
        fprintf(stderr, "jack_test: %d FAILURE(S)\n", failures);
        return 1;
    }
    puts("jack_test: PASS");
    return 0;
}
