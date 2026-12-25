/* host/legacy_dtree.c: deterministic minimal DeviceTree identity patcher used in Strict iCloud Mode.
   Verifies MLB validation, boot_args parsing, ADT root scanning, and that ONLY root `model` and
   `mlb-serial-number` are modified while `compatible`, `system-id`, `model-number`, and
   `product-name` stay byte-for-byte untouched. */
#include "legacy_dtree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
static void check(const char *name, int got, int want) {
    checks++;
    if (got != want) {
        fprintf(stderr, "FAIL %s: %d != %d\n", name, got, want);
        failures++;
    }
}

typedef struct {
    uint8_t *buf;
    size_t len, cap;
} Blob;

static void blob_append(Blob *b, const void *src, size_t n) {
    if (b->len + n > b->cap) {
        b->cap = (b->cap ? b->cap * 2 : 512) + n;
        b->buf = realloc(b->buf, b->cap);
    }
    memcpy(b->buf + b->len, src, n);
    b->len += n;
}

static void blob_u32(Blob *b, uint32_t v) { blob_append(b, &v, 4); }

static void blob_prop(Blob *b, const char *name, const void *val, uint32_t len) {
    char key[32] = {0};
    strncpy(key, name, sizeof key - 1);
    blob_append(b, key, 32);
    blob_u32(b, len);
    blob_append(b, val, len);
    uint8_t pad[3] = {0};
    if (len & 3) blob_append(b, pad, 4 - (len & 3));
}

static Blob build_adt(const char *model_str, const uint8_t mlb[32],
                      const char *compat, size_t compat_len,
                      const uint8_t sysid[16], const char *model_num, const char *product_name) {
    Blob b = {0};
    blob_u32(&b, 7); /* 7 root properties */
    blob_u32(&b, 0); /* 0 children */
    blob_prop(&b, "name", "device-tree", 12);
    blob_prop(&b, "compatible", compat, (uint32_t)compat_len);
    uint8_t model_slot[14] = {0};
    memcpy(model_slot, model_str, strlen(model_str) + 1);
    blob_prop(&b, "model", model_slot, sizeof model_slot);
    blob_prop(&b, "mlb-serial-number", mlb, 32);
    blob_prop(&b, "system-id", sysid, 16);
    blob_prop(&b, "model-number", model_num, (uint32_t)strlen(model_num) + 1);
    blob_prop(&b, "product-name", product_name, (uint32_t)strlen(product_name) + 1);
    return b;
}

static const uint8_t *find_prop(const uint8_t *tree, size_t size, const char *wanted, uint32_t *out_len) {
    uint32_t count;
    memcpy(&count, tree, 4);
    size_t at = 8;
    for (uint32_t i = 0; i < count && at + 36 <= size; i++) {
        const char *k = (const char *)tree + at;
        uint32_t len;
        memcpy(&len, tree + at + 32, 4);
        len &= 0x7fffffffu;
        at += 36;
        if (!strcmp(k, wanted)) {
            if (out_len) *out_len = len;
            return tree + at;
        }
        at += (len + 3u) & ~3u;
    }
    return NULL;
}

