#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/* host/dt_fixup.c: the identity rewrite, on crafted device trees. The blob
   builder lays out a v17 tree the way the firmware's comes: root `model`,
   /product/product-name, and neighbours that must not move. */
#include "dt_fixup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static uint8_t blob[8192];
static uint32_t spos, stroff, strpos, last_len_off;

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void b_reset(void) {
    memset(blob, 0, sizeof blob);
    spos = 40 + 16; /* header, then one empty reservation entry */
    stroff = 4096;
    strpos = 0;
}
static void b_begin(const char *name) {
    put32(blob + spos, 1);
    spos += 4;
    uint32_t n = (uint32_t)strlen(name) + 1;
    memcpy(blob + spos, name, n);
    spos += (n + 3) & ~3u;
}
static void b_end(void) {
    put32(blob + spos, 2);
    spos += 4;
}
static void b_prop_slot(const char *name, const char *value, uint32_t slot) {
    uint32_t nameoff = strpos, nn = (uint32_t)strlen(name) + 1;
    memcpy(blob + stroff + strpos, name, nn);
    strpos += nn;
    uint32_t vn = (uint32_t)strlen(value) + 1;
    last_len_off = spos + 4;
    put32(blob + spos, 3);
    put32(blob + spos + 4, slot);
    put32(blob + spos + 8, nameoff);
    memcpy(blob + spos + 12, value, vn);
    memset(blob + spos + 12 + vn, 0, slot - vn);
    spos += 12 + ((slot + 3) & ~3u);
}
static void b_prop(const char *name, const char *value) {
    b_prop_slot(name, value, (uint32_t)strlen(value) + 1);
}
static void b_finish(void) {
    put32(blob + spos, 9);
    spos += 4;
    put32(blob + 0, 0xd00dfeed);
    put32(blob + 4, stroff + strpos); /* the strings block sits past the struct, inside totalsize */
    put32(blob + 8, 40 + 16);
    put32(blob + 12, stroff);
    put32(blob + 16, 40);
    put32(blob + 20, 17);
    put32(blob + 24, 16);
    put32(blob + 28, 0);
    put32(blob + 32, strpos);
    put32(blob + 36, spos - (40 + 16));
}
/* The firmware's tree, as far as identity goes. name_off receives the offset of
   product-name's length field, so the test can check it never moves. */
static void b_vmapple(const char *product_name, uint32_t *name_len_off) {
    b_reset();
    b_begin("");
    b_prop("model", "VirtualMac2,1");
    b_prop("compatible", "VMA2MACOSAP");
    b_begin("product");
    b_prop("product-name", product_name);
    if (name_len_off) *name_len_off = last_len_off;
    b_prop("product-soc-name", "Apple M1 (Virtual)");
    b_prop("product-description", "virtual machine for ARM-v8.4 with Apple Silicon extensions");
    b_end();
    b_begin("chosen");
    b_prop("boot-args", "");
    b_end();
    b_end();
    b_finish();
}

static void test_both(void) {
    uint32_t len_off = 0;
    b_vmapple("Apple Virtual Machine 1", &len_off);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 2);
    CHECK(memcmp(blob + len_off + 8, "iPhone 17 Pro\0", 14) == 0);
    CHECK(get32(blob + len_off) == 24);                    /* the property keeps its length */
    for (uint32_t i = 14; i < 24; i++) CHECK(blob[len_off + 8 + i] == 0); /* NUL-padded */
    CHECK(!memmem(blob, get32(blob + 4), "Apple Virtual Machine 1", 24));
    CHECK(!memmem(blob, get32(blob + 4), "VirtualMac2,1", 12));
    CHECK(memmem(blob, get32(blob + 4), "iPhone18,1", 10));
    CHECK(memmem(blob, get32(blob + 4), "Apple M1 (Virtual)", 17)); /* the chip is the cfg region's business */
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);       /* a second pass changes nothing */
}

static void test_name_only(void) {
    b_vmapple("Apple Virtual Machine 1", NULL);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "iPhone 17 Pro", NULL) == 1);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 1);
    CHECK(memmem(blob, get32(blob + 4), "VirtualMac2,1", 12));
}

