// SPDX-License-Identifier: GPL-2.0-only
#include "guard.h"

#include <string.h>

// Each site is the BL to the native open, right before LayeredFS's hook:
//   -14  ldr x19, [x1]          the output slot
//   -10  ldr x0, [x0, #0x10]
//   -0c  cbz x0, ...
//     0  bl native              <- the site: becomes B to its stub
//   +04  b gateway              LayeredFS's hook, over  mov w8, w0
//   +08  ldp x20, x19, [sp, #0x20]
//
// Stub (one cave each):  bl native;  bl check;  b.ne site+4;  b site+8
//
// check leaves w8 = w0 and NE if the hook should run. It reads the opened storage the way LayeredFS does
// (layeredfs/storage_identity.cpp): wrapper vtable, +0x10, +0x50, then the program ID at +0x28. When the open
// failed or the storage isn't a program's, the hook would do nothing, so either answer is right.
//   0 mov w8, w0           4 ldr x10, [x9]       8 b.ne 15            12 cbz x9, 15
//   1 cbnz w0, 15          5 adrp x11, vtable    9 ldr x9, [x9, #16]  13 ldr x9, [x9, #0x28]
//   2 ldr x9, [x19]        6 add x11, x11, lo   10 cbz x9, 15         14 tst x9, #0x00ffffffffff0000
//   3 cbz x9, 15           7 cmp x10, x11       11 ldr x9, [x9, #80]  15 ret
// Cave i holds 3i..3i+2 and a B to the next; the last holds 12..15.

#define PAGE 0x1000u
#define WINDOW 0x40000u   // how far from the sites a cave may be

static const struct {
    uint32_t size;
    uint32_t site[AG_SITES];
    uint32_t vtable;
} PLANS[] = {
    {0x24e000, {0xedb88, 0xedc08, 0xede68}, 0x2b0ce0},   // FS 23.0.1, exFAT
    {0x23e000, {0xddc78, 0xddcf8, 0xddf58}, 0x29ece0},   // FS 23.0.1 without exFAT (never run)
};

static uint32_t b(uint64_t from, uint64_t to) {
    return 0x14000000u | ((uint32_t)((int64_t)(to - from) >> 2) & 0x3ffffffu);
}
static uint32_t bl(uint64_t from, uint64_t to) { return b(from, to) | 0x80000000u; }
static uint32_t imm19(uint32_t op, uint64_t from, uint64_t to) {
    return op | (((uint32_t)((int64_t)(to - from) >> 2) & 0x7ffffu) << 5);
}
static uint64_t target26(uint32_t w, uint64_t at) {
    return at + (uint64_t)((int64_t)((uint64_t)(w & 0x3ffffffu) << 38) >> 36);
}
static uint32_t adrp(uint32_t reg, uint64_t from, uint64_t to) {
    const uint32_t pages = (uint32_t)((int64_t)((to & ~0xfffull) - (from & ~0xfffull)) >> 12);
    return 0x90000000u | reg | (pages & 3) << 29 | (pages >> 2 & 0x7ffffu) << 5;
}

static bool ends_code(uint32_t w) {
    return w == 0xd65f03c0u || w == 0xd65f0fffu || w == 0xd65f0bffu ||   // ret, retab, retaa
           (w & 0xfc000000u) == 0x14000000u;                             // b
}

void ag_init(Ag *ag) {
    memset(ag, 0, sizeof(*ag));
    for (int i = 0; i < AG_SITES; i++) ag->id[i] = -1;
}

// Unused bytes after a function's end, nearest the first site. The text's last page is LayeredFS's. A cave lies in
// one page.
static AgStatus find_caves(Ag *ag, const AgOps *ops, uint64_t size) {
    static uint32_t page[PAGE / 4];
    const uint64_t end = ag->base + size - PAGE, mid = ag->site[0] & ~(uint64_t)(PAGE - 1);
    int got = 0;
    for (uint64_t step = 0; step <= 2 * (WINDOW / PAGE) && got < AG_CAVES; step++) {
        const uint64_t away = (step + 1) / 2 * PAGE;
        if (!(step & 1) && mid < ag->base + away) continue;
        const uint64_t at = step & 1 ? mid + away : mid - away;
        if (at >= end) continue;
        if ((ag->result = ops->read(at, page, sizeof(page)))) return AG_READ_FAILED;
        for (size_t i = 1; i + 4 <= PAGE / 4 && got < AG_CAVES; i++) {
            if (page[i] | page[i + 1] | page[i + 2] | page[i + 3]) continue;
            if (!ends_code(page[i - 1])) continue;
            bool taken = false;
            for (int k = 0; k < ops->navoid && !taken; k++)
                taken = ops->avoid[k] + 16 > at + i * 4 && ops->avoid[k] < at + i * 4 + 16;
            if (taken) continue;
            ag->cave[got++] = at + i * 4;
            i += 3;
        }
    }
    return got == AG_CAVES ? AG_OK : AG_NO_ROOM;
}

