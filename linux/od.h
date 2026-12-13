#ifndef OD_H
#define OD_H

#include "gpu.h"
#include <stdbool.h>

typedef struct {
    int default_min_mhz;
    int default_max_mhz;
    int range_min_mhz;
    int range_max_mhz;
} GpuOdLimits;

bool od_read_limits(const GpuPaths *paths, GpuOdLimits *out);
bool od_set_max_clock(const GpuPaths *paths, const GpuOdLimits *limits,
                      int target_mhz);
bool od_reset_clock(const GpuPaths *paths);

#endif
