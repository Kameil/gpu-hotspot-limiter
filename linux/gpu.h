#ifndef GPU_H
#define GPU_H

#include <limits.h>
#include <stdbool.h>

typedef struct {
    char device_dir[PATH_MAX];
    char hwmon_dir[PATH_MAX];
    char edge_path[PATH_MAX];
    char junction_path[PATH_MAX];
    char freq_path[PATH_MAX];
    char od_path[PATH_MAX];
    bool has_od;
} GpuPaths;

bool gpu_detect(GpuPaths *out);
bool gpu_read_sensors(const GpuPaths *paths, double *edge_c, double *hotspot_c,
                      int *sclk_mhz);

#endif