static void assemble(Ag *ag, uint64_t vtable) {
    const uint64_t *caves = ag->cave + AG_SITES;
    uint64_t at[16];
    for (int i = 0; i < 16; i++) at[i] = i < 15 ? caves[i / 3] + (uint64_t)(i % 3) * 4 : caves[4] + 12;
    const uint32_t ins[16] = {
        0x2a0003e8u,
        imm19(0x35000000u, at[1], at[15]),
        0xf9400269u,
        imm19(0xb4000009u, at[3], at[15]),
        0xf940012au,
        adrp(11, at[5], vtable),
        0x9100016bu | (uint32_t)(vtable & 0xfff) << 10,
        0xeb0b015fu,
        imm19(0x54000001u, at[8], at[15]),
        0xf9400929u,
        imm19(0xb4000009u, at[10], at[15]),
        0xf9402929u,
        imm19(0xb4000009u, at[12], at[15]),
        0xf9401529u,
        0xf2709d3fu,
        0xd65f03c0u,
    };
    for (int i = 0; i < 16; i++) ag->code[AG_SITES + (i < 15 ? i / 3 : 4)][i < 15 ? i % 3 : 3] = ins[i];
    for (int i = 0; i < AG_CHECK_CAVES - 1; i++) ag->code[AG_SITES + i][3] = b(caves[i] + 12, caves[i + 1]);
    for (int i = 0; i < AG_SITES; i++) {
        const uint64_t c = ag->cave[i], s = ag->site[i];
        ag->code[i][0] = bl(c, target26(ag->original[i], s));
        ag->code[i][1] = bl(c + 4, caves[0]);
        ag->code[i][2] = imm19(0x54000001u, c + 8, s + 4);
        ag->code[i][3] = b(c + 12, s + 8);
        ag->detour[i] = b(s, c);
    }
}

// Sites and caves; writes nothing.
static AgStatus locate(Ag *ag, const AgOps *ops, uint64_t base, uint64_t size) {
    size_t p = 0;
    while (p < sizeof(PLANS) / sizeof(*PLANS) && PLANS[p].size != size) p++;
    if (p == sizeof(PLANS) / sizeof(*PLANS) || (base & (PAGE - 1))) return AG_UNKNOWN_FS;
    ag->base = base;
    for (int i = 0; i < AG_SITES; i++) {
        const uint64_t s = base + PLANS[p].site[i];
        uint32_t w[8], gate[3];   // w[5] is the site
        if ((ag->result = ops->read(s - 0x14, w, sizeof(w)))) return AG_READ_FAILED;
        if (w[0] != 0xf9400033u || w[1] != 0xf9400800u || (w[2] & 0xff00001fu) != 0xb4000000u ||
            (w[5] & 0xfc000000u) != 0x94000000u || w[7] != 0xa9424ff4u)
            return AG_CHANGED;
        const uint64_t gateway = target26(w[6], s + 4);
        if ((w[6] & 0xfc000000u) != 0x14000000u || gateway < base + size - PAGE ||
            gateway > base + size - sizeof(gate))
            return AG_NOT_HOOKED;
        if ((ag->result = ops->read(gateway, gate, sizeof(gate)))) return AG_READ_FAILED;
        if (gate[0] != 0xd50324dfu || gate[1] != 0x58000070u || gate[2] != 0xd61f0200u) return AG_NOT_HOOKED;
        ag->site[i] = s;
        ag->original[i] = w[5];
    }
    const AgStatus st = find_caves(ag, ops, size);
    if (st == AG_OK) assemble(ag, base + PLANS[p].vtable);
    return st;
}

AgStatus ag_off(Ag *ag, const AgOps *ops) {
    AgStatus st = AG_OK;
    for (int i = AG_SITES - 1; i >= 0; i--) {
        if (ag->id[i] < 0) continue;
        const int rc = ops->remove(ag->id[i]);
        if (rc) {
            ag->result = rc;
            st = AG_REMOVE_FAILED;
        } else ag->id[i] = -1;
    }
    return st;
}

AgStatus ag_on(Ag *ag, const AgOps *ops, uint64_t base, uint64_t size) {
    static const uint32_t zero[4];
    if (ag_installed(ag) == AG_SITES) return AG_OK;
    ag->result = 0;
    if (!ag->caves_in) {
        const AgStatus st = locate(ag, ops, base, size);
        if (st != AG_OK) return st;
        // The caves stay for good: a FS thread may be inside one long after the sites are off. A failure leaves
        // the ones before it, which nothing reaches; another try finds new ones.
        for (int i = 0; i < AG_CAVES; i++) {
            int id = -1;
            uint32_t now[4];
            if ((ag->result = ops->install(ag->cave[i], zero, ag->code[i], 16, true, &id))) return AG_INSTALL_FAILED;
            if ((ag->result = ops->read(ag->cave[i], now, sizeof(now)))) return AG_READ_FAILED;
            if (memcmp(now, ag->code[i], sizeof(now))) return AG_INSTALL_FAILED;
        }
        ag->caves_in = true;
    }
    for (int i = 0; i < AG_SITES; i++) {
        if (ag->id[i] >= 0) continue;
        const int rc = ops->install(ag->site[i], &ag->original[i], &ag->detour[i], 4, false, &ag->id[i]);
        if (rc) {
            ag_off(ag, ops);
            ag->result = rc;
            return AG_INSTALL_FAILED;
        }
    }
    return AG_OK;
}

int ag_installed(const Ag *ag) {
    int n = 0;
    for (int i = 0; i < AG_SITES; i++) n += ag->id[i] >= 0;
    return n;
}

const char *ag_name(AgStatus status) {
    static const char *const names[] = {"ok", "unknown FS version", "kaiHEN's hooks not found", "FS's code differs",
                                        "no room", "reading FS failed", "patching FS failed", "unpatching FS failed"};
    return (unsigned)status < sizeof(names) / sizeof(*names) ? names[status] : "?";
}
