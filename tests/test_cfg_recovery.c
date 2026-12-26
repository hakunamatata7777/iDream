/* Unit test for VMAppleCfg Recovery Mode bit (0x34 bit 16) and SDOM preservation (0x2c = 1). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "machine.h"

/* Minimal stub implementations so devices/cfg.c links standalone on Linux without core/machine.c. */
static uint64_t last_mmio_pa, last_mmio_size;
static HvMmioRead last_mmio_read;
static HvMmioWrite last_mmio_write;
static void *last_mmio_opaque;

int hv_machine_add_mmio(HvMachine *m, uint64_t pa, uint64_t size, void *opaque,
                        HvMmioRead read_fn, HvMmioWrite write_fn, const char *name) {
    (void)m;
    (void)name;
    last_mmio_pa = pa;
    last_mmio_size = size;
    last_mmio_opaque = opaque;
    last_mmio_read = read_fn;
    last_mmio_write = write_fn;
    return 0;
}

int hv_machine_add_ram(HvMachine *m, uint64_t pa, uint64_t size, void *host, int readonly) {
    (void)m;
    (void)pa;
    (void)size;
    (void)host;
    (void)readonly;
    return 0;
}

static uint32_t read32(void) {
    return (uint32_t)last_mmio_read(last_mmio_opaque, 0x34, 4);
}

int main(void) {
    unsetenv("HV_CFG_POKE");
    HvMachine m;
    memset(&m, 0, sizeof m);

    /* 1. Normal boot: SDOM (0x2c) = 1, DFU (0x34 bit 0) = 0, Recovery (0x34 bit 16) = 0. */
    {
        HvCfgParams p = {.nr_cpus = 4, .ecid = 0x123456789abcdef0ull, .ram_size = 4ull << 30, .seed = 1};
        uint8_t *cfg = hv_cfg_create(&m, 0x400000, &p);
        assert(cfg != NULL);
        assert(last_mmio_pa == 0x400000 && last_mmio_size == 0x10000);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x28, 4) == 0u);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x2c, 4) == 1u);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x30, 4) == 1u);
        assert(read32() == 0u);
        free(cfg);
    }

    /* 2. 1TR Recovery boot: SDOM (0x2c) stays 1, DFU bit 0 stays 0, bit 16 (0x10000) is set. */
    {
        HvCfgParams p = {.nr_cpus = 4, .ecid = 0x123456789abcdef0ull, .ram_size = 4ull << 30,
                         .boot_recovery = 1, .seed = 1};
        uint8_t *cfg = hv_cfg_create(&m, 0x400000, &p);
        assert(cfg != NULL);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x28, 4) == 0u);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x2c, 4) == 1u);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x30, 4) == 1u);
        uint32_t flags = read32();
        assert((flags & 1u) == 0u);
        assert((flags & (1u << 16)) == 0x10000u);

        /* Simulate AVPBooter 0x103f2c clearing bit 0 of 0x34 before jumping to LLB.vma2:
           bit 16 MUST survive for LLB's 5-second power-button hold (0x16e74). */
        last_mmio_write(last_mmio_opaque, 0x34, flags & ~1u, 4);
        uint32_t after_avp = read32();
        assert(after_avp == 0x10000u);
        free(cfg);
    }

    /* 3. DFU installer boot: run_installer1/2 = 1, SDOM = 1, bit 16 = 0. */
    {
        HvCfgParams p = {.nr_cpus = 4, .ecid = 0x123456789abcdef0ull, .ram_size = 4ull << 30,
                         .run_installer1 = 1, .run_installer2 = 1, .seed = 1};
        uint8_t *cfg = hv_cfg_create(&m, 0x400000, &p);
        assert(cfg != NULL);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x28, 4) == 1u);
        assert((uint32_t)last_mmio_read(last_mmio_opaque, 0x2c, 4) == 1u);
        assert(read32() == 1u);
        free(cfg);
    }

    puts("test_cfg_recovery: PASS");
    return 0;
}
