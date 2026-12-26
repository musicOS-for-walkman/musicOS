/* display_config_test.c - host unit test for display.conf.
 *
 *   make display-config-test && ./display_config_test
 */
#include "shared/display_config.h"

#include <stdio.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            failures++;                                                      \
        }                                                                    \
    } while (0)

int main(void) {
    DisplayConfig d;
    display_config_defaults(&d);
    CHECK(d.hw_accel == 1);
    CHECK(d.home == 1);
    CHECK(d.browser == 1);
    CHECK(d.playlist == 1);
    CHECK(d.settings == 1);
    CHECK(d.visualizer == 1);

    CHECK(display_config_parse(&d, "hw_accel", 0) == 0);
    CHECK(display_config_parse(&d, "gpu_browser", 0) == 0);
    CHECK(display_config_parse(&d, "gpu_queue", 0) == 0);
    CHECK(display_config_parse(&d, "gpu_fft", 0) == 0);
    CHECK(display_config_parse(&d, "nonsense", 1) == -1);
    CHECK(d.hw_accel == 0);
    CHECK(d.browser == 0);
    CHECK(d.playlist == 0);
    CHECK(d.visualizer == 0);

    display_config_set_field(&d, DISPLAY_GPU_HOME, 0);
    CHECK(display_config_get_field(&d, DISPLAY_GPU_HOME) == 0);
    display_config_set_field(&d, DISPLAY_GPU_SETTINGS, 0);
    CHECK(display_config_get_field(&d, DISPLAY_GPU_SETTINGS) == 0);

    d.hw_accel = 7;
    display_config_clamp(&d);
    CHECK(d.hw_accel == 1);

    char path[128];
    snprintf(path, sizeof(path), "/tmp/musicos-display-test-%ld.conf",
             (long)getpid());
    DisplayConfig saved;
    display_config_defaults(&saved);
    saved.hw_accel = 0;
    saved.home = 0;
    saved.visualizer = 0;
    CHECK(display_config_save(path, &saved) == 0);

    DisplayConfig loaded;
    display_config_defaults(&loaded);
    CHECK(display_config_load(path, &loaded) == 0);
    CHECK(loaded.hw_accel == 0);
    CHECK(loaded.home == 0);
    CHECK(loaded.visualizer == 0);
    CHECK(loaded.browser == 1);
    unlink(path);

    if (failures) {
        printf("RESULT=FAIL failures=%d\n", failures);
        return 1;
    }
    printf("RESULT=PASS\n");
    return 0;
}
