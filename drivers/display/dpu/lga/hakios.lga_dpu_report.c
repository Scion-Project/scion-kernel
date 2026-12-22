/* SPDX-License-Identifier: MIT-0 */
/*
 * lga_fb_dump=1: what the Pixel 10's boot loader left in the display controller, said once at start. Every layer of
 * both front ends that is on: where its buffer is, its row length and size, its pixel layout (and the masks a processor
 * would draw with, when it is a layout a processor can draw), and the SMMU stream it reads memory as. With the SMMU on, a
 * layer's address is the SMMU's and that stream's table entry would have to be read to find the memory: said so.
 *
 * Reads only, but for the two read selectors, which are set for each layer's read and put back (hakios.dc9x00.h:
 * dc9x00_layer_read). Not run on a phone.
 */

#include <stdint.h>
#include <sys/hakios.log.h>
#include "hakios.lga_dpu_internal.h"

static void
report_layer(const struct dc9x00 *dc, uint32_t layer, const struct lga_dpu_smmu *smmu)
{
	const char *engine = layer < 8u ? "FE0" : "FE1";
	uint32_t sid = lga_fb_layer_sid(layer), red = 0, green = 0, blue = 0, alpha = 0;
	struct lga_fb_layer_raw raw;
	struct lga_fb_layer_info info;
	bool drawable;

	if (!dc9x00_layer_read(dc, layer, &raw) || (raw.config & LGA_DPU_LAYER_ENABLE) == 0) {
		return;
	}
	if (!lga_fb_layer_decode(&raw, &info)) {
		say("lga_fb_dump: %s layer%u SID=%u invalid registers addr=%x:%x stride=%x size=%x config=%x\n", engine, layer, sid,
		    raw.address_high, raw.address_low, raw.stride, raw.size, raw.config);
		return;
	}
	drawable = lga_fb_layer_masks(&info, &red, &green, &blue, &alpha);
	say("lga_fb_dump: %s layer%u SID=%u addr=%llx stride=%u size=%ux%u format=%u swizzle=%u tile=%u rotation=%u linear=%u "
	    "cpu_layout32=%u\n", engine, layer, sid, info.address, info.stride_bytes, info.width, info.height, info.format,
	    info.swizzle, info.tile_mode, info.rotation, info.linear, drawable);
	if (drawable) {
		say("lga_fb_dump: %s layer%u CPU channel masks R=%x G=%x B=%x A=%x\n", engine, layer, red, green, blue, alpha);
	}
	if (smmu->read && smmu->state != DC9X00_SMMU_OFF) {
		say("lga_fb_dump: %s layer%u address requires DPU SMMU SID %u STE audit\n", engine, layer, sid);
	}
}

void
lga_dpu_report(const struct dc9x00 *dc, const struct lga_dpu_smmu *smmu)
{
	if (smmu->read) {
		say("lga_fb_dump: DPU SMMU CR0=%x CR0ACK=%x global_active=%u enable_ack_mismatch=%u\n", smmu->cr0, smmu->cr0ack,
		    smmu->state == DC9X00_SMMU_ON, smmu->state == DC9X00_SMMU_BETWEEN);
	} else {
		say("lga_fb_dump: DPU SMMU mapping unavailable; address translation unknown\n");
	}
	for (uint32_t layer = 0; layer < 8u + LGA_DPU_FE_LAYER_COUNT; layer++) {
		report_layer(dc, layer, smmu);
	}
}