static void test_too_long(void) {
    uint32_t len_off = 0;
    b_vmapple("Apple Virtual Machine 1", &len_off);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "A name far too long for the slot", NULL) == 0); /* nothing fits: nothing to do */
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);
    CHECK(memcmp(blob + len_off + 8, "Apple Virtual Machine 1", 24) == 0);
}

static void test_other_tree(void) {
    b_vmapple("Some Other Machine", NULL);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 1); /* the model is stock; the name is not ours to touch */
    CHECK(memmem(blob, get32(blob + 4), "Some Other Machine", 19));
}

static void test_garbage(void) {
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    b_reset();
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);       /* all zero */
    CHECK(hv_dt_fixup_blob(blob, 10) == 0);                /* truncated header */
    b_vmapple("Apple Virtual Machine 1", NULL);
    CHECK(hv_dt_fixup_blob(blob, 40) == 0);                /* header only */
    put32(blob + 4, 0xffffffff);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);       /* totalsize lies */
    b_vmapple("Apple Virtual Machine 1", NULL);
    put32(blob + 8, 0xffff0000);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);       /* struct offset lies */
    b_vmapple("Apple Virtual Machine 1", NULL);
    put32(blob + (40 + 16) + 4 + 4 + 4, 0xffffff00);         /* first property's length lies (BEGIN_NODE, name "", PROP) */
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0);
}

static void test_scan(void) {
    uint64_t size = 2 << 20;
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    b_vmapple("Apple Virtual Machine 1", NULL);
    memcpy(ram + 0x10000, blob, get32(blob + 4));
    CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    hv_dt_fixup_poll(); /* the first pass scans at once */
    CHECK(memmem(ram, size, "iPhone 17 Pro", 13));
    CHECK(memmem(ram, size, "iPhone18,1", 10));
    hv_dt_fixup_poll(); /* throttled: a no-op, and safe */
    CHECK(hv_dt_fixup_start(ram, size, 0, NULL, NULL) == 0); /* AMFI bypass is opt-in (off by default) */
    hv_dt_fixup_set_amfi_bypass(1);
    CHECK(hv_dt_fixup_start(ram, size, 0, NULL, NULL) == 1); /* opt-in AMFI bypass activates scan */
    hv_dt_fixup_poll();
    free(ram);
}

static void test_oversized_slot(void) {
    b_reset();
    b_begin("");
    b_prop("model", "VirtualMac2,1");
    b_begin("product");
    b_prop_slot("product-name", "Apple Virtual Machine 1", 64); /* a fixed-size slot, NUL-padded */
    uint32_t len_off = last_len_off;
    b_end();
    b_end();
    b_finish();
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "iPhone 17 Pro", NULL) == 1);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 1);
    CHECK(get32(blob + len_off) == 64); /* the slot keeps its size */
    CHECK(memcmp(blob + len_off + 8, "iPhone 17 Pro\0", 14) == 0);
    for (uint32_t i = 14; i < 64; i++) CHECK(blob[len_off + 8 + i] == 0);
}

static void test_final_tree(void) {
    uint64_t size = 2 << 20;
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    b_vmapple("Apple Virtual Machine 1", NULL);
    uint32_t total = get32(blob + 4);
    memcpy(ram + 0x8000, blob, total);
    CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    CHECK(hv_dt_fixup_tree(0x8000, total) == 1); /* boot_args named it */
    CHECK(hv_dt_fixup_tree(0, 0) == 1);          /* already held */
    hv_dt_fixup_poll();                          /* patches the final tree at once, no throttle */
    CHECK(memmem(ram, size, "iPhone 17 Pro", 13));
    CHECK(memmem(ram, size, "iPhone18,1", 10));
    hv_dt_fixup_stop();
    hv_dt_fixup_poll();                          /* inactive: safe */
    CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", NULL) == 1);
    CHECK(hv_dt_fixup_tree(0x9000, 100) == 0);   /* no tree at that address */
    free(ram);
}

