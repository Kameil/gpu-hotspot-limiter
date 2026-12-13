#include "od.h"
#include "gpu.h"
#include <fcntl.h>
#include <linux/limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define OD_LINE 128

static bool od_write_cmd(int fd, const char *cmd, size_t len) {
    ssize_t n = write(fd, cmd, len);
    return n == (ssize_t)len;
}

static bool read_od_line(FILE *f, char *buf, size_t size) {
    if (size == 0) {
        return false;
    }

    size_t len = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (c == '\0' || c == '\r') {
            continue;
        }
        if (c == '\n') {
            buf[len] = '\0';
            return true;
        }
        if (len + 1 < size) {
            buf[len++] = (char)c;
        }
    }

    if (len > 0) {
        buf[len] = '\0';
        return true;
    }
    return false;
}

// example of an od file
// cat /sys/class/drm/card1/device/pp_od_clk_voltage
// OD_SCLK:
// 0: 700Mhz
// 1: 2699Mhz
// OD_MCLK:
// 0: 97Mhz
// 1: 875MHz
// OD_VDDGFX_OFFSET:
// 0mV
// OD_RANGE:
// SCLK:     500Mhz       2900Mhz
// MCLK:     674Mhz        950Mhz

bool od_read_limits(const GpuPaths *paths, GpuOdLimits *out) {
    if (!paths || !out || !paths->has_od || paths->od_path[0] == '\0') {
        return false;
    }
    // abrir o od
    FILE *f = fopen(paths->od_path, "r");
    if (!f) {
        return false;
    }

    enum { SEC_NONE, SEC_SCLK, SEC_RANGE } sec = SEC_NONE;
    char line[OD_LINE];
    unsigned int found = 0;
    while (read_od_line(f, line, sizeof(line))) {
        if (strncmp(line, "OD_SCLK:", 8) == 0) {
            sec = SEC_SCLK;
            continue;
        }
        if (strncmp(line, "OD_RANGE:", 9) == 0) {
            sec = SEC_RANGE;
            continue;
        }
        if (strncmp(line, "OD_", 3) == 0) {
            sec = SEC_NONE;
            continue;
        }

        int idx = 0, val = 0, rmin = 0, rmax = 0;
        if (sec == SEC_SCLK && sscanf(line, "%d: %d", &idx, &val) == 2) {
            if (idx == 0) {
                out->default_min_mhz = val;
                found |= 1u;
            } else if (idx == 1) {
                out->default_max_mhz = val;
                found |= 2u;
            }
        } else if (sec == SEC_RANGE &&
                   sscanf(line, "SCLK: %d%*[^0-9]%d", &rmin, &rmax) == 2) {
            out->range_min_mhz = rmin;
            out->range_max_mhz = rmax;
            found |= 4u;
        }
    }
    fclose(f);
    return found == 7u;
}

/**
 * @brief Sets a new maximum graphics clock (SCLK) limit via OverDrive.
 *
 * @note https://docs.kernel.org/gpu/amdgpu/thermal.html kernel docs
 * Automatically clamps @p target_mhz between the hardware's safe lower bound
 * (`limits->range_min_mhz`) and the original factory ceiling
 * (`limits->default_max_mhz`). Sends `"s 1 <MHz>\n"` followed by `"c\n"` in
 * separate `write()` calls to `pp_od_clk_voltage` to commit the change to the
 * GPU's SMU.
 *
 * @note Requires write permissions on the `sysfs` file (e.g., `sudo` or a
 *       `udev` rule) and a prior call to `od_read_limits()`.
 *
 * @param paths      Struct containing the detected GPU's `sysfs` paths.
 * @param limits     Original OverDrive limits read during initialization.
 * @param target_mhz Desired maximum frequency in MHz (clamped to valid bounds).
 * @return `true` if both the command and commit were written successfully;
 *         `false` otherwise (invalid pointers, OD unavailable, or I/O error).
 */

bool od_set_max_clock(const GpuPaths *paths, const GpuOdLimits *limits,
                      int target_mhz) {
    if (!paths || !limits || !paths->has_od || paths->od_path[0] == '\0') {
        return false;
    };
    if (target_mhz < limits->range_min_mhz) {
        target_mhz = limits->range_min_mhz;
    }
    if (target_mhz > limits->default_max_mhz) {
        target_mhz = limits->default_max_mhz;
    }
    char cmd[32];
    int len = snprintf(cmd, sizeof(cmd), "s 1 %d\n", target_mhz);
    if (len <= 0 || (size_t)len >= sizeof(cmd)) {
        return false;
    }
    int fd = open(paths->od_path, O_WRONLY);
    if (fd < 0) {
        return false;
    }
    bool ok = od_write_cmd(fd, cmd, (size_t)len) && od_write_cmd(fd, "c\n", 2);
    close(fd);

    return ok;
}

// docs
// https://docs.kernel.org/gpu/amdgpu/thermal.html
// https://docs.kernel.org/gpu/amdgpu/thermal.html#:~:text=If%20you%20want%20to%20reset%20to%20the%20default%20power%20levels%2C%20write%20%E2%80%9Cr%E2%80%9D%20%28reset%29%20to%20the%20file%20to%20reset%20them,-pp%5Fdpm%5F
bool od_reset_clock(const GpuPaths *paths) {
    if (!paths || !paths->has_od || paths->od_path[0] == '\0') {
        return false;
    }

    int fd = open(paths->od_path, O_WRONLY);
    if (fd < 0) {
        return false;
    }

    bool ok = od_write_cmd(fd, "r\n", 2) && od_write_cmd(fd, "c\n", 2);

    close(fd);
    return ok;
}
