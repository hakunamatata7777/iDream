#include "legacy_vmm.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "machine.h"
#include "mmu.h"

/* Account compatibility, from liukaixiang817/Henge's codex/icloud-macos15-26-27 (7fbc865). XNU's
   `vmm-present` sysctl handler computes "is this a virtual machine" once per call, in the guarded
   CSET at the end of its shape taken from the kernel's own hw.optional.hv. Apple's account,
   activation and cloud daemons read it and take the virtual-machine path; every other caller reads
   it too and must keep the true answer, so the replacement is made only for the process names in
   legacy_vmm_policy.c, inside this one instruction.

   Two facts come from the guest itself, not from a table of kernels, so the answer survives a macOS
   update: the handler is recognised by its 26-instruction shape and by the "vmm-present" string its
   own ADRP/ADD pair names, and the caller by the process name fields found in its proc_t (the offset
   of those fields moves between releases, so it is scanned for once and remembered).

   Nothing is patched on disk, in the kernel's files, in SIP, in the boot policy or in any Apple
   private flag: the guest's memory is not written either. The translator emits a helper at that one
   instruction, and the helper puts back the instruction's own result or the policy's 0. */

static int read_virtual(HvCpu *c, uint64_t va, void *out, size_t n, int el) {
    for (size_t i = 0; i < n;) {
        HvWalk w;
        hv_mmu_walk(c, va + i, HV_ACC_READ, el, &w);
        if (w.fsc) return 0;
        size_t part = 0x4000 - ((va + i) & 0x3fff);
        if (part > n - i) part = n - i;
        const void *p = hv_phys_ptr(c->m, w.pa, part);
        if (!p) return 0;
        memcpy((uint8_t *)out + i, p, part);
        i += part;
    }
    return 1;
}

static int read_kernel(HvCpu *c, uint64_t va, void *out, size_t n) {
    return va >> 40 == 0xfffffe && read_virtual(c, va, out, n, 1);
}

/* As much of a kernel buffer as its pages allow: the end of a proc_t may sit in a page that is not
   mapped for reading, and the part before it is still worth having. */
static size_t read_kernel_up_to(HvCpu *c, uint64_t va, void *out, size_t n) {
    size_t i = 0;
    while (i < n) {
        size_t part = 0x4000 - ((va + i) & 0x3fff);
        if (part > n - i) part = n - i;
        if (!read_kernel(c, va + i, (uint8_t *)out + i, part)) break;
        i += part;
    }
    return i;
}

/* One line per process the policy answers for, so a field log shows what it reached. */
static pthread_mutex_t scope_lock = PTHREAD_MUTEX_INITIALIZER;
static char scope_names[128][33];
static unsigned scope_count;

static void log_scope(const char *caller, unsigned result) {
    pthread_mutex_lock(&scope_lock);
    unsigned i = 0;
    for (; i < scope_count; i++)
        if (!strcmp(caller, scope_names[i])) break;
    if (i == scope_count && i < sizeof scope_names / sizeof *scope_names) {
        memcpy(scope_names[scope_count++], caller, strlen(caller) + 1);
        fprintf(stderr, "hengevm: account compatibility: %s reads VMM=%u\n", caller, result);
    }
    pthread_mutex_unlock(&scope_lock);
}

/* The instruction: CSET w8, ne after CMP w8, #0. Every other register, flag, memory and SYSCTL_OUT
   effect stays as it was, including callers the policy does not route. */