static void test_string_fallback(void) {
    uint64_t size = 2 << 20;
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    memcpy(ram + 0x50000, "Apple Virtual Machine 1\0", 24); /* the string, but no tree magic anywhere */
    CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", NULL) == 1);
    hv_dt_fixup_poll();
    CHECK(memmem(ram, size, "iPhone 17 Pro", 13));
    CHECK(!memmem(ram, size, "Apple Virtual Machine 1", 24));
    free(ram);
}

static void test_string_tree(void) {
    uint64_t size = 2 << 20;
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    b_vmapple("Apple Virtual Machine 1", NULL);
    uint32_t total = get32(blob + 4);
    memcpy(ram + 0x10004, blob, total); /* 4-byte aligned: neither the page nor the 16-byte scan sees it */
    CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", "iPhone18,1") == 1);
    hv_dt_fixup_poll(); /* the string anchor walks back to the magic and patches */
    CHECK(memmem(ram, size, "iPhone 17 Pro", 13));
    CHECK(memmem(ram, size, "iPhone18,1", 10));
    free(ram);
}

/* Apple's ADT: nodes of {u32 prop_count, u32 child_count}, properties of
   {char name[32], u32 size, value}. No magic. (m1n1 adt.py.) */
static uint8_t adt[8192];
static uint32_t apos;
static void a_u32(uint32_t v) {
    adt[apos] = (uint8_t)v;
    adt[apos + 1] = (uint8_t)(v >> 8);
    adt[apos + 2] = (uint8_t)(v >> 16);
    adt[apos + 3] = (uint8_t)(v >> 24);
    apos += 4;
}
static void a_prop(const char *name, const char *value, uint32_t size) {
    memset(adt + apos, 0, 32);
    memcpy(adt + apos, name, strlen(name));
    apos += 32;
    a_u32(size);
    memcpy(adt + apos, value, size);
    apos += (size + 3) & ~3u;
}
static void build_adt(void) {
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(2); /* root: two properties */
    a_u32(1); /* one child */
    a_prop("model", "VirtualMac2,1\0", 14);
    a_prop("compatible", "VirtualMac2,1\0AppleVirtualPlatformARM\0", 38); /* must NOT change */
    a_u32(1); /* product child: one property */
    a_u32(0);
    a_prop("product-name", "Apple Virtual Machine 1\0", 24);
}

static void test_adt(void) {
    build_adt();
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, "iPhone 18 Pro Max", "iPhone19,7") == 1);
    CHECK(hv_dt_fixup_tree(0, apos) == 1); /* parses as an ADT, patches at once */
    CHECK(memmem(adt, apos, "iPhone19,7", 10));            /* model rewritten */
    CHECK(memmem(adt, apos, "iPhone 18 Pro Max", 17));     /* product-name rewritten */
    CHECK(!memmem(adt, apos, "Apple Virtual Machine 1", 23));
    CHECK(memmem(adt, apos, "VirtualMac2,1", 13));         /* compatible keeps it: driver matching safe */
    CHECK(memmem(adt, apos, "AppleVirtualPlatformARM", 23));
    int again = 0;
    CHECK(hv_dt_fixup_tree(0, apos) == 1);                 /* already held */
    (void)again;
}

/* The rest of the identity (devices/platform.c) in the tree's own properties: a string where the
   firmware put a printable string, sixteen bytes where it put system-id, and nothing anywhere
   else -- a binary property of another size keeps its bytes, and a tree without them is untouched
   (the firmware of this guest may well not carry them; then only the config region and the
   product name say who the machine is). */
static void a_prop_bytes(const char *name, const uint8_t *value, uint32_t size) {
    memset(adt + apos, 0, 32);
    memcpy(adt + apos, name, strlen(name));
    apos += 32;
    a_u32(size);
    memcpy(adt + apos, value, size);
    apos += (size + 3) & ~3u;
}

/* A root carrying the identity properties the way iBoot's tree carries them, with a stock serial
   the firmware made up. */
