#ifndef HENGE_PVG_LINEAR_LAYOUT_H
#define HENGE_PVG_LINEAR_LAYOUT_H

#include <stdint.h>

typedef enum {
    HV_PVG_LINEAR_INVALID,
    HV_PVG_LINEAR_VIEW,
    HV_PVG_LINEAR_COPY,
} HvPvgLinearLayout;

static inline HvPvgLinearLayout hv_pvg_linear_layout(uint64_t width, uint64_t height, uint64_t pixel,
                                                     uint64_t offset, uint64_t row, uint64_t length,
                                                     uint64_t alignment) {
    if (!pixel || !width || !height || offset > length || width > row / pixel ||
        row % pixel || offset % pixel)
        return HV_PVG_LINEAR_INVALID;
    uint64_t available = length - offset;
    uint64_t last_row_bytes = width * pixel;
    if (last_row_bytes > available || height - 1 > (available - last_row_bytes) / row)
        return HV_PVG_LINEAR_INVALID;
    if (height <= available / row && (!alignment || (row % alignment == 0 && offset % alignment == 0)))
        return HV_PVG_LINEAR_VIEW;
    return HV_PVG_LINEAR_COPY;
}

#endif
