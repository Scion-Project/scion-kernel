// SPDX-License-Identifier: MIT-0
/*
 * tools/camera-seq: the model the driver runs against. Not the hardware: just enough that the driver's paths run, and
 * deterministic, so that two builds of the driver given the same scenario see the same answers.
 *
 *   registers  memory (a read gives the last value written), but for the few the driver waits on: a power domain's STATUS
 *              follows its CONFIGURATION, a PLL/mux "busy" bit reads clear, the WDMA's interrupt source says a frame
 *              start and a frame end every so many reads while the sensor streams
 *   I2C        the S2MPB02 (0x59) and S2MPB03 (0x56): 8-bit registers, IDs 0x0B and 0x0C; the front sensor (0x35, S5K3H1)
 *              and the rear one (0x10, S5K2L3, model 0x20C3): 16-bit register addresses, the frame count (0x0005) 0xFF
 *              until mode_select (0x0100) is 1, then counting; the lens motors (0x0C) 8-bit; the module EEPROM (0x51)
 *              16-bit addresses, a fixed pattern; the OIS (0x24) 16-bit; anything else does not answer (0x400, as the
 *              HSI2C's no-device bit)
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

/* ---- registers ---- */

#define PMU_ISPPRE_CONFIG       0x14064048ULL
#define PMU_ISPPRE_STATUS       0x1406404CULL
#define PMU_DPU_STATUS          0x14064024ULL

static bool streaming;          /* a sensor's mode_select is 1 */
static uint32_t wdma_reads;

uint32_t
seq_model_reset(uint64_t pa)
{
	if (pa == PMU_DPU_STATUS) {
		return 0xF;             /* the display's domain is on */
	}
	return 0;
}

/*
 * A CSIS's WDMA (CSIS0-3's VC0 at 0x162B0000-0x162E0000): DMA_CTRL +0x0 (bit 0 on), ACT_CTRL +0x30 (bit 0 on, [4:2] the
 * frame pointer), the DMA common at +0x400: INT_SRC +0x408 (write one to clear; frame start bit 4, frame end bit 8, abort
 * done bit 16), CMN_CTRL +0x414 (bit 0 abort request). While a sensor streams and the WDMA is on, every eighth read of
 * INT_SRC brings a frame start, every sixteenth a frame end (and the frame pointer moves on).
 */
struct wdma {
	uint32_t pending, reads, ptr;
};
static struct wdma wdmas[4];

static struct wdma *
wdma_of(uint64_t pa, uint32_t *off)
{
	if (pa < 0x162B0000ULL || pa >= 0x162F0000ULL) {
		return NULL;
	}
	*off = (uint32_t)(pa & 0xFFFF);
	return &wdmas[(pa - 0x162B0000ULL) >> 16];
}

/* frames flow while the WDMA is on and a sensor streams, or the CSIS's test pattern is on (its CSIS's CMN_CTRL bit 0 and the
 * pattern's own register are not modelled: the WDMA on is enough once the driver asked for one) */
static bool
flowing(uint64_t wdma)
{
	return (seq_shadow(wdma) & 1u) != 0;
}

/*
 * A frame into the ring where the WDMA's address for the current frame pointer says: RAW10 in 16 bits, width from DMA_RESOL
 * [13:0], 4:3, pixels (3x + 5y + 7n) & 0x3FF for the n-th frame. Only inside the memory the driver mapped as its buffer.
 */
static uint32_t frames_written;

static void
frame_write(uint64_t wdma, struct wdma *w)
{
	uint64_t addr = seq_shadow(wdma + 0x10 + 4 * w->ptr), base = seq_ring_pa();
	uint32_t width = seq_shadow(wdma + 0x40) & 0x3fff, height = width * 3 / 4;
	uint16_t *px;

	frames_written++;
	if (!seq_ring() || width == 0 || addr < base || addr + (uint64_t)width * height * 2 > base + seq_ring_size()) {
		return;
	}
	px = (uint16_t *)((uintptr_t)seq_ring() + (addr - base));
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			px[(uint64_t)y * width + x] = (uint16_t)((3 * x + 5 * y + 7 * frames_written) & 0x3ff);
		}
	}
}

static bool
is_csis_cmn_ctrl(uint64_t pa)
{
	return pa >= 0x16230000ULL && pa < 0x16270000ULL && (pa & 0xFFFF) == 0x4;
}

uint32_t
seq_model_read(uint64_t pa, uint32_t shadow)
{
	uint32_t off;
	struct wdma *w = wdma_of(pa, &off);

	if (pa == PMU_ISPPRE_STATUS) {
		return seq_shadow(PMU_ISPPRE_CONFIG) & 0xF;
	}
	if (w && off == 0x30) {
		return (seq_shadow(pa - 0x30) & 1u) | (w->ptr << 2);
	}
	if (w && off == 0x408) {
		if (flowing(pa - 0x408)) {
			w->reads++;
			if (w->reads % 16 == 8) {
				w->pending |= 1u << 4;
			} else if (w->reads % 16 == 0) {
				w->pending |= 1u << 8;
				frame_write(pa - 0x408, w);
				w->ptr = (w->ptr + 1) & 7;
			}
		}
		return w->pending;
	}
	return shadow;
}