static void build_identity_adt(void) {
    static const uint8_t stale[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(4); /* root: four properties */
    a_u32(1); /* one child */
    a_prop("serial-number", "C02XXXXXXXXX\0", 13);
    a_prop("mlb-serial-number", "C0212345678901234\0", 18);
    a_prop("model-number", "Z0000000000\0", 12);
    a_prop_bytes("system-id", stale, 16);
    a_u32(1);
    a_u32(0);
    a_prop("product-name", "Apple Virtual Machine 1\0", 24);
}

static void test_identity_props(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x1234, mac, NULL);
    build_identity_adt();
    hv_dt_fixup_set_identity(&id);                                 /* before start: start takes it */
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, NULL, NULL) == 1); /* the identity alone is a reason to scan */
    CHECK(hv_dt_fixup_tree(0, apos) == 1);                         /* took the tree */
    CHECK(memmem(adt, apos, id.serial, strlen(id.serial)));
    CHECK(memmem(adt, apos, id.mlb, 17));
    CHECK(memmem(adt, apos, id.model_number, 11)); /* the model number, where the tree had a slot */
    CHECK(memmem(adt, apos, id.uuid, 16));
    CHECK(!memmem(adt, apos, "C02XXXXXXXXX", 12));
    CHECK(!memmem(adt, apos, "C0212345678901234", 17));
    CHECK(!memmem(adt, apos, "Z0000000000", 11));
    CHECK(hv_dt_fixup_tree(0, apos) == 1);               /* held, and still this machine's */
    CHECK(memmem(adt, apos, id.serial, strlen(id.serial)));
    /* One shot: the next machine does not inherit this one's identity. */
    build_identity_adt();
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, "iPhone 18 Pro Max", NULL) == 1);
    CHECK(hv_dt_fixup_tree(0, apos) == 1);
    CHECK(memmem(adt, apos, "iPhone 18 Pro Max", 17)); /* the name still goes in */
    CHECK(memmem(adt, apos, "C02XXXXXXXXX", 12));     /* the stock serial stays */
    CHECK(memmem(adt, apos, "Z0000000000", 11));      /* and the stock model number */
    CHECK(!memmem(adt, apos, id.serial, strlen(id.serial)));
}

/* iBoot's serial-number as one machine's tree carried it: eight characters and then bytes the
   firmware never set, in a slot with room for a real serial -- what a guest printed as
   "C02D5T2M" followed by symbols. It is replaced; a slot too short for the value grows in the
   buffer boot_args publishes, so the guest reads the whole chosen serial. */
static void test_identity_short_serial(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    static const uint8_t stub[64] = {'C', '0', '2', 'D', '5', 'T', '2', 'M', 0x91, 0x24, 0x20, 0xc3, 0x9c, 0x21};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x5150, mac, NULL);
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(1);
    a_u32(0);
    a_prop_bytes("serial-number", stub, sizeof stub);
    uint32_t len_off = apos - 64; /* the value's offset: 32 bytes of name, 4 of size, then the value */
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, NULL, NULL) == 1);
    CHECK(hv_dt_fixup_tree(0, apos) == 1);
    CHECK(adt[len_off - 4] == 64);                       /* the slot keeps its size (little-endian ADT) */
    CHECK(memcmp(adt + len_off, id.serial, strlen(id.serial)) == 0); /* the whole serial, not eight characters */
    for (uint32_t i = 13; i < 64; i++) CHECK(adt[len_off + i] == 0); /* and nothing after it */
    CHECK(!memmem(adt, apos, "C02D5T2M", 8));
    /* A slot too short for the chosen serial grows in the buffer boot_args published: the rest
       of the tree moves along, and the guest reads the whole serial instead of the firmware's
       eight characters and the next property's name. */
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(1);
    a_u32(0);
    a_prop_bytes("serial-number", stub, 8);
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, NULL, NULL) == 1);
    CHECK(hv_dt_fixup_tree(0, sizeof adt) == 1); /* the whole buffer is the room it may use */
    CHECK(adt[40] == 11);                        /* the property's size, now eleven bytes */
    CHECK(memcmp(adt + 44, id.serial, strlen(id.serial) + 1) == 0);
    CHECK(!memmem(adt, sizeof adt, "C02D5T2M", 8));
    /* Growing the slot moves the rest of the tree along: the properties after it still line up
       and are patched too. */
    static const uint8_t other[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(3);
    a_u32(0);
    a_prop_bytes("serial-number", stub, 8);
    a_prop("mlb-serial-number", "C0212345678901234\0", 18);
    a_prop_bytes("system-id", other, 16);
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, NULL, NULL) == 1);
    CHECK(hv_dt_fixup_tree(0, sizeof adt) == 1);
    CHECK(memcmp(adt + 44, id.serial, strlen(id.serial) + 1) == 0);
    CHECK(memmem(adt, sizeof adt, id.mlb, strlen(id.mlb)));
    CHECK(memmem(adt, sizeof adt, id.uuid, 16));
}

