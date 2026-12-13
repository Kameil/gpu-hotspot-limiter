#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "gpu.h"
#include "od.h"

#define TARGET_TEMP_C 105
#define HYSTERESIS_C 7.0
#define STEP_DOWN_MHZ 100
#define STEP_UP_MHZ 25
#define POLL_INTERVAL_MS 500L

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static void install_signal_handlers(void) {
    struct sigaction sa;
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int compute_next_cap(double hotspot_c, int current_cap,
                            const GpuOdLimits *limits, double target_c,
                            double hysteresis_c, int step_down_mhz,
                            int step_up_mhz) {
    int next_cap = current_cap;

    if (hotspot_c >= target_c) {
        next_cap -= step_down_mhz;
    } else if (hotspot_c <= (target_c - hysteresis_c) &&
               current_cap < limits->default_max_mhz) {
        next_cap += step_up_mhz;
    }

    if (next_cap < limits->range_min_mhz) {
        next_cap = limits->range_min_mhz;
    }
    if (next_cap > limits->default_max_mhz) {
        next_cap = limits->default_max_mhz;
    }

    return next_cap;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);

    GpuPaths paths;
    if (!gpu_detect(&paths)) {
        fprintf(stderr, "Failed to detect AMD GPU sysfs paths.\n");
        return EXIT_FAILURE;
    }

    if (!paths.has_od) {
        fprintf(stderr, "OverDrive interface not available.\n");
        return EXIT_FAILURE;
    }

    GpuOdLimits limits;
    if (!od_read_limits(&paths, &limits)) {
        fprintf(stderr, "Failed to read OverDrive SCLK limits.\n");
        return EXIT_FAILURE;
    }

    install_signal_handlers();

    const double target_c = TARGET_TEMP_C;
    const double hysteresis_c = HYSTERESIS_C;
    const int step_down_mhz = STEP_DOWN_MHZ;
    const int step_up_mhz = STEP_UP_MHZ;
    const long poll_ms = POLL_INTERVAL_MS;

    int current_cap = limits.default_max_mhz;
    bool throttling = false;

    printf("Started: target=%.1fC, default_max=%dMHz, min=%dMHz\n", target_c,
           limits.default_max_mhz, limits.range_min_mhz);

    while (g_running) {
        double edge_c = 0.0;
        double hotspot_c = 0.0;
        int cur_sclk = 0;

        if (!gpu_read_sensors(&paths, &edge_c, &hotspot_c, &cur_sclk)) {
            fprintf(stderr, "Failed to read GPU sensors.\n");
            od_reset_clock(&paths);
            return EXIT_FAILURE;
        }

        int next_cap =
            compute_next_cap(hotspot_c, current_cap, &limits, target_c,
                             hysteresis_c, step_down_mhz, step_up_mhz);

        if (next_cap != current_cap) {
            if (!od_set_max_clock(&paths, &limits, next_cap)) {
                fprintf(stderr, "Failed to set SCLK cap to %d MHz.\n",
                        next_cap);
                od_reset_clock(&paths);
                return EXIT_FAILURE;
            }

            current_cap = next_cap;

            if (current_cap < limits.default_max_mhz) {
                throttling = true;
                printf("Hotspot %.1fC -> capping SCLK to %d MHz\n", hotspot_c,
                       current_cap);
            } else if (throttling) {
                throttling = false;
                printf("Hotspot %.1fC -> restored default SCLK (%d MHz)\n",
                       hotspot_c, current_cap);
            }
        }

        sleep_ms(poll_ms);
    }

    printf("Stopping: restoring default OverDrive clocks...\n");
    if (!od_reset_clock(&paths)) {
        fprintf(stderr, "Failed to reset OverDrive clocks on exit.\n");
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
