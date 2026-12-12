/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/hevcenc/hevcenc_core.c: see hevcenc_core.h. Uses kvazaar's public interface (kvazaar.h, kvz_api_get) only.
 */
#include "hevcenc_core.h"

#include <kvazaar.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAL_VPS 32
#define NAL_SPS 33
#define NAL_PPS 34
#define NAL_AUD 35
#define NAL_PREFIX_SEI 39
#define NAL_SUFFIX_SEI 40

/*
 * kvazaar's interface says one encoder at a time; a process may run several sessions (videocodecd serves every client),
 * so encoders are opened, used and closed one after another.
 */
static pthread_mutex_t one_at_a_time = PTHREAD_MUTEX_INITIALIZER;

static void
say_why(char *why, size_t size, const char *format, ...)
{
	va_list ap;

	if (why == NULL || size == 0) {
		return;
	}
	va_start(ap, format);
	vsnprintf(why, size, format, ap);
	va_end(ap);
}

/*
 * VideoToolbox's quality (0 worst .. 1 best) to a quantiser: 1.0 -> 10, 0.75 -> 20, 0.5 -> 30, 0 -> 51 (linear in two
 * pieces). Apple's own mapping is not known; this one keeps the default HEIC quality (about 0.75-0.85) visually clean.
 */
int
hevcenc_qp_for_quality(double quality)
{
	double qp;

	if (!(quality >= 0.0)) {        /* NaN too */
		quality = 0.0;
	}
	if (quality > 1.0) {
		quality = 1.0;
	}
	qp = quality >= 0.5 ? 50.0 - 40.0 * quality : 51.0 - 42.0 * quality;
	if (qp < 0.0) {
		qp = 0.0;
	}
	if (qp > 51.0) {
		qp = 51.0;
	}
	return (int)(qp + 0.5);
}

int
hevcenc_next_nal(const uint8_t *s, size_t n, size_t *at, const uint8_t **nal, size_t *nal_bytes, int *type)
{
	size_t i = *at, start, end;

	/* the next start code (00 00 01, or 00 00 00 01 which ends in it) */
	while (i + 3 <= n && !(s[i] == 0 && s[i + 1] == 0 && s[i + 2] == 1)) {
		i++;
	}
	if (i + 3 > n) {
		*at = n;
		return 0;
	}
	start = i + 3;
	end = start;
	while (end + 3 <= n && !(s[end] == 0 && s[end + 1] == 0 && (s[end + 2] == 1 || (s[end + 2] == 0 && end + 4 <= n && s[end + 3] == 1)))) {
		end++;
	}
	if (end + 3 > n) {
		end = n;
	}
	/* trailing zero bytes belong to no unit */
	while (end > start && s[end - 1] == 0) {
		end--;
	}
	*at = end;
	if (end - start < 2) {
		return hevcenc_next_nal(s, n, at, nal, nal_bytes, type);
	}
	*nal = s + start;
	*nal_bytes = end - start;
	*type = (s[start] >> 1) & 0x3f;
	return 1;
}

void
hevcenc_out_free(struct hevcenc_out *out)
{
	free(out->vps);
	free(out->sps);
	free(out->pps);
	free(out->picture);
	memset(out, 0, sizeof(*out));
}

static uint8_t *
copy_of(const uint8_t *from, size_t bytes)
{
	uint8_t *to = malloc(bytes ? bytes : 1);

	if (to != NULL) {
		memcpy(to, from, bytes);
	}
	return to;
}

/* chunks -> one Annex B buffer */
static uint8_t *
flatten(const kvz_data_chunk *chunk, uint32_t length)
{
	uint8_t *all = malloc(length ? length : 1);
	size_t at = 0;

	if (all == NULL) {
		return NULL;
	}
	for (; chunk != NULL && at < length; chunk = chunk->next) {
		size_t take = chunk->len < length - at ? chunk->len : length - at;
		memcpy(all + at, chunk->data, take);
		at += take;
	}
	return all;
}