static void build_tree_adt(void);

/* A tree whose product name is already the chosen one (iBoot on a Sonoma guest builds it that
   way) has no stock string to anchor on. Its serial-number property is the anchor. */
static void test_identity_by_serial_anchor(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x6161, mac, NULL);
    uint64_t size = 4 << 20, off = 0x1f004; /* neither page nor 16-byte aligned */
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    build_tree_adt();
    uint8_t *name = memmem(adt, apos, "Apple Virtual Machine 1", 22);
    CHECK(name != NULL);
    if (name) { /* the name is already the chosen one */
        memset(name, 0, 24);
        memcpy(name, "iMac", 5);
    }
    memcpy(ram + off, adt, apos);
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(ram, size, 0, NULL, NULL) == 1);
    hv_dt_fixup_poll(); /* no stock name, no boot_args, no FDT magic: serial-number is the anchor */
    CHECK(memmem(ram, size, id.serial, strlen(id.serial)));
    CHECK(!memmem(ram, size, "C02XXXXXXXXX", 12));
    hv_dt_fixup_stop();
    free(ram);
}

static void test_identity_binary_slot(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    static const uint8_t other[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x99, mac, NULL);
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(1);
    a_u32(0);
    a_prop_bytes("system-id", other, 8); /* not sixteen bytes: not a UUID */
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(adt, sizeof adt, 0, NULL, NULL) == 1);
    CHECK(hv_dt_fixup_tree(0, apos) == 1);
    CHECK(memcmp(adt + 44, other, 8) == 0); /* left alone: not a UUID */
}

/* The FDT walk gets the same three properties, by name at any depth. */
static void b_prop_bytes(const char *name, const uint8_t *value, uint32_t size) {
    uint32_t nameoff = strpos, nn = (uint32_t)strlen(name) + 1;
    memcpy(blob + stroff + strpos, name, nn);
    strpos += nn;
    last_len_off = spos + 4;
    put32(blob + spos, 3);
    put32(blob + spos + 4, size);
    put32(blob + spos + 8, nameoff);
    memcpy(blob + spos + 12, value, size);
    memset(blob + spos + 12 + size, 0, ((size + 3) & ~3u) - size);
    spos += 12 + ((size + 3) & ~3u);
}

static void b_vmapple_identity(const char *product_name) {
    static const uint8_t stale[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    b_reset();
    b_begin("");
    b_prop("model", "VirtualMac2,1");
    b_prop("serial-number", "C02XXXXXXXXX");          /* thirteen-byte slot */
    b_prop("mlb-serial-number", "C0212345678901234"); /* eighteen */
    b_prop("model-number", "Z0000000000");            /* twelve */
    b_prop_bytes("system-id", stale, 16);
    b_begin("product");
    b_prop("product-name", product_name);
    b_end();
    b_end();
    b_finish();
}

/* The FDT root model and /product/product-name are the profile's real values, not the stock ones:
   the chosen model must replace them too. */
static void test_fdt_chosen_over_profile(void) {
    b_reset();
    b_begin("");
    b_prop_slot("model", "Mac13,1", 14);
    b_begin("product");
    b_prop_slot("product-name", "Mac Studio", 24);
    b_end();
    b_end();
    b_finish();
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "MacBook Pro 14-inch", "Mac17,13") == 1);
    CHECK(hv_dt_fixup_tree(0, get32(blob + 4)) == 1); /* the tree boot_args would name */
    CHECK(memmem(blob, get32(blob + 4), "Mac17,13", 8));
    CHECK(!memmem(blob, get32(blob + 4), "Mac13,1", 7));
    CHECK(memmem(blob, get32(blob + 4), "MacBook Pro 14-inch", 19));
    CHECK(!memmem(blob, get32(blob + 4), "Mac Studio", 10));
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0); /* a second pass changes nothing */
}