int main(void) {
    /* 1. MLB checksum validation (17-char base-34 mod 34) */
    const char *good_mlb = "C07921303J9KXPGBH"; /* check: verify dynamically below */
    /* Compute exact valid KXPG MLB for test */
    static const char alpha[] = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    char mlb[18] = "C07921303J9KXPG10";
    unsigned sum = 0;
    for (unsigned i = 0; i < 16; i++)
        sum += (unsigned)(strchr(alpha, mlb[i]) - alpha) * (i & 1 ? 3u : 1u);
    mlb[16] = alpha[(34 - sum % 34) % 34];
    (void)good_mlb;
    check("valid mlb accepted", hv_legacy_mlb_valid(mlb), 1);

    char bad_mlb[18];
    memcpy(bad_mlb, mlb, 18);
    bad_mlb[16] = (mlb[16] == 'A') ? 'B' : 'A';
    check("bad check char rejected", hv_legacy_mlb_valid(bad_mlb), 0);
    check("short mlb rejected", hv_legacy_mlb_valid("C07921303J9KXPG"), 0);
    check("invalid letter I rejected", hv_legacy_mlb_valid("I07921303J9KXPG1A"), 0);
    check("null mlb rejected", hv_legacy_mlb_valid(NULL), 0);

    /* 2. boot_args parsing (physical and kernel-virtual DT pointers) */
    uint8_t args[112] = {0};
    uint16_t rev_ver[2] = {2, 2};
    uint64_t q[13] = {0};
    q[1] = 0xfffffe0007004000ull; /* virtBase */
    q[2] = 0x800000000ull;        /* physBase */
    q[3] = 0x100000000ull;        /* memSize = 4 GB */
    q[12] = q[1] + 0x2000000ull;  /* deviceTreeP (VA) */
    memcpy(args, q, sizeof q);
    memcpy(args, rev_ver, sizeof rev_ver);
    uint32_t dt_sz = 0x8000;
    memcpy(args + 104, &dt_sz, 4);
    uint64_t out_pa = 0;
    size_t out_sz = 0;
    check("boot_args VA resolved", hv_legacy_dt_boot_args(args, sizeof args, 0x800000000ull, 0x100000000ull, &out_pa, &out_sz), 1);
    check("boot_args VA pa match", out_pa == 0x802000000ull, 1);
    check("boot_args size match", out_sz == 0x8000, 1);

    q[12] = 0x803000000ull; /* physical DT pointer */
    memcpy(args + 96, &q[12], 8);
    check("boot_args PA resolved", hv_legacy_dt_boot_args(args, sizeof args, 0x800000000ull, 0x100000000ull, &out_pa, &out_sz), 1);
    check("boot_args PA match", out_pa == 0x803000000ull, 1);

    q[12] = 0x900000000ull; /* out of RAM */
    memcpy(args + 96, &q[12], 8);
    check("boot_args out-of-range rejected", hv_legacy_dt_boot_args(args, sizeof args, 0x800000000ull, 0x100000000ull, &out_pa, &out_sz), 0);

    /* 3. ADT minimal patching preserves compatible, system-id, model-number, product-name */
    const char compat[] = "VMA2MACOSAP\0VirtualMac2,1\0AppleVirtualPlatformARM";
    const uint8_t zero_mlb[32] = {0};
    const uint8_t sysid[16] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x47, 0x88,
                               0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01};
    Blob dt = build_adt("VirtualMac2,1", zero_mlb, compat, sizeof compat, sysid, "VM0001", "Apple Virtual Machine 1");

    HvLegacyDTFields f = {0};
    check("fields found on VirtualMac2,1", hv_legacy_dt_fields(dt.buf, dt.len, &f), 1);
    check("apply Macmini8,1 + MLB", hv_legacy_dt_apply(dt.buf, dt.len, mlb, "Macmini8,1"), 1);

    uint32_t plen = 0;
    const uint8_t *p = find_prop(dt.buf, dt.len, "model", &plen);
    check("model patched to Macmini8,1", p && strcmp((const char *)p, "Macmini8,1") == 0, 1);

    p = find_prop(dt.buf, dt.len, "mlb-serial-number", &plen);
    check("mlb patched (17 chars + zero pad)", p && plen == 32 && memcmp(p, mlb, 17) == 0 && p[17] == 0 && p[31] == 0, 1);

    p = find_prop(dt.buf, dt.len, "compatible", &plen);
    check("compatible untouched", p && plen == sizeof compat && memcmp(p, compat, sizeof compat) == 0, 1);

    p = find_prop(dt.buf, dt.len, "system-id", &plen);
    check("system-id untouched", p && plen == 16 && memcmp(p, sysid, 16) == 0, 1);

    p = find_prop(dt.buf, dt.len, "model-number", &plen);
    check("model-number untouched", p && strcmp((const char *)p, "VM0001") == 0, 1);

    p = find_prop(dt.buf, dt.len, "product-name", &plen);
    check("product-name untouched", p && strcmp((const char *)p, "Apple Virtual Machine 1") == 0, 1);

    /* Idempotency & refusing to overwrite an existing different MLB */
    check("idempotent re-apply succeeds", hv_legacy_dt_apply(dt.buf, dt.len, mlb, "Macmini8,1"), 1);
    check("unsupported model rejected", hv_legacy_dt_apply(dt.buf, dt.len, mlb, "Mac17,13"), 0);

    char other_mlb[18] = "C07921303J9KXPG20";
    sum = 0;
    for (unsigned i = 0; i < 16; i++)
        sum += (unsigned)(strchr(alpha, other_mlb[i]) - alpha) * (i & 1 ? 3u : 1u);
    other_mlb[16] = alpha[(34 - sum % 34) % 34];
    check("conflicting non-zero MLB refused", hv_legacy_dt_apply(dt.buf, dt.len, other_mlb, "Macmini8,1"), 0);

    free(dt.buf);
    printf("legacy dtree: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
