#ifndef HENGEVM_LEGACY_DTREE_H
#define HENGEVM_LEGACY_DTREE_H

#include <stddef.h>
#include <stdint.h>

typedef struct HvLegacyDTFields {
    size_t mlb;
    size_t model;
    size_t model_size;
} HvLegacyDTFields;

int hv_legacy_mlb_valid(const char *mlb);
int hv_legacy_dt_boot_args(const uint8_t *args, size_t size, uint64_t ram_base, uint64_t ram_size,
                           uint64_t *tree_pa, size_t *tree_size);
int hv_legacy_dt_fields(const uint8_t *tree, size_t size, HvLegacyDTFields *fields);
int hv_legacy_dt_apply(uint8_t *tree, size_t size, const char *mlb, const char *model);

#endif
