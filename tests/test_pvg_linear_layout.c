#include "pvg_linear_layout.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void) {
    /* The Finder icon's row stride and a directly addressable control. */
    assert(hv_pvg_linear_layout(102, 102, 4, 0, 416, 416 * 102, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(102, 102, 4, 0, 512, 512 * 102, 64) == HV_PVG_LINEAR_VIEW);
    /* BGRA layouts captured from the macOS 27 login screen and desktop. */
    assert(hv_pvg_linear_layout(36, 32, 4, 0, 160, 16384, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(52, 52, 4, 0, 224, 16384, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(128, 128, 4, 32, 512, 81920, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(44, 44, 4, 2736, 1088, 65536, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(210, 210, 4, 0, 848, 180224, 64) == HV_PVG_LINEAR_COPY);

    assert(hv_pvg_linear_layout(128, 128, 4, 64, 512, 81920, 64) == HV_PVG_LINEAR_VIEW);
    assert(hv_pvg_linear_layout(4, 2, 4, 0, 64, 80, 64) == HV_PVG_LINEAR_COPY);
    assert(hv_pvg_linear_layout(4, 2, 4, 0, 64, 79, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(36, 32, 4, 1, 160, 16384, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(36, 32, 4, 0, 161, 16384, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(52, 52, 4, 0, 160, 16384, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(2, 1, 4, UINT64_MAX - 3, 64, UINT64_MAX, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(UINT64_MAX, 2, 4, 0, UINT64_MAX - 3, UINT64_MAX, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(1, UINT64_MAX, 1, 0, 16, UINT64_MAX, 64) == HV_PVG_LINEAR_INVALID);
    assert(hv_pvg_linear_layout(1, 0, 4, 0, 64, 16384, 64) == HV_PVG_LINEAR_INVALID);
    puts("PVG linear texture layouts: passed");
    return 0;
}