static void test_identity_fdt(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x777, mac, NULL);
    b_vmapple_identity("Apple Virtual Machine 1");
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, NULL, NULL) == 1);
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 4); /* serial, board serial, model number, system-id */
    CHECK(memmem(blob, get32(blob + 4), id.serial, strlen(id.serial)));
    CHECK(memmem(blob, get32(blob + 4), id.mlb, 17));
    CHECK(memmem(blob, get32(blob + 4), id.model_number, 11));
    CHECK(memmem(blob, get32(blob + 4), id.uuid, 16));
    CHECK(!memmem(blob, get32(blob + 4), "C02XXXXXXXXX", 12));
    CHECK(hv_dt_fixup_blob(blob, sizeof blob) == 0); /* held */
}

/* A guest restart tears the machine down while the scan thread may still be reading RAM: stop() has to
   wait for it. The free below is what the restart SIGSEGV was made of, and a second machine has to be
   able to start on a fresh buffer afterwards. */
static void test_stop_waits_for_the_scan_thread(void) {
    uint64_t size = 8 << 20;
    for (int round = 0; round < 2; round++) {
        uint8_t *ram = calloc(1, size);
        CHECK(ram != NULL);
        if (!ram) return;
        CHECK(hv_dt_fixup_start(ram, size, 0, "iPhone 17 Pro", NULL) == 1);
        hv_dt_fixup_run();
        usleep(5000); /* let it enter a pass over the buffer */
        hv_dt_fixup_stop();
        free(ram); /* the thread must no longer read it */
    }
}

/* A tree no boot_args names: macOS 27's installer and recovery stages kept an ADT the boot code did
   not point at, and only the product-name string was found (field log, 2026-12-09). The rest of the
   identity has to go in too, or the guest runs as a different Mac than the previous boot showed. */
static void build_tree_adt(void) {
    static const uint8_t stale[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    apos = 0;
    memset(adt, 0, sizeof adt);
    a_u32(4); /* root: model, serial, board serial, system-id */
    a_u32(3); /* product, chosen, arm-io */
    a_prop("model", "VirtualMac2,1\0", 14);
    a_prop("serial-number", "C02XXXXXXXXX\0", 13);
    a_prop("mlb-serial-number", "C0212345678901234\0", 18);
    a_prop_bytes("system-id", stale, 16);
    a_u32(2);
    a_u32(0);
    a_prop("name", "product\0", 8);
    a_prop("product-name", "Apple Virtual Machine 1\0", 24);
    a_u32(1);
    a_u32(0);
    a_prop("name", "chosen\0", 7);
    a_u32(2);
    a_u32(0);
    a_prop("name", "arm-io\0", 7);
    a_prop("compatible", "arm-io,vmapple1\0", 17);
}

/* The tree's model and product name are the ECID profile's real ones, not the stock strings: the
   chosen model must still replace them. A tree found by serial-number on 2026-12-09 kept Mac13,1 /
   Mac Studio while the picker said Mac17,13, because the walk only replaced the stock values. */
static void test_adt_chosen_over_profile(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x5151, mac, NULL);
    uint64_t size = 4 << 20, off = 0x2f008;
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    build_tree_adt();
    uint8_t *model = memmem(adt, apos, "VirtualMac2,1", 12);
    uint8_t *name = memmem(adt, apos, "Apple Virtual Machine 1", 22);
    CHECK(model && name);
    if (!model || !name) { free(ram); return; }
    memset(model, 0, 14);
    memcpy(model, "Mac13,1", 7);
    memset(name, 0, 24);
    memcpy(name, "Mac Studio", 10);
    memcpy(ram + off, adt, apos);
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(ram, size, 0, "MacBook Pro 14-inch", "Mac17,13") == 1);
    hv_dt_fixup_poll(); /* no stock name: serial-number anchors the tree */
    CHECK(memmem(ram, size, "Mac17,13", 8));
    CHECK(memmem(ram, size, "MacBook Pro 14-inch", 19));
    CHECK(!memmem(ram, size, "Mac13,1", 7));
    CHECK(!memmem(ram, size, "Mac Studio", 10));
    CHECK(memmem(ram, size, id.serial, strlen(id.serial)));
    hv_dt_fixup_stop();
    free(ram);
}

