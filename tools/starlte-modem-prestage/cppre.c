/* SPDX-License-Identifier: MIT-0
 * cppre.c - the S9 modem's pre-stage: runs in the S-Boot loader (xnuloader/sboot copy) BEFORE the HakiOS UEFI, where the
 * secure world accepts the CP image (answer 0 here, 0x82001010 behind UEFI + Carbon).
 * Same steps and order as the 16.5 driver's load_and_check (cp_order=0):
 *   CP memory wiped, power domain on (cp_init), SSS clock on, SMC 0x82000700 mode 2, BOOT/MAIN/VSS copied from RADIO
 *   (read only), NV = EFS's /nv_data.bin read READ-ONLY (hakios.ext4ro.h) into the NV place, SSS clock on, the check,
 *   SSS clock off. The CP is NOT started (AP2CP_CFG untouched): XNU's driver does that, told by cp_pre=1.
 * Then the 16.5 BOOT kernel slot appended to this loader (BootShim + UEFI FD + XNUP, payload landing moved off the modem's
 * memory) is entered exactly as S-Boot would enter it. The result goes to XNU by rewriting the placeholder "cp_pre=0" in
 * the XNUP command line (same length): 1 accepted, 2 refused, 3 RADIO, 4 power-on, 5 copy CRC, 6 EFS/NV.
 * Never: a write to any partition, NV/IMEI logged, the CP released. Logged to the pmsg ring (TWRP: pmsg-ramoops-0).
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "fbtext.h"
#include "hw.h"
#include "ufs.h"

void star_pmsg(const char *s);   /* xnu_boot.c */
extern char _image_end[];

/* ---- what hakios.ext4ro.h needs (freestanding) ---- */
#define ENOENT 2
#define EIO 5
#define EINVAL 22
#define ENOSPC 28
#define EFBIG 27
#define ENOTDIR 20
#define EISDIR 21
#define ELOOP 62
#define ENAMETOOLONG 63
#define ENOTSUP 45
static void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *dd = d; const uint8_t *ss = s;
    while (n--) *dd++ = *ss++;
    return d;
}
static int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (; n; --n, ++x, ++y)
        if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}
static void bzero(void *p, size_t n) { uint8_t *d = p; while (n--) *d++ = 0; }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "hakios.ext4ro.h"
#pragma GCC diagnostic pop

#define CPP_MEM       0xF0000000UL
#define CPP_MEM_SIZE  0x09200000UL
#define CPP_STAGE     0x8c000000UL
#define CPP_STAGE_END 0x91000000UL
#define CPP_PMU       0x14060000UL
#define CPP_GICD      0x10100000UL
#define SMC_CP        0x82000700UL
#define SMC_SSS_CLK   0x82001011UL

struct cpp_toc { char name[12]; uint32_t offset, address, size, crc, number; };
struct smc4 { uint64_t x0, x1, x2, x3; };

static unsigned row = 3;

static void say(const char *s) { star_pmsg(s); }
static void say_hex(const char *label, uint64_t v)
{
    char b[20];
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 16; ++i)
        b[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    b[18] = 0;
    say(label); say(b); say("\n");
}

static struct smc4 smc_full(uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3)
{
    register uint64_t x0 __asm__("x0") = fid;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
                     "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                     "memory");
    struct smc4 r = { x0, x1, x2, x3 };
    return r;
}

static void say_smc(const char *what, struct smc4 r)
{
    say("CPPRE: "); say(what); say("\n");
    say_hex("CPPRE:   x0 ", r.x0);
    say_hex("CPPRE:   x1 ", r.x1);
}

static uint32_t rd(uintptr_t a) { return *(volatile uint32_t *)a; }

