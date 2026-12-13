#include "gpu.h"
#include <ctype.h>
#include <dirent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DRM_PATH "/sys/class/drm"
#define MAX_PATH 4096
#define VENDOR_SIZE 32

static bool read_first_line(const char *path, char *buf, size_t size) {
    if (!path || !buf || size == 0) {
        return false;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }

    bool ok = (fgets(buf, (int)size, f) != NULL);
    fclose(f);

    if (!ok) {
        buf[0] = '\0';
        return false;
    }

    buf[strcspn(buf, "\r\n")] = '\0';
    return true;
}

static int is_valid_card_dir(const char *name) {
    int num, pos = 0;

    if (sscanf(name, "card%d%n", &num, &pos) == 1) {
        // verifica se a pos é maior do que 4 e se a posicao 5 é vazia se sim
        // vapo
        return (pos > 4 && name[pos] == '\0');
    }
    return 0;
}

static bool find_vendor_path(const char *card_dir, char *vendor, size_t size) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s/%s/device/vendor", DRM_PATH, card_dir);
    return read_first_line(path, vendor, size);
}

static bool find_gpu_path(char *gpu_path, size_t size) {
    DIR *dir = opendir(DRM_PATH);
    if (!dir) {
        perror("opendir");
        return false;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!is_valid_card_dir(entry->d_name)) {
            continue;
        }
        // char complete_path[MAX_PATH];
        char vendor[VENDOR_SIZE];
        if (find_vendor_path(entry->d_name, vendor, sizeof(vendor)) &&
            strcmp(vendor, "0x1002") == 0) {
            snprintf(gpu_path, size, "%s/%s/device", DRM_PATH, entry->d_name);
            closedir(dir);
            return true;
        }
    }
    closedir(dir);
    return false;
}

static bool is_valid_hwmon_dir(const char *d_name) {
    // verificar hwmonX
    int num, pos = 0;

    if ((sscanf(d_name, "hwmon%d%n", &num, &pos)) == 1) {
        return (pos > 5 || d_name[pos] == '\0');
    }
    return false;
}

static bool find_hwmon_dir(const char *gpu_path, char *hwmon_path,
                           size_t size) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s/hwmon", gpu_path);
    DIR *dir = opendir(path);
    if (!dir) {
        perror("opendir");
        return false;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!is_valid_hwmon_dir(entry->d_name)) {
            continue;
        }
        if (entry->d_name[0] != '.') {
            snprintf(hwmon_path, size, "%s/%s", path, entry->d_name);
            closedir(dir);
            return true;
        }
    }
    closedir(dir);
    return false;
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    fclose(f);
    return true;
}

static bool can_write_file(const char *path) {
    FILE *f = fopen(path, "r+");
    if (!f) {
        return false;
    }
    fclose(f);
    return true;
}

static bool is_valid_temp_label_file(const char *d_name) {
    int num = 0, pos = 0;

    if (!isdigit((unsigned char)d_name[4])) {
        return false;
    }

    if (sscanf(d_name, "temp%d_label%n", &num, &pos) == 1) {
        return num >= 1 && pos > 10 && d_name[pos] == '\0';
    }
    return false;
}

static bool find_temp_paths(const char *hwmon_dir, GpuPaths *out) {
    DIR *dir = opendir(hwmon_dir);
    if (!dir) {
        perror("opendir");
        return false;
    }

    out->edge_path[0] = '\0';
    out->junction_path[0] = '\0';

    bool found_edge = false;
    bool found_junction = false;
    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL) {
        if (!is_valid_temp_label_file(entry->d_name)) {
            continue;
        }

        char label_path[PATH_MAX];
        int n = snprintf(label_path, sizeof(label_path), "%s/%s", hwmon_dir,
                         entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(label_path)) {
            continue;
        }

        char buffer[50];
        if (!read_first_line(label_path, buffer, sizeof(buffer))) {
            continue;
        }

        int label_num;
        if (sscanf(entry->d_name, "temp%d_label", &label_num) != 1) {
            continue;
        }

        if (!found_edge && strcmp(buffer, "edge") == 0) {
            n = snprintf(out->edge_path, sizeof(out->edge_path),
                         "%s/temp%d_input", hwmon_dir, label_num);
            found_edge = (n >= 0 && (size_t)n < sizeof(out->edge_path));
        } else if (!found_junction && strcmp(buffer, "junction") == 0) {
            n = snprintf(out->junction_path, sizeof(out->junction_path),
                         "%s/temp%d_input", hwmon_dir, label_num);
            found_junction = (n >= 0 && (size_t)n < sizeof(out->junction_path));
        }

        if (found_edge && found_junction) {
            break;
        }
    }

    closedir(dir);
    return found_junction;
}

bool gpu_read_sensors(const GpuPaths *paths, double *edge_c, double *hotspot_c,
                      int *sclk_mhz) {
    char buf[64];

    if (paths->edge_path[0] != '\0' &&
        read_first_line(paths->edge_path, buf, sizeof(buf))) {
        *edge_c = strtod(buf, NULL) / 1000.0;
    } else {
        *edge_c = -1.0;
    }

    if (!read_first_line(paths->junction_path, buf, sizeof(buf))) {
        return false;
    }
    *hotspot_c = strtod(buf, NULL) / 1000.0;

    if (!read_first_line(paths->freq_path, buf, sizeof(buf))) {
        return false;
    }
    *sclk_mhz = (int)(strtoll(buf, NULL, 10) / 1000000LL);

    return true;
}

bool gpu_detect(GpuPaths *out) {
    if (!out) {
        return false;
    }
    *out = (GpuPaths){0};
    if (!find_gpu_path(out->device_dir, sizeof(out->device_dir))) {
        printf("[DIAG] GPU amd not found\n");
        return false;
    }

    printf("GPU PATH: %s\n", out->device_dir);

    if (!find_hwmon_dir(out->device_dir, out->hwmon_dir,
                        sizeof(out->hwmon_dir))) {
        printf("[DIAG] AMD hwmon not found\n");
        return false;
    }
    printf("HWMON PATH: %s\n", out->hwmon_dir);

    // freq patch freq1_input from hwmon
    snprintf(out->freq_path, sizeof(out->freq_path), "%s/freq1_input",
             out->hwmon_dir);

    printf("freq path %s\n", out->freq_path);

    // od clk patch pp_od_clk_voltage from device
    snprintf(out->od_path, sizeof(out->od_path), "%s/pp_od_clk_voltage",
             out->device_dir);

    printf("od path %s\n", out->od_path);
    // check if od exists and it can be writed
    out->has_od = (can_write_file(out->od_path));

    // junction path and edge path
    find_temp_paths(out->hwmon_dir, out);

    printf("Junction path: %s\n", out->junction_path);

    return true;
}
