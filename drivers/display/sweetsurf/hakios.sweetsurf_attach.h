/* SPDX-License-Identifier: MIT-0 */
/*
 * An IOSurface's attachments (colour, HDR and alpha tags) in the IOSurface stand-in. Plain C over bytes, no kernel:
 * the kernel's iokit/Kernel/arm/SweetSurface.cpp (the xnu fork) calls it from its user client's selector 27, and
 * tools/sweetsurf_attach_test.c checks it on a host. Added 17 Dec 2026.
 *
 * Why. iOS keeps a surface's attachments in the surface's shared state page, at +0x34 (at most 0x84 bytes), the page
 * the kernel maps read-only into every process that has the surface. A reader (IOSurfaceGetBulkAttachments) copies them
 * straight from that page with no kernel call. A writer (IOSurfaceSetBulkAttachments2) compares them field by field with
 * the page and, when a field differs, asks the kernel to store them: user client selector 27 with a 0xa0-byte struct:
 * the 0x84 bytes of attachments at +0x00, a u64 size at +0x88, a u64 mask of the fields to store at +0x90 and the u32
 * surface id at +0x98. (These are iOS 27's (24B156); iOS 16 used +0x30, 0x70 bytes and a 0x88-byte struct.)
 * The stand-in answered success to selector 27 and stored nothing, so every reader saw zeros.
 *
 * What that broke (phone 2, 17 Dec 2026). The alpha tag: Core Animation marks a surface whose pixels are not
 * premultiplied with PremultipliedAlpha = 1 (2 is premultiplied, 0 untagged), and the render server premultiplies
 * when it draws a surface tagged 1 and treats every other value as premultiplied. The lock screen's depth-effect
 * poster (Celosia, MercuryPosterExtension) draws colour with alpha 0 above its curtain (alpha is the clock's mask) and
 * tags its surface 1. backboardd draws it twice: an opaque copy under the clock, and a premultiplied source-over clone
 * above it. Read as 0, the clone added the full colour where alpha is 0 a second time, and the top of the lock screen
 * clipped to white (top-band clip share 0.69). The same loss hid the colour primaries, transfer function, EDR and
 * mastering tags any process set.
 *
 * The fields (bit of the mask: offset, size), as iOS 27's IOSurface.framework compares them:
 *   0 CleanAperture 0x00,0x20   1 PixelAspectRatio 0x20,0x10   2 GammaLevel 0x30,8
 *   3 FieldCount 0x38,1   4 FieldDetail 0x39,1   5 YCbCrMatrix 0x3a,1   6 ColorPrimaries 0x3b,1
 *   7 TransferFunction 0x3c,1   8 ChromaLocationTopField 0x3d,1   9 ChromaLocationBottomField 0x3e,1
 *   10 ChromaSubsampling 0x3f,1   11 MasteringDisplayColorVolume 0x40,0x18   12 ContentLightLevelInfo 0x58,4
 *   13 EDRFactor 0x5c,8   14 PremultipliedAlpha 0x64,1   15 0x68,8   16 0x70,4   17 0x65,1   18 0x66,1
 *   19 0x74,0xc   20 0x80,2   21 0x82,2
 * (bits 15 to 21 are newer tags; their bytes are kept as given.) A field is stored only when its bit is set and it
 * lies wholly inside the caller's size; the other bytes of the page stay as they were. Bits above 21 are ignored.
 *
 * Taking attachments away again (23 Dec 2026). iOS 27 does that with traps of the same user client, not with selector 27:
 * trap 9 (surface id, mask) clears the fields the mask names, and trap 8 (surface id, a pointer nobody reads afterwards;
 * IOSurfaceClientRemoveCoreVideoBridgedValues) clears all of them. A cleared field is zeros, which every reader takes as
 * "not there". The stand-in knew neither trap, so an attachment once set stayed. What that broke: every HEIC picture made of
 * tiles. CMPhoto draws tile after tile into one buffer, sets that buffer's clean aperture to the tile's place and takes it
 * away when the tile is done; the first tile's 512x512 stayed, every later tile lay outside it and was refused
 * (CMPhotoScaleAndRotateSession, -16990), and the picture failed as a whole.
 *
 * sweetsurfattach=0 (boot argument; read once) is the way back: selector 27 and the two traps are answered success and
 * store nothing, as before. Any other value, or none, stores. Whether the traps clear is sweetsurfbook='s to say
 * (hakios.sweetsurf_use.h).
 */
#ifndef HAKIOS_SWEETSURF_ATTACH_H
#define HAKIOS_SWEETSURF_ATTACH_H

#include <stdint.h>