void
seq_model_write(uint64_t pa, uint32_t v)
{
	uint32_t off;
	struct wdma *w = wdma_of(pa, &off);

	if (w && off == 0x408) {
		w->pending &= ~v;
		return;
	}
	if (w && off == 0x414 && (v & 1u)) {
		w->pending |= 1u << 16;
	}
	if (is_csis_cmn_ctrl(pa)) {
		v &= ~(1u << 1);        /* the software reset is done at once */
	}
	seq_store(pa, v);
}

/* ---- I2C ---- */

struct dev {
	const char *bus;
	uint8_t addr;
	uint8_t wide;           /* register addresses of two bytes */
	bool sensor;
	uint16_t at;
	uint8_t regs[65536];
};

static struct dev devs[] = {
	{ "cam-s2mpb02", 0x59, 0, false, 0, { 0 } },
	{ "cam-s2mpb03", 0x56, 0, false, 0, { 0 } },
	{ "cam-3h1", 0x35, 1, true, 0, { 0 } },
	{ "cam-2l3", 0x10, 1, true, 0, { 0 } },
	{ "cam-lens", 0x0C, 0, false, 0, { 0 } },
	{ "cam-lens", 0x51, 1, false, 0, { 0 } },
	{ "cam-rear-lens", 0x0C, 0, false, 0, { 0 } },
	{ "cam-rear-lens", 0x24, 1, false, 0, { 0 } },
	{ "cam-rear-lens", 0x51, 1, false, 0, { 0 } },
};
static bool devs_ready;

static void
devs_init(void)
{
	devs[0].regs[0] = 0x0B;
	devs[1].regs[0] = 0x0C;
	devs[2].regs[0] = 0x31;
	devs[2].regs[1] = 0x08;
	devs[2].regs[2] = 0xA0;
	devs[2].regs[5] = 0xFF;
	devs[3].regs[0] = 0x20;
	devs[3].regs[1] = 0xC3;
	devs[3].regs[2] = 0xA0;
	devs[3].regs[5] = 0xFF;
	for (unsigned d = 0; d < sizeof(devs) / sizeof(devs[0]); d++) {
		if (devs[d].addr == 0x0C) {     /* the AK737x's product: the AK7372 in front, the AK7374 behind */
			devs[d].regs[3] = strcmp(devs[d].bus, "cam-lens") == 0 ? 0x0C : 0x0E;
		}
		if (devs[d].addr == 0x51) {
			for (unsigned i = 0; i < 65536; i++) {
				devs[d].regs[i] = (uint8_t)(i * 7 + 3);
			}
		}
	}
	devs_ready = true;
}

/* devices that do not answer in this scenario: seq_absent=BUS@ADDR[,BUS@ADDR...] among its boot-args (cam-3h1@35) */
static char absent[256];

void
seq_set_absent(const char *list)
{
	snprintf(absent, sizeof(absent), ",%s,", list);
}

static struct dev *
dev_of(const char *bus, uint8_t addr)
{
	char key[64];

	if (!devs_ready) {
		devs_init();
	}
	snprintf(key, sizeof(key), ",%s@%x,", bus, addr);
	if (absent[0] && strstr(absent, key)) {
		return NULL;
	}
	for (unsigned d = 0; d < sizeof(devs) / sizeof(devs[0]); d++) {
		if (devs[d].addr == addr && strcmp(devs[d].bus, bus) == 0) {
			return &devs[d];
		}
	}
	return NULL;
}

uint32_t
seq_i2c_read(const char *bus, uint8_t addr, uint8_t *buf, uint32_t len)
{
	struct dev *d = dev_of(bus, addr);

	if (!d) {
		memset(buf, 0, len);
		return 0x400;
	}
	for (uint32_t i = 0; i < len; i++) {
		if (d->sensor && d->at == 0x0005 && d->regs[0x0100] == 1) {
			d->regs[0x0005] = (uint8_t)(d->regs[0x0005] + 1 == 0xFF ? 0 : d->regs[0x0005] + 1);
		}
		buf[i] = d->regs[d->at];
		d->at = (uint16_t)(d->at + 1);
	}
	return 0;
}

uint32_t
seq_i2c_write(const char *bus, uint8_t addr, const uint8_t *buf, uint32_t len)
{
	struct dev *d = dev_of(bus, addr);
	uint32_t i = 0;

	if (!d) {
		return 0x400;
	}
	if (len == 0) {
		return 0;
	}
	if (d->wide) {
		if (len < 2) {
			return 0;
		}
		d->at = (uint16_t)(buf[0] << 8 | buf[1]);
		i = 2;
	} else {
		d->at = buf[0];
		i = 1;
	}
	for (; i < len; i++) {
		d->regs[d->at] = buf[i];
		if (d->sensor && d->at == 0x0100) {
			streaming = buf[i] == 1;
			d->regs[0x0005] = streaming ? 0 : 0xFF;
		}
		d->at = (uint16_t)(d->at + 1);
	}
	return 0;
}