/* the picture into kvazaar's planes (4:2:0, a multiple of 8), padded by repeating the last column and row */
static void
fill(kvz_picture *pic, const struct hevcenc_params *p, const struct hevcenc_image *im)
{
	int32_t w = p->width, h = p->height, cw = pic->width / 2, ch = pic->height / 2;

	for (int32_t y = 0; y < pic->height; y++) {
		const uint8_t *row = im->plane[0] + (size_t)(y < h ? y : h - 1) * im->stride[0];
		kvz_pixel *to = pic->y + (size_t)y * pic->stride;

		memcpy(to, row, (size_t)w);
		for (int32_t x = w; x < pic->width; x++) {
			to[x] = row[w - 1];
		}
	}
	for (int32_t y = 0; y < ch; y++) {
		kvz_pixel *u = pic->u + (size_t)y * (pic->stride / 2), *v = pic->v + (size_t)y * (pic->stride / 2);
		int32_t sy = y < (h + 1) / 2 ? y : (h + 1) / 2 - 1;

		for (int32_t x = 0; x < cw; x++) {
			int32_t sx = x < (w + 1) / 2 ? x : (w + 1) / 2 - 1;

			switch (im->layout) {
			case HEVCENC_NV12:
				u[x] = im->plane[1][(size_t)sy * im->stride[1] + 2 * (size_t)sx];
				v[x] = im->plane[1][(size_t)sy * im->stride[1] + 2 * (size_t)sx + 1];
				break;
			case HEVCENC_I420:
				u[x] = im->plane[1][(size_t)sy * im->stride[1] + (size_t)sx];
				v[x] = im->plane[2][(size_t)sy * im->stride[2] + (size_t)sx];
				break;
			case HEVCENC_GRAY:
			default:
				u[x] = 128;
				v[x] = 128;
				break;
			}
		}
	}
}

static int
configure(const kvz_api *api, kvz_config *cfg, const struct hevcenc_params *p, int32_t width, int32_t height, char *why, size_t why_size)
{
	char number[16];
	static const char *const fixed[][2] = {
		{ "preset", "superfast" },
		{ "period", "1" },              /* every picture an intra picture */
		{ "vps-period", "1" },          /* parameter sets with every picture (taken out of the samples, into hvcC) */
		{ "gop", "0" },
		{ "owf", "0" },                 /* no pictures in flight: the picture comes out of the call that took it */
		{ "hash", "none" },
		{ "info", "0" },                /* no encoder-version SEI */
		{ "aud", "0" },
		{ "input-bitdepth", "8" },
	};

	if (!api->config_init(cfg)) {
		say_why(why, why_size, "kvazaar: config_init failed");
		return -1;
	}
	cfg->enable_logging_output = 0;  /* its preset and CPU lines to stderr at every open: nothing for a daemon's log */
	for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
		if (!api->config_parse(cfg, fixed[i][0], fixed[i][1])) {
			say_why(why, why_size, "kvazaar refuses %s=%s", fixed[i][0], fixed[i][1]);
			return -1;
		}
	}
	cfg->width = width;
	cfg->height = height;
	cfg->qp = p->qp < 0 ? 0 : p->qp > 51 ? 51 : p->qp;
	if (p->threads > 0) {
		snprintf(number, sizeof(number), "%d", p->threads);
		(void)api->config_parse(cfg, "threads", number);
	}
	cfg->vui.fullrange = p->full_range ? 1 : 0;
	cfg->vui.colorprim = (int8_t)(p->primaries >= 0 && p->primaries <= 22 ? p->primaries : 2);
	cfg->vui.transfer = (int8_t)(p->transfer >= 0 && p->transfer <= 18 ? p->transfer : 2);
	cfg->vui.colormatrix = (int8_t)(p->matrix >= 0 && p->matrix <= 14 ? p->matrix : 2);
	return 0;
}