static uint32_t crc32(uintptr_t p, uint32_t n)
{
    static const uint32_t nib[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    uint32_t c = 0xffffffffU;
    for (uint32_t i = 0; i < n; ++i) {
        c ^= *(volatile uint8_t *)(p + i);
        c = nib[c & 15] ^ (c >> 4);
        c = nib[c & 15] ^ (c >> 4);
    }
    return ~c;
}

static void copy(uintptr_t dst, uintptr_t src, uint64_t n)
{
    uint64_t i = 0;
    if (((dst | src) & 7) == 0)
        for (; i + 8 <= n; i += 8)
            *(volatile uint64_t *)(dst + i) = *(volatile uint64_t *)(src + i);
    for (; i < n; ++i)
        *(volatile uint8_t *)(dst + i) = *(volatile uint8_t *)(src + i);
}

static void zero(uintptr_t dst, uint64_t n)
{
    for (uint64_t i = 0; i < n; i += 8)
        *(volatile uint64_t *)(dst + i) = 0;
}

static int name_is(const struct cpp_toc *e, const char *n)
{
    for (unsigned i = 0; i < 12; ++i) {
        if (e->name[i] != n[i]) return 0;
        if (!n[i]) return 1;
    }
    return 0;
}

static int secure_read(uint32_t which, uint32_t *v)
{
    uint32_t lo = (uint32_t)smc_full(SMC_CP, 3, 0, which).x0;
    if (lo & 0xffff) return 0;
    uint32_t hi = (uint32_t)smc_full(SMC_CP, 3, 1, which).x0;
    if (hi & 0xffff) return 0;
    *v = (hi & 0xffff0000U) | (lo >> 16);
    return 1;
}

static int secure_set(uint32_t which, uint32_t set)
{
    uint32_t before = 0, after = 0;
    if (!secure_read(which, &before)) return 0;
    uint32_t ans = (uint32_t)smc_full(SMC_CP, 4, before | set, which).x0;
    (void)secure_read(which, &after);
    say_hex(which ? "CPPRE: CP_CTRL_NS now " : "CPPRE: CP_CTRL_S now ", after);
    return ans == 0;
}

/* EFS, read only, through the loader's UFS (4 KiB blocks into UFS_BUF) */
static uint64_t efs_first, efs_last;
static int efs_read(void *ctx, uint64_t off, void *dst, uint32_t len)
{
    (void)ctx;
    uint8_t *d = dst;
    while (len) {
        uint64_t lba = efs_first + off / 4096;
        uint32_t in = (uint32_t)(off % 4096);
        uint32_t want = (in + len + 4095) / 4096;
        if (want > 64) want = 64;
        if (lba + want - 1 > efs_last) return EIO;
        if (ufs_read(lba, want)) return EIO;
        uint32_t n = want * 4096 - in;
        if (n > len) n = len;
        copy((uintptr_t)d, UFS_BUF + in, n);
        d += n; off += n; len -= n;
    }
    return 0;
}
static uint8_t efs_blk[65536] __attribute__((aligned(16)));
static uint8_t efs_blk2[65536] __attribute__((aligned(16)));

/* the result into the appended XNUP command line: "cp_pre=0" -> "cp_pre=<code>" */
static void mark(uintptr_t xnup, char code)
{
    uint32_t size = rd(xnup + 4);
    static const char pat[] = "cp_pre=0";
    for (uintptr_t p = xnup + 8; p + 8 < xnup + 8 + size; ++p) {
        unsigned k = 0;
        while (k < 8 && *(volatile char *)(p + k) == pat[k]) ++k;
        if (k == 8) {
            *(volatile char *)(p + 7) = code;
            say("CPPRE: marked cp_pre="); char s[3] = { code, '\n', 0 }; say(s);
            return;
        }
    }
    say("CPPRE: NO cp_pre=0 placeholder in the command line\n");
}

static char run(void)
{
    star_fb_text(row++, "MODEM: PREPARING");
    uint64_t first = 0, last = 0;
    if (gpt_load() < 0 || !gpt_find("RADIO", &first, &last) || ufs_read_to(first, 1, CPP_STAGE)) {
        say("CPPRE: RADIO not readable\n");
        return '3';
    }
    struct cpp_toc toc[16];
    const struct cpp_toc *boot = 0, *mainp = 0, *vss = 0, *nv = 0;
    for (unsigned i = 0; i < 16; ++i) {
        copy((uintptr_t)&toc[i], CPP_STAGE + 32 * i, 32);
        if (!toc[i].name[0]) break;
        toc[i].name[11] = 0;
        if (name_is(&toc[i], "BOOT")) boot = &toc[i];
        if (name_is(&toc[i], "MAIN")) mainp = &toc[i];
        if (name_is(&toc[i], "VSS")) vss = &toc[i];
        if (name_is(&toc[i], "NV")) nv = &toc[i];
    }
    if (!boot || !mainp || !nv || boot->address != 0x40000000U || mainp->address <= boot->address ||
        boot->size > mainp->address - boot->address || nv->address < (uint64_t)mainp->address + mainp->size ||
        (uint64_t)nv->address - boot->address + nv->size > 0x08000000U || boot->size < 0xb0) {
        say("CPPRE: RADIO's table is not the known one\n");
        return '3';
    }
    uint64_t need = (uint64_t)mainp->offset + mainp->size;
    if ((uint64_t)boot->offset + boot->size > need) need = (uint64_t)boot->offset + boot->size;
    if (vss && (uint64_t)vss->offset + vss->size > need) need = (uint64_t)vss->offset + vss->size;
    uint64_t blocks = (need + 4095) / 4096;
    if (CPP_STAGE + blocks * 4096 > CPP_STAGE_END || first + blocks - 1 > last || ufs_read_to(first, blocks, CPP_STAGE)) {
        say("CPPRE: RADIO image not readable\n");
        return '3';
    }
    uint32_t tag = rd(CPP_STAGE + boot->offset + 0xa0), cnt = rd(CPP_STAGE + boot->offset + 0xa0 + 12);
    uint64_t mode = ((tag & 0xffffff00U) == 0x4d454d00U && cnt >= 1 && cnt <= 5) ? CPP_MEM : 0;

    /* EFS's nv_data.bin, READ-ONLY, before anything is changed */
    if (gpt_find("EFS", &efs_first, &efs_last) != 1) {
        say("CPPRE: no EFS partition\n");
        return '6';
    }
    struct ext4ro fs = { .read = efs_read, .ctx = 0 };
    if (ext4ro_open(&fs) != 0 || fs.block_size > sizeof(efs_blk)) {
        say("CPPRE: EFS not an ext4 the reader knows\n");
        return '6';
    }
    fs.blk = efs_blk;
    fs.blk2 = efs_blk2;
    /* read into the stage area after the RADIO image first (so a failure leaves the CP's memory alone) */
    uintptr_t nvbuf = (CPP_STAGE + blocks * 4096 + 4095) & ~4095UL;
    uint64_t got = 0;
    /* the rounded length: the copy is erased in whole 8-byte words below, so that is what must fit */
    if (nvbuf + ((nv->size + 7) & ~7UL) > CPP_STAGE_END || ext4ro_read_file(&fs, "/nv_data.bin", (uint8_t *)nvbuf, nv->size, &got) != 0 ||
        got != nv->size) {
        say("CPPRE: EFS's /nv_data.bin not read\n");
        return '6';
    }
    say("CPPRE: NV read from EFS (read only)\n");

    /* the CP's memory wiped, the CP still cold */
    zero(CPP_MEM, CPP_MEM_SIZE);
    __asm__ volatile("dsb sy" ::: "memory");
    if ((rd(CPP_PMU + 0x504) & 7) == 0) {
        if (!secure_set(1, 1U << 1) || !secure_set(0, 1U << 3)) {
            say("CPPRE: CP power-on refused\n");
            return '4';
        }
        hw_wait_ms(2);
        for (unsigned i = 0; i < 500 && (rd(CPP_PMU + 0x504) & 7) != 5; ++i) hw_wait_ms(1);
        for (unsigned i = 0; i < 500 && !(rd(CPP_GICD + 0x1238) & (1U << 28)); ++i) hw_wait_ms(1);
    }
    say_hex("CPPRE: RESET_SEQ ", rd(CPP_PMU + 0x504));
    (void)smc_full(SMC_SSS_CLK, 0, 0, 0);
    say_smc("mode 2", smc_full(SMC_CP, 2, 0, 0));

    copy(CPP_MEM, CPP_STAGE + boot->offset, boot->size);
    copy(CPP_MEM + (mainp->address - boot->address), CPP_STAGE + mainp->offset, mainp->size);
    if (vss && vss->address > boot->address && (uint64_t)vss->address - boot->address + vss->size <= CPP_MEM_SIZE)
        copy(CPP_MEM + (vss->address - boot->address), CPP_STAGE + vss->offset, vss->size);
    copy(CPP_MEM + (nv->address - boot->address), nvbuf, nv->size);
    zero(nvbuf, (nv->size + 7) & ~7U);
    __asm__ volatile("dsb sy" ::: "memory");
    if (crc32(CPP_MEM, boot->size) != boot->crc ||
        crc32(CPP_MEM + (mainp->address - boot->address), mainp->size) != mainp->crc) {
        say("CPPRE: copy CRC mismatch\n");
        return '5';
    }
    say("CPPRE: BOOT, MAIN, VSS, NV in place; BOOT and MAIN CRC as in RADIO's table\n");
    (void)smc_full(SMC_SSS_CLK, 0, 0, 0);
    struct smc4 chk = smc_full(SMC_CP, mode, boot->size, mainp->size);
    (void)smc_full(SMC_SSS_CLK, 1, 0, 0);
    say_smc("THE CHECK", chk);
    if ((uint32_t)chk.x0 != 0) {
        star_fb_text(row++, "MODEM: CHECK REFUSED");
        return '2';
    }
    star_fb_text(row++, "MODEM: CHECK PASSED");
    return '1';
}

/* returns the address to enter (the appended kernel slot), or 0: no slot appended, the loader goes on as usual */
uintptr_t cp_pre_stage(uint64_t el)
{
    uintptr_t slot = ((uintptr_t)_image_end + 4095) & ~4095UL;
    if (*(volatile uint32_t *)(slot + 56) != 0x644d5241U ||
        *(volatile uint32_t *)(slot + 0xb0 + 0x200000) != 0x50554e58U) {   /* "ARMd" shim, "XNUP" after shim + FD */
        say("CPPRE: no kernel slot appended\n");
        return 0;
    }
    say("CPPRE: begin\n");
    say_hex("CPPRE: CurrentEL ", el);
    char code = run();
    mark(slot + 0xb0 + 0x200000, code);
    say("CPPRE: entering the UEFI's boot shim\n");
    return slot;
}