static void test_adt_by_string(void) {
    static const uint8_t mac[6] = {0x02, 0x48, 0x56, 0x4d, 0x00, 0x01};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x3141, mac, NULL);
    uint64_t size = 4 << 20, off = 0x1f004; /* neither page nor 16-byte aligned: only the name finds it */
    uint8_t *ram = calloc(1, size);
    CHECK(ram != NULL);
    if (!ram) return;
    build_tree_adt();
    uint64_t len = apos;
    memcpy(ram + off, adt, len);
    hv_dt_fixup_set_identity(&id);
    CHECK(hv_dt_fixup_start(ram, size, 0, "Mac mini", "Macmini9,1") == 1);
    hv_dt_fixup_poll(); /* no boot_args and no magic: the name anchor has to reach the whole tree */
    CHECK(memmem(ram, size, "Mac mini", 8));
    CHECK(memmem(ram, size, "Macmini9,1", 10));
    CHECK(memmem(ram, size, id.serial, strlen(id.serial)));
    CHECK(memmem(ram, size, id.mlb, strlen(id.mlb)));
    CHECK(memmem(ram, size, id.uuid, 16));
    CHECK(!memmem(ram, size, "C02XXXXXXXXX", 12));
    CHECK(!memmem(ram, size, "C0212345678901234", 17));
    CHECK(!memmem(ram, size, "VirtualMac2,1", 12)); /* the model went in with the rest */
    CHECK(ram[off + len] == 0);                     /* values only: the tree did not grow */
    hv_dt_fixup_stop();
    free(ram);
}

/* Growing a short serial slot updates boot_args.deviceTreeLength (uint32_t at +104). Writing 8 bytes
   used to clobber CommandLine[0..3] at +108 with NULs. Also verifies AMFI bypass stays OFF by default
   and injects amfi_get_out_of_my_way=1 only when explicitly enabled. */