int
hevcenc_encode(const struct hevcenc_params *p, const struct hevcenc_image *im, struct hevcenc_out *out, char *why, size_t why_size)
{
	const kvz_api *api = kvz_api_get(8);
	kvz_config *cfg = NULL;
	kvz_encoder *enc = NULL;
	kvz_picture *pic = NULL;
	kvz_data_chunk *data = NULL;
	uint32_t length = 0;
	uint8_t *stream = NULL;
	int32_t width, height;
	int result = -1;

	memset(out, 0, sizeof(*out));
	if (api == NULL) {
		say_why(why, why_size, "kvazaar has no 8-bit encoder");
		return -1;
	}
	if (p->width < 1 || p->height < 1 || p->width > 8192 || p->height > 8192) {
		say_why(why, why_size, "a %dx%d picture is not encoded (1..8192 each way)", p->width, p->height);
		return -1;
	}
	if (im->plane[0] == NULL || im->stride[0] < (size_t)p->width ||
	    (im->layout == HEVCENC_NV12 && (im->plane[1] == NULL || im->stride[1] < (size_t)((p->width + 1) / 2) * 2)) ||
	    (im->layout == HEVCENC_I420 && (im->plane[1] == NULL || im->plane[2] == NULL ||
	    im->stride[1] < (size_t)(p->width + 1) / 2 || im->stride[2] < (size_t)(p->width + 1) / 2))) {
		say_why(why, why_size, "the picture's planes are missing or narrower than the picture");
		return -1;
	}
	width = p->width + (p->width & 1);
	height = p->height + (p->height & 1);

	pthread_mutex_lock(&one_at_a_time);
	cfg = api->config_alloc();
	if (cfg == NULL || configure(api, cfg, p, width, height, why, why_size) != 0) {
		if (cfg == NULL) {
			say_why(why, why_size, "kvazaar: no memory for a configuration");
		}
		goto done;
	}
	enc = api->encoder_open(cfg);
	if (enc == NULL) {
		say_why(why, why_size, "kvazaar would not open an encoder for %dx%d qp %d", width, height, cfg->qp);
		goto done;
	}
	/*
	 * kvazaar codes the picture in blocks of 8 and reads its input that far (its own conformance window crops it back),
	 * so the input is allocated to a multiple of 8, the edge repeated into it (fill): a picture of the size given is
	 * read past its end (seen with the address sanitizer, a 640x1386 picture)
	 */
	pic = api->picture_alloc_csp(KVZ_CSP_420, (width + 7) & ~7, (height + 7) & ~7);
	if (pic == NULL) {
		say_why(why, why_size, "kvazaar: no memory for a %dx%d picture", width, height);
		goto done;
	}
	fill(pic, p, im);
	pic->pts = 0;
	if (!api->encoder_encode(enc, pic, &data, &length, NULL, NULL, NULL)) {
		say_why(why, why_size, "kvazaar failed to encode the picture");
		goto done;
	}
	/* with no frames in flight the picture is out now; a build that holds one back gives it at the end of stream */
	for (int tries = 0; data == NULL && tries < 4; tries++) {
		if (!api->encoder_encode(enc, NULL, &data, &length, NULL, NULL, NULL)) {
			say_why(why, why_size, "kvazaar failed to finish the picture");
			goto done;
		}
	}
	if (data == NULL || length == 0) {
		say_why(why, why_size, "kvazaar gave no picture");
		goto done;
	}
	stream = flatten(data, length);
	if (stream == NULL) {
		say_why(why, why_size, "no memory for the stream");
		goto done;
	}

	/* the parameter sets apart, the slices as length + unit; AUD and SEI units left out */
	{
		size_t at = 0, nal_bytes, room = (size_t)length + 64, used = 0;
		const uint8_t *nal;
		int type, slices = 0;

		out->picture = malloc(room);
		if (out->picture == NULL) {
			say_why(why, why_size, "no memory for the picture");
			goto done;
		}
		while (hevcenc_next_nal(stream, length, &at, &nal, &nal_bytes, &type)) {
			uint8_t **ps = type == NAL_VPS ? &out->vps : type == NAL_SPS ? &out->sps : type == NAL_PPS ? &out->pps : NULL;
			size_t *ps_bytes = type == NAL_VPS ? &out->vps_bytes : type == NAL_SPS ? &out->sps_bytes : &out->pps_bytes;

			if (ps != NULL) {
				if (*ps == NULL && (*ps = copy_of(nal, nal_bytes)) != NULL) {
					*ps_bytes = nal_bytes;
				}
				continue;
			}
			if (type == NAL_AUD || type == NAL_PREFIX_SEI || type == NAL_SUFFIX_SEI) {
				continue;
			}
			if (type > 31) {
				continue;       /* nothing else of the non-VCL kinds belongs in a HEIC item */
			}
			if (used + 4 + nal_bytes > room) {
				say_why(why, why_size, "the picture's units are larger than the stream");
				goto done;
			}
			out->picture[used] = (uint8_t)(nal_bytes >> 24);
			out->picture[used + 1] = (uint8_t)(nal_bytes >> 16);
			out->picture[used + 2] = (uint8_t)(nal_bytes >> 8);
			out->picture[used + 3] = (uint8_t)nal_bytes;
			memcpy(out->picture + used + 4, nal, nal_bytes);
			used += 4 + nal_bytes;
			slices++;
		}
		out->picture_bytes = used;
		if (out->vps == NULL || out->sps == NULL || out->pps == NULL || slices == 0) {
			say_why(why, why_size, "kvazaar's stream lacks %s", out->vps == NULL ? "a VPS" : out->sps == NULL ? "an SPS" :
			    out->pps == NULL ? "a PPS" : "a slice");
			goto done;
		}
	}
	out->coded_width = width;
	out->coded_height = height;
	result = 0;
done:
	if (data != NULL) {
		api->chunk_free(data);
	}
	if (pic != NULL) {
		api->picture_free(pic);
	}
	if (enc != NULL) {
		api->encoder_close(enc);
	}
	if (cfg != NULL) {
		api->config_destroy(cfg);
	}
	pthread_mutex_unlock(&one_at_a_time);
	free(stream);
	if (result != 0) {
		hevcenc_out_free(out);
	}
	return result;
}