static void legacy_apply(HvCpu *c) {
    unsigned result = (c->nzcv & (1u << 30)) == 0;
    uint64_t proc = 0;
    size_t comm = __atomic_load_n(&c->m->compat_proc_comm, __ATOMIC_ACQUIRE);
    if (c->el != 1 || !read_kernel(c, c->x[19], &proc, sizeof proc) || !proc) {
        c->x[8] = result;
        return;
    }
    uint8_t fields[HV_LEGACY_PROC_SCAN];
    size_t want = comm && comm + 17 + 33 <= sizeof fields ? comm + 17 + 33 : sizeof fields;
    size_t got = read_kernel_up_to(c, proc, fields, want);
    if (comm) {
        /* The offset is known: one pair check answers for this caller. */
        const char *name = NULL;
        if (hv_legacy_vmm_process_at(fields, got, comm, &name)) result = 0;
        char caller[33];
        if (hv_legacy_vmm_process_name_at(fields, got, comm, caller)) log_scope(caller, result);
    } else {
        /* First routed caller since this machine started: find the name fields in its own proc_t
           and keep the offset for every later call. */
        size_t found = hv_legacy_vmm_find_offset(fields, got);
        if (found) {
            __atomic_store_n(&c->m->compat_proc_comm, found, __ATOMIC_RELEASE);
            result = 0;
            char caller[33];
            if (hv_legacy_vmm_process_name_at(fields, got, found, caller)) log_scope(caller, result);
        }
    }
    c->x[8] = result;
}

/* The address an ADRP/ADD pair at `at` builds, resolved only if it names the vmm-present key. */
static int names_vmm_present(HvCpu *c, const uint8_t *code, size_t at, uint64_t base) {
    uint32_t adrp, add;
    memcpy(&adrp, code + at, 4);
    memcpy(&add, code + at + 4, 4);
    if ((adrp & 0x9f00001f) != 0x90000000 || (add & 0xffc003ff) != 0x91000000) return 0;
    int64_t imm = ((adrp >> 5 & 0x7ffff) << 2) | (adrp >> 29 & 3);
    if (imm & (1 << 20)) imm -= 1 << 21;
    uint64_t key = ((base + at) & ~0xfffull) + imm * 4096 + (add >> 10 & 0xfff);
    char text[12];
    return read_kernel(c, key, text, sizeof text) && !memcmp(text, "vmm-present", 12);
}

/* A later kernel may reshape the handler around the answer. Two facts still name it: the answer
   instruction follows CMP w8, #0, and an ADRP/ADD pair in the same window builds the vmm-present
   key. Used only when the exact shape above does not match, so a reshaped release keeps the hook. */
static int relaxed_handler(HvCpu *c, uint64_t va) {
    uint8_t code[104];
    if (!read_kernel(c, va, code, sizeof code)) return 0;
    uint32_t before;
    memcpy(&before, code + 52, 4);
    if (before != 0x7100011f) return 0; /* CMP w8, #0 */
    for (size_t at = 0; at + 8 <= 56; at += 4)
        if (names_vmm_present(c, code, at, va)) return 1;
    return 0;
}

int hv_legacy_vmm_handle(HvCpu *cpu, uint64_t pc) {
    if (!cpu || cpu->el != 1) return 0;
    HvMachine *m = cpu->m;
    /* One handler per boot: once it is found, no other CSET is it, and every re-translation of the
       same site is answered without touching guest memory again. */
    uint64_t known = __atomic_load_n(&m->compat_pc, __ATOMIC_ACQUIRE);
    if (known) return known == pc;
    if (pc >> 40 != 0xfffffe || pc < 56) return 0;
    uint64_t va = pc - 56;
    uint8_t code[104];
    int strict = read_kernel(cpu, va, code, sizeof code) && hv_legacy_vmm_match(code, sizeof code) &&
                 names_vmm_present(cpu, code, 28, va);
    if (!strict && !relaxed_handler(cpu, va)) return 0;
    if (__atomic_exchange_n(&m->compat_pc, pc, __ATOMIC_ACQ_REL) != pc)
        fprintf(stderr, "hengevm: account compatibility: the verified VMM answer is in use (handler at %llx)\n",
                (unsigned long long)pc);
    return 1;
}

void hv_legacy_vmm_configure(HvMachine *m) {
    if (!m) return;
    scope_count = 0;
    __atomic_store_n(&m->compat_pc, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&m->compat_proc_comm, 0, __ATOMIC_RELEASE);
    m->compat_match = hv_legacy_vmm_handle;
    m->compat_apply = legacy_apply;
}