static void test_boot_args_4byte_len_and_amfi_toggle(void) {
    static const uint8_t mac[6] = {0x00, 0x16, 0xcb, 0x11, 0x22, 0x33};
    HvPlatformId id;
    hv_platform_from_ecid(&id, 0x7777, mac, "C07G4123JYVX");
    snprintf(id.board_id, sizeof id.board_id, "%s", "J174AP");
    CHECK(hv_platform_mlb_matches_serial("C07114200GUKXPG1H", "C07G4123JYVX") ||
          !hv_platform_mlb_valid("C07114200GUKXPG1H"));
    /* Find a valid classic C07...KXPG MLB matching 12-char serial by prefix 3. */
    char classic_mlb[18] = "C07114200GUKXPG10";
    static const char alpha[] = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    for (size_t i = 0; i < 34; i++) {
        classic_mlb[16] = alpha[i];
        if (hv_platform_mlb_valid(classic_mlb)) break;
    }
    CHECK(hv_platform_mlb_matches_serial(classic_mlb, "C07G4123JYVX") == 1);
    CHECK(hv_platform_mlb_matches_serial(classic_mlb, "W80G4123JYVX") == 0);
    CHECK(hv_platform_mlb_matches_serial(id.mlb, id.serial) == 1);

    for (int amfi = 0; amfi <= 1; amfi++) {
        uint64_t size = 2 << 20, ba_off = 0x1000, dt_off = 0x20000;
        uint8_t *ram = calloc(1, size);
        CHECK(ram != NULL);
        if (!ram) return;
        apos = 0;
        memset(adt, 0, sizeof adt);
        a_u32(4); /* root: model, compatible, target-sub-type, serial-number (short 8-byte slot!) */
        a_u32(2); /* product, arm-io */
        a_prop("model", "VirtualMac2,1\0", 14);
        a_prop("compatible", "VMA2MACOSAP\0VirtualMac2,1\0AppleVirtualPlatformARM\0", 50);
        a_prop("target-sub-type", "VMA2MACOSAP\0", 12);
        a_prop("serial-number", "C02D5T2M", 8); /* 8 bytes -> must grow for 12-char serial + NUL */
        a_u32(2);
        a_u32(0);
        a_prop("name", "product\0", 8);
        a_prop("product-name", "Apple Virtual Machine 1\0", 24);
        a_u32(1);
        a_u32(0);
        a_prop("name", "arm-io\0", 7);
        uint32_t init_len = (uint32_t)apos;
        memcpy(ram + dt_off, adt, init_len);

        uint16_t rev_ver[2] = {2, 2};
        uint64_t q[14] = {0};
        q[1] = 0xfffffe0007004000ull; /* virtBase */
        q[2] = 0x70000000ull;         /* physBase */
        q[3] = size;                  /* memSize */
        q[12] = q[1] + dt_off;        /* DeviceTreeP */
        q[13] = init_len;             /* deviceTreeLength at +104 */
        memcpy(ram + ba_off, q, sizeof q);
        memcpy(ram + ba_off, rev_ver, sizeof rev_ver);
        memcpy(ram + ba_off + 108, "debug=0x100", 12);

        hv_dt_fixup_set_identity(&id);
        hv_dt_fixup_set_amfi_bypass(amfi);
        CHECK(hv_dt_fixup_start(ram, size, q[2], "Mac mini", "Macmini8,1") == 1);
        hv_dt_fixup_poll();
        hv_dt_fixup_poll(); /* second poll exercises patch_final() growth + length publish */

        uint32_t pub_len = 0;
        memcpy(&pub_len, ram + ba_off + 104, 4);
        CHECK(pub_len > init_len); /* grew for 12-char serial + NUL */
        const char *cmd = (const char *)(ram + ba_off + 108);
        CHECK(strncmp(cmd, "debug=0x100", 11) == 0); /* NEVER clobbered by 8-byte write! */
        if (amfi) CHECK(strstr(cmd, "amfi_get_out_of_my_way=1") != NULL);
        else CHECK(strstr(cmd, "amfi_get_out_of_my_way") == NULL);
        CHECK(memmem(ram + dt_off, pub_len, "J174AP\0Macmini8,1\0", 18) != NULL);
        CHECK(memmem(ram + dt_off, pub_len, "C07G4123JYVX\0", 13) != NULL);
        hv_dt_fixup_stop();
        free(ram);
    }
}

static void test_dtb_header_snapshot(void) {
    b_vmapple("Apple Virtual Machine 1", NULL);
    HvDtbHeader h;
    CHECK(hv_dtb_header(blob, sizeof blob, &h) == 1);
    /* Corrupt live header bytes after taking the snapshot: walk must still stay within h. */
    put32(blob + 4, 0xffffffffu);
    put32(blob + 36, 0xffffffffu);
    CHECK(hv_dt_fixup_start(blob, sizeof blob, 0, "Mac mini", "Macmini8,1") == 1);
    CHECK(hv_dt_fixup_walk(blob, &h) == 2);
    CHECK(memmem(blob, h.total, "Macmini8,1", 10) != NULL);
    CHECK(memmem(blob, h.total, "Mac mini", 8) != NULL);
}

int main(void) {
    test_identity_props();
    test_identity_short_serial();
    test_identity_by_serial_anchor();
    test_identity_binary_slot();
    test_identity_fdt();
    test_fdt_chosen_over_profile();
    test_both();
    test_name_only();
    test_too_long();
    test_other_tree();
    test_garbage();
    test_scan();
    test_oversized_slot();
    test_final_tree();
    test_string_fallback();
    test_string_tree();
    test_adt();
    test_adt_by_string();
    test_adt_chosen_over_profile();
    test_stop_waits_for_the_scan_thread();
    test_boot_args_4byte_len_and_amfi_toggle();
    test_dtb_header_snapshot();
    if (failures) fprintf(stderr, "test_dt_fixup: %d failure%s\n", failures, failures == 1 ? "" : "s");
    else printf("test_dt_fixup: all pass\n");
    return failures ? 1 : 0;
}