#define SSA_STATE_OFFSET        0x34u   /* where the attachments live in the state page */
#define SSA_BYTES               0x84u   /* the most a caller may pass, and the room in the page */
#define SSA_IN_BYTES            0xa0u   /* selector 27's struct in */
#define SSA_IN_SIZE             0x88u   /* u64 size */
#define SSA_IN_MASK             0x90u   /* u64 mask */
#define SSA_IN_ID               0x98u   /* u32 surface id */
#define SSA_FIELDS              22u
#define SSA_ALL_FIELDS          ((1ull << SSA_FIELDS) - 1)      /* trap 8's mask, which it does not say */

#define SSA_PREMULTIPLIED_ALPHA 0x64u   /* offset of the alpha tag */
#define SSA_ALPHA_UNTAGGED      0u
#define SSA_ALPHA_STRAIGHT      1u      /* not premultiplied */
#define SSA_ALPHA_PREMULTIPLIED 2u

struct ssa_field {
	uint8_t offset, size;
};

static const struct ssa_field ssa_fields[SSA_FIELDS] = {
	{ 0x00, 0x20 }, { 0x20, 0x10 }, { 0x30, 8 }, { 0x38, 1 }, { 0x39, 1 }, { 0x3a, 1 }, { 0x3b, 1 }, { 0x3c, 1 },
	{ 0x3d, 1 }, { 0x3e, 1 }, { 0x3f, 1 }, { 0x40, 0x18 }, { 0x58, 4 }, { 0x5c, 8 }, { 0x64, 1 }, { 0x68, 8 },
	{ 0x70, 4 }, { 0x65, 1 }, { 0x66, 1 }, { 0x74, 0xc }, { 0x80, 2 }, { 0x82, 2 },
};

/* selector 27's request, read from its struct in */
struct ssa_request {
	const uint8_t *attachments;     /* SSA_BYTES bytes, of which `size` are the caller's */
	uint64_t size, mask;
	uint32_t id;
};

static inline uint64_t
ssa_get64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--) {
		v = v << 8 | p[i];
	}
	return v;
}

/* whether selector 27 stores: `found` is whether sweetsurfattach= was given, `value` its value */
static inline int
ssa_enabled(int found, uint32_t value)
{
	return !found || value != 0;
}

/*
 * Read selector 27's struct in (`len` bytes at `in`) into *req: 1 when it is well formed (exactly SSA_IN_BYTES, a size of
 * at most SSA_BYTES), 0 otherwise (*req is not to be used).
 */
static inline int
ssa_parse(const uint8_t *in, uint64_t len, struct ssa_request *req)
{
	if (!in || len != SSA_IN_BYTES) {
		return 0;
	}
	req->attachments = in;
	req->size = ssa_get64(in + SSA_IN_SIZE);
	req->mask = ssa_get64(in + SSA_IN_MASK);
	req->id = (uint32_t)in[SSA_IN_ID] | (uint32_t)in[SSA_IN_ID + 1] << 8 | (uint32_t)in[SSA_IN_ID + 2] << 16 |
	    (uint32_t)in[SSA_IN_ID + 3] << 24;
	return req->size <= SSA_BYTES;
}

/*
 * Store the request's fields into `page` (the SSA_BYTES bytes at SSA_STATE_OFFSET of the state page): each field whose
 * bit is set and which lies wholly inside the request's size. Returns the mask of the fields stored.
 */
static inline uint64_t
ssa_apply(uint8_t *page, const struct ssa_request *req)
{
	uint64_t stored = 0;
	for (uint32_t i = 0; i < SSA_FIELDS; i++) {
		const struct ssa_field *f = &ssa_fields[i];
		if ((req->mask & (1ull << i)) == 0 || (uint64_t)f->offset + f->size > req->size) {
			continue;
		}
		for (uint32_t b = 0; b < f->size; b++) {
			page[f->offset + b] = req->attachments[f->offset + b];
		}
		stored |= 1ull << i;
	}
	return stored;
}

/*
 * Clear the fields `mask` names in `page` (as for ssa_apply): zeros in their bytes, the other bytes stay. Returns the mask
 * of the fields cleared; bits above the last field are ignored.
 */
static inline uint64_t
ssa_clear(uint8_t *page, uint64_t mask)
{
	mask &= SSA_ALL_FIELDS;
	for (uint32_t i = 0; i < SSA_FIELDS; i++) {
		for (uint32_t b = 0; (mask & (1ull << i)) != 0 && b < ssa_fields[i].size; b++) {
			page[ssa_fields[i].offset + b] = 0;
		}
	}
	return mask;
}

/* how the render server reads the alpha tag: 1 = draw as premultiplied (every value but SSA_ALPHA_STRAIGHT) */
static inline int
ssa_reads_premultiplied(const uint8_t *page)
{
	return page[SSA_PREMULTIPLIED_ALPHA] != SSA_ALPHA_STRAIGHT;
}

#endif /* HAKIOS_SWEETSURF_ATTACH_H */
