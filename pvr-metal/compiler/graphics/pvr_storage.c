/* SPDX-License-Identifier: MIT-0 */
#include "pvr_storage.h"

#include "util/format/u_format.h"

/* halves, two in a word. What has no alpha still has room for it */
static void
pvr_storage_halves(struct pvr_storage *s, unsigned parts, bool blends)
{
	s->format = PVR_PIXEL_HALVES;
	s->parts = parts > 2 ? 4 : (uint8_t)parts;
	s->words = parts > 2 ? 2 : 1;
	s->blends = blends;
}

bool
pvr_storage_find(enum pipe_format format, struct pvr_storage *s)
{
	const struct util_format_description *desc = util_format_description(format);
	const struct util_format_channel_description *first;
	unsigned parts = util_format_get_nr_components(format);

	if (format == PIPE_FORMAT_NONE || util_format_is_depth_or_stencil(format) || util_format_is_compressed(format)) {
		return false;
	}
	if (format == PIPE_FORMAT_R11G11B10_FLOAT) {
		pvr_storage_halves(s, 4, false);
		return true;
	}
	if (desc->layout != UTIL_FORMAT_LAYOUT_PLAIN || util_format_get_first_non_void_channel(format) < 0) {
		return false;
	}
	first = &desc->channel[util_format_get_first_non_void_channel(format)];
	if (util_format_is_srgb(format)) {
		/* linear in there, and bytes would be too few */
		pvr_storage_halves(s, parts, true);
	} else if (first->type == UTIL_FORMAT_TYPE_FLOAT && first->size == 16) {
		pvr_storage_halves(s, parts, true);
	} else if (first->type == UTIL_FORMAT_TYPE_UNSIGNED && first->normalized && first->size <= 8) {
		s->format = PVR_PIXEL_UNORM8;
		s->parts = (uint8_t)parts;
		s->words = 1;
		s->blends = true;
	} else if (first->type == UTIL_FORMAT_TYPE_UNSIGNED && first->normalized && first->size == 10) {
		pvr_storage_halves(s, 4, false);
	} else if (util_format_get_blockwidth(format) == 1 && util_format_get_blocksize(format) <= 16 && !util_format_is_scaled(format)) {
		s->format = PVR_PIXEL_HALVES;
		s->words = (uint8_t)DIV_ROUND_UP(util_format_get_blocksize(format), 4);
	} else {
		return false;
	}
	return true;
}

unsigned
pvr_storage_words(enum pipe_format format)
{
	struct pvr_storage s = { 0 };

	return pvr_storage_find(format, &s) ? s.words : 0;
}
