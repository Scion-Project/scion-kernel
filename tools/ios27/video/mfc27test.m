/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/video/mfc27test.m: the phone test of iOS 27's hardware video decoder (docs/ios27/VIDEO.md): a clip decoded
 * frame by frame, every frame's CRC-32 (NV12, the visible area) against the list ffmpeg's frames made on a computer
 * (FILE.crc, tools/mfc-test-clips.sh), with the processor time it took and the SoC's temperature before and after.
 * iOS 16.5's userland/src/mfc_vt.m, for iOS 27. Silent: nothing is played and nothing is drawn.
 *
 *   mfc27test WHICH HOW FILE
 *     WHICH  hw      VideoToolbox, a hardware decoder required (the session is not made when there is none)
 *            sw      VideoToolbox, hardware decoders refused: iOS's software decoder
 *            any     VideoToolbox's own choice (what an app gets)
 *            direct  /dev/hakios-mfc itself, without VideoToolbox or videocodecd: the kernel's half alone, with frames
 *                    made as the decoder library's pool makes them
 *     HOW    plain   every frame, as fast as it goes
 *            paced   every frame, at the clip's own rate
 *            seek    60 frames, a drain, then on from a later key frame
 *            cont    60 frames, a drain, then on from the very next frame, a key frame or not
 *            loop=N  the clip paced, again and again, for N seconds (heat)
 * The last line says how many frames were right; the exit status is 0 only when every frame shown was right, none was an
 * error and at least one was shown. MFC27TEST_LIST=1 prints every frame's CRC.
 *
 * Not run on a phone.
 */
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <QuartzCore/QuartzCore.h>
#import <VideoToolbox/VideoToolbox.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <zlib.h>

#include "hakios.mfc_dev.h"

/* libproc's, which the iPhoneOS SDK has no header for */
extern int proc_listallpids(void *buffer, int bytes);
extern int proc_name(int pid, void *buffer, uint32_t bytes);
extern int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer);

#define SLOTS 32

struct run {
	const char *name;
	uint32_t *expected;
	int count;
	int shown, right, wrong, dropped, errors, reported;
	bool list, by_order;            /* by_order: the n-th frame shown is ffmpeg's n-th (direct: there are no times) */
	double fps;
	VTDecompressionSessionRef session;
	NSMutableArray *samples;
	CMVideoFormatDescriptionRef format;
};

static uint32_t
crc_of(CVPixelBufferRef image)
{
	uLong c = crc32(0, NULL, 0);
	size_t height = CVPixelBufferGetHeight(image), width = CVPixelBufferGetWidth(image);

	CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
	for (size_t plane = 0; plane < 2; plane++) {
		const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(image, plane);
		size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, plane), rows = plane == 0 ? height : height / 2;

		for (size_t y = 0; y < rows; y++) {
			c = crc32(c, base + y * stride, (uInt)width);
		}
	}
	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
	return (uint32_t)c;
}

/* one frame shown: its CRC against ffmpeg's frame `index` */
static void
frame_shown(struct run *r, CVPixelBufferRef image, int index)
{
	uint32_t crc = crc_of(image);

	if (r->shown++ == 0) {
		OSType f = CVPixelBufferGetPixelFormatType(image);

		printf("mfc27test: the first frame: %zux%zu '%c%c%c%c', %zu bytes a row\n", CVPixelBufferGetWidth(image), CVPixelBufferGetHeight(image),
		    (int)(f >> 24) & 255, (int)(f >> 16) & 255, (int)(f >> 8) & 255, (int)f & 255, CVPixelBufferGetBytesPerRowOfPlane(image, 0));
	}
	if (r->list) {
		printf("mfc27test: frame %d: %08x\n", index, crc);
	}
	if (index >= 0 && index < r->count && r->expected[index] == crc) {
		r->right++;
	} else {
		r->wrong++;
		if (r->reported++ < 5) {
			printf("mfc27test: frame %d: CRC %08x, ffmpeg's %08x\n", index, crc, index >= 0 && index < r->count ? r->expected[index] : 0);
		}
	}
	fflush(stdout);
}

static void
output(void *ref, void *frame, OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef image, CMTime pts, CMTime duration)
{
	struct run *r = ref;

	(void)frame, (void)duration;
	if (status != noErr) {
		if (r->errors++ < 5) {
			printf("mfc27test: a frame's status %d\n", (int)status);
		}
		return;
	}
	if (image == NULL || (flags & kVTDecodeInfo_FrameDropped)) {
		r->dropped++;
		return;
	}
	frame_shown(r, image, (int)(CMTimeGetSeconds(pts) * r->fps + 0.5));
}

static bool
load(struct run *r, const char *path)
{
	NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
	AVURLAsset *asset = [AVURLAsset assetWithURL:url];
	AVAssetTrack *track = [asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
	NSError *error = nil;
	AVAssetReader *reader = track != nil ? [AVAssetReader assetReaderWithAsset:asset error:&error] : nil;
	char crcs[1024];
	FILE *f;
	CMSampleBufferRef sample;

	if (reader == nil) {
		printf("mfc27test: %s: no video track to read\n", path);
		return false;
	}
	AVAssetReaderTrackOutput *out = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:nil];

	r->name = path;
	r->fps = track.nominalFrameRate;
	r->samples = [NSMutableArray array];
	r->list = getenv("MFC27TEST_LIST") != NULL;
	[reader addOutput:out];
	[reader startReading];
	while ((sample = [out copyNextSampleBuffer]) != NULL) {
		if (CMSampleBufferGetNumSamples(sample) > 0) {
			[r->samples addObject:(__bridge id)sample];
		}
		CFRelease(sample);
	}
	snprintf(crcs, sizeof(crcs), "%s.crc", path);
	r->expected = calloc(100000, 4);
	if ((f = fopen(crcs, "r")) != NULL) {
		unsigned v;

		while (r->count < 100000 && fscanf(f, "%x", &v) == 1) {
			r->expected[r->count++] = v;
		}
		fclose(f);
	}
	r->format = (__bridge CMVideoFormatDescriptionRef)track.formatDescriptions.firstObject;
	if (r->format == NULL || r->samples.count == 0) {
		printf("mfc27test: %s: nothing to decode\n", path);
		return false;
	}
	CFRetain(r->format);
	printf("mfc27test: %s: %lu samples, %.2f a second, %d CRCs of ffmpeg's\n", path, (unsigned long)r->samples.count, r->fps, r->count);
	return true;
}

static bool
is_key(struct run *r, NSUInteger i)
{
	CFArrayRef a = CMSampleBufferGetSampleAttachmentsArray((__bridge CMSampleBufferRef)r->samples[i], false);
	CFDictionaryRef d = a != NULL && CFArrayGetCount(a) > 0 ? CFArrayGetValueAtIndex(a, 0) : NULL;
	CFBooleanRef n = d != NULL ? CFDictionaryGetValue(d, kCMSampleAttachmentKey_NotSync) : NULL;

	return n == NULL || !CFBooleanGetValue(n);
}

/* ---- what it cost ---- */

static int
pid_of(const char *name)
{
	static int pids[4096];
	int n = proc_listallpids(pids, sizeof(pids));
	char have[64];

	for (int i = 0; i < n && i < 4096; i++) {
		if (proc_name(pids[i], have, sizeof(have)) > 0 && strcmp(have, name) == 0) {
			return pids[i];
		}
	}
	return -1;
}

/* a process's processor time so far, in seconds; -1 when it cannot be read */
static double
cpu_of(int pid)
{
	struct rusage_info_v2 ri;
	mach_timebase_info_data_t tb;

	if (pid < 0 || proc_pid_rusage(pid, RUSAGE_INFO_V2, (rusage_info_t *)&ri) != 0) {
		return -1;
	}
	mach_timebase_info(&tb);
	return (double)(ri.ri_user_time + ri.ri_system_time) * tb.numer / tb.denom / 1e9;
}

/* the hottest zone of the SoC, in degrees; -1 when the kernel does not say */
static double
soc_temperature(void)
{
	int mc = 0;
	size_t size = sizeof(mc);

	return sysctlbyname("kern.hakios.thermal_max_mc", &mc, &size, NULL, 0) == 0 ? mc / 1000.0 : -1;
}

/* ---- VideoToolbox ---- */

static bool
vt_open(struct run *r, const char *which)
{
	VTDecompressionOutputCallbackRecord callback = { output, r };
	NSDictionary *want = @{ (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange), (id)kCVPixelBufferIOSurfacePropertiesKey: @{} };
	/* the decoder specification's keys by their values (the SDK declares them for macOS only) */
	NSDictionary *spec = strcmp(which, "hw") == 0 ? @{ @"EnableHardwareAcceleratedVideoDecoder": @YES, @"RequireHardwareAcceleratedVideoDecoder": @YES } :
	    strcmp(which, "sw") == 0 ? @{ @"EnableHardwareAcceleratedVideoDecoder": @NO } : nil;
	OSStatus status = VTDecompressionSessionCreate(NULL, r->format, (__bridge CFDictionaryRef)spec, (__bridge CFDictionaryRef)want, &callback, &r->session);
	CFBooleanRef hw = NULL;

	if (status != noErr || r->session == NULL) {
		printf("mfc27test: no session (%d)%s\n", (int)status, strcmp(which, "hw") == 0 ? ": no hardware decoder takes this stream" : "");
		return false;
	}
	VTSessionCopyProperty(r->session, CFSTR("UsingHardwareAcceleratedVideoDecoder"), NULL, &hw);
	printf("mfc27test: a session; VideoToolbox says the decoder is %s\n", hw == NULL ? "of a kind it does not tell" : CFBooleanGetValue(hw) ? "hardware" : "software");
	if (hw != NULL) {
		CFRelease(hw);
	}
	return true;
}

static void
vt_feed(struct run *r, NSUInteger i)
{
	VTDecodeInfoFlags info = 0;
	OSStatus status = VTDecompressionSessionDecodeFrame(r->session, (__bridge CMSampleBufferRef)r->samples[i], kVTDecodeFrame_EnableAsynchronousDecompression, NULL, &info);

	if (status != noErr && r->errors++ < 5) {
		printf("mfc27test: the decode of sample %lu: %d\n", (unsigned long)i, (int)status);
	}
}

static void
vt_drain(struct run *r)
{
	VTDecompressionSessionFinishDelayedFrames(r->session);
	VTDecompressionSessionWaitForAsynchronousFrames(r->session);
}

/* ---- the device itself ---- */

static int dev = -1;
static CVPixelBufferRef slot[SLOTS], spare;
static struct hakios_mfc27_open opened;
static uint8_t *stream;
static size_t stream_room;

static size_t
annexb(size_t at, const uint8_t *from, size_t bytes)
{
	if (at + bytes + 4 > stream_room) {
		stream_room = (at + bytes + 4) * 2;
		stream = reallocf(stream, stream_room);
		if (stream == NULL) {
			exit(1);
		}
	}
	memcpy(stream + at, "\0\0\0\1", 4);
	memcpy(stream + at + 4, from, bytes);
	return at + bytes + 4;
}

/* a frame as the decoder library's pool makes them (mfc27.c, start_session) */
static CVPixelBufferRef
direct_frame(void)
{
	NSDictionary *attributes = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{ @HAKIOS_MFC_FRAME_KEY: @1 }, (id)kCVPixelBufferBytesPerRowAlignmentKey: @16,
		(id)kCVPixelBufferPlaneAlignmentKey: @256, (id)kCVPixelBufferExtendedPixelsBottomKey: @(opened.rows - opened.height) };
	CVPixelBufferRef image = spare;

	spare = NULL;
	if (image == NULL && CVPixelBufferCreate(NULL, opened.width, opened.height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
	    (__bridge CFDictionaryRef)attributes, &image) != kCVReturnSuccess) {
		return NULL;
	}
	return image;
}

static bool
direct_open(struct run *r)
{
	size_t count = 0, bytes, at = 0;
	const uint8_t *set;
	int length_size = 0;

	if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(r->format, 0, NULL, NULL, &count, &length_size) != noErr || count == 0 || length_size != 4) {
		printf("mfc27test: not H.264 with 4-byte lengths: the device is not asked\n");
		return false;
	}
	for (size_t i = 0; i < count; i++) {
		CMVideoFormatDescriptionGetH264ParameterSetAtIndex(r->format, i, &set, &bytes, NULL, NULL);
		at = annexb(at, set, bytes);
	}
	dev = open(HAKIOS_MFC_DEV, O_RDWR);
	if (dev < 0) {
		printf("mfc27test: %s: %s\n", HAKIOS_MFC_DEV, strerror(errno));
		return false;
	}
	opened = (struct hakios_mfc27_open){ .abi = HAKIOS_MFC_ABI, .codec = 0, .header = (uint64_t)(uintptr_t)stream, .header_bytes = (uint32_t)at };
	if (ioctl(dev, HAKIOS_MFC27_OPEN, &opened) != 0) {
		printf("mfc27test: the device does not open a session: %s\n", strerror(errno));
		return false;
	}
	if (opened.verdict != 0) {
		printf("mfc27test: the kernel leaves the stream to software: verdict %u (enum mfc_verdict of hakios.mfc_stream.h)\n", opened.verdict);
		return false;
	}
	printf("mfc27test: a session on the device: %ux%u, frames of %u bytes a row and %u rows (%u + %u bytes), %u slots, access units to %u bytes\n",
	    opened.width, opened.height, opened.stride, opened.rows, opened.plane0, opened.plane1, opened.slots, opened.stream_room);
	spare = direct_frame();
	struct hakios_mfc27_check check = { .surface = spare != NULL && CVPixelBufferGetIOSurface(spare) != NULL ? IOSurfaceGetID(CVPixelBufferGetIOSurface(spare)) : 0 };

	if (spare == NULL || ioctl(dev, HAKIOS_MFC27_CHECK, &check) != 0 || check.why != HAKIOS_MFC_WHY_OK) {
		printf("mfc27test: a frame made for the block will not do: why %u (HAKIOS_MFC_WHY_* of hakios.mfc_dev.h), %zu bytes a row\n", check.why,
		    spare != NULL ? CVPixelBufferGetBytesPerRowOfPlane(spare, 0) : 0);
		return false;
	}
	r->by_order = true;
	return true;
}

/* one access unit (sample i), or with i < 0 one step of a drain; false when the session cannot go on */
static bool
direct_step(struct run *r, long i, bool *finished)
{
	struct hakios_mfc27_decode d = { .flags = i < 0 ? HAKIOS_MFC_DRAIN : 0, .tag = (uint32_t)i };
	CVPixelBufferRef image = direct_frame();
	size_t at = 0;

	if (image == NULL) {
		printf("mfc27test: no frame to be had\n");
		return false;
	}
	if (i >= 0) {
		CMBlockBufferRef block = CMSampleBufferGetDataBuffer((__bridge CMSampleBufferRef)r->samples[(NSUInteger)i]);
		size_t total = CMBlockBufferGetDataLength(block);
		uint8_t *source = malloc(total);

		CMBlockBufferCopyDataBytes(block, 0, total, source);
		for (size_t p = 0; p + 4 <= total;) {
			size_t unit = (size_t)source[p] << 24 | (size_t)source[p + 1] << 16 | (size_t)source[p + 2] << 8 | source[p + 3];

			p += 4;
			if (unit > total - p) {
				break;
			}
			if (unit > 0 && (source[p] & 0x1f) == 5) {
				d.flags |= HAKIOS_MFC_SYNC;
			}
			at = annexb(at, source + p, unit);
			p += unit;
		}
		free(source);
	}
	d.stream = (uint64_t)(uintptr_t)stream;
	d.bytes = (uint32_t)at;
	d.surface = IOSurfaceGetID(CVPixelBufferGetIOSurface(image));
	if (ioctl(dev, HAKIOS_MFC27_DECODE, &d) != 0) {
		spare = image;
		if (errno == EBADMSG || errno == EFBIG) {
			r->dropped++;
			return true;
		}
		printf("mfc27test: the decode of sample %ld: %s\n", i, strerror(errno));
		r->errors++;
		return false;
	}
	if (d.slot >= 0 && d.slot < SLOTS) {
		CVPixelBufferRelease(slot[d.slot]);
		slot[d.slot] = image;
	} else {
		spare = image;
	}
	if (d.shown) {
		if (d.shown_damaged || d.shown_slot < 0 || d.shown_slot >= SLOTS || slot[d.shown_slot] == NULL) {
			r->dropped++;
		} else {
			frame_shown(r, slot[d.shown_slot], r->shown + r->dropped);
		}
	}
	for (int k = 0; k < SLOTS; k++) {
		if (slot[k] != NULL && !(d.held & (1u << k))) {
			CVPixelBufferRelease(slot[k]);
			slot[k] = NULL;
		}
	}
	if (finished != NULL) {
		*finished = d.finished != 0;
	}
	return true;
}

static void
direct_drain(struct run *r)
{
	bool finished = false;

	for (int k = 0; k < 64 && !finished && direct_step(r, -1, &finished); k++) {
	}
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		static struct run a;
		bool direct, ok = true;
		double seconds = 0;

		if (argc != 4) {
			fprintf(stderr, "usage: mfc27test hw|sw|any|direct plain|paced|seek|cont|loop=SECONDS FILE\n");
			return 2;
		}
		direct = strcmp(argv[1], "direct") == 0;
		if (!load(&a, argv[3]) || !(direct ? direct_open(&a) : vt_open(&a, argv[1]))) {
			return 2;
		}
		int codecd = direct ? -1 : pid_of("videocodecd");
		double t0 = CACurrentMediaTime(), mine0 = cpu_of(getpid()), theirs0 = cpu_of(codecd), heat0 = soc_temperature();
		bool paced = strcmp(argv[2], "paced") == 0 || strncmp(argv[2], "loop=", 5) == 0;
		NSUInteger first = 0, last = a.samples.count;

		if (strncmp(argv[2], "loop=", 5) == 0) {
			seconds = atof(argv[2] + 5);
		}
		if (strcmp(argv[2], "seek") == 0 || strcmp(argv[2], "cont") == 0) {
			last = a.samples.count < 60 ? a.samples.count : 60;
		}
		for (int pass = 0; ok; pass++) {
			for (NSUInteger i = first; ok && i < last; i++) {
				if (direct) {
					ok = direct_step(&a, (long)i, NULL);
				} else {
					vt_feed(&a, i);
				}
				if (paced) {
					usleep((useconds_t)(1000000 / (a.fps > 1 ? a.fps : 30)));
				}
			}
			if (direct && ok) {
				direct_drain(&a);
			} else if (!direct) {
				vt_drain(&a);
			}
			if (pass == 0 && last < a.samples.count) {
				/* seek, cont: on after the drain */
				printf("mfc27test: after %lu: %d shown, %d right, %d wrong, %d dropped\n", (unsigned long)last, a.shown, a.right, a.wrong, a.dropped);
				first = last;
				if (strcmp(argv[2], "seek") == 0) {
					for (first = 120; first < a.samples.count && !is_key(&a, first); first++) {
					}
				}
				printf("mfc27test: on from sample %lu\n", (unsigned long)first);
				last = a.samples.count;
				if (direct) {
					/* the device's session is finished by a drain: a new one, as the library makes at the next key frame */
					for (int k = 0; k < SLOTS; k++) {
						CVPixelBufferRelease(slot[k]);
						slot[k] = NULL;
					}
					ioctl(dev, HAKIOS_MFC27_CLOSE);
					close(dev);
					for (; first < a.samples.count && !is_key(&a, first); first++) {
					}
					ok = direct_open(&a);
					a.by_order = false;     /* frames were skipped: the order no longer says which frame it is */
				}
				continue;
			}
			if (CACurrentMediaTime() - t0 >= seconds) {
				break;
			}
			/* loop: the same clip again, in a new session, as a player that loops makes */
			if (direct) {
				ioctl(dev, HAKIOS_MFC27_CLOSE);
				close(dev);
				ok = direct_open(&a);
			}
			a.shown = a.dropped = 0;        /* the n-th frame of each pass against ffmpeg's n-th */
		}
		double t1 = CACurrentMediaTime(), mine1 = cpu_of(getpid()), theirs1 = cpu_of(direct ? -1 : pid_of("videocodecd")), heat1 = soc_temperature();
		int total = a.right + a.wrong;

		printf("mfc27test: %s %s %s: %d frames right, %d WRONG, %d dropped, %d errors, of %lu samples; %.2f s (%.1f frames a second)\n", argv[1], argv[2],
		    argv[3], a.right, a.wrong, a.dropped, a.errors, (unsigned long)a.samples.count, t1 - t0, total / (t1 - t0 > 0 ? t1 - t0 : 1));
		printf("mfc27test: processor time: this tool %.2f s", mine1 - mine0);
		if (theirs0 >= 0 && theirs1 >= theirs0 && codecd == pid_of("videocodecd")) {
			printf(", videocodecd %.2f s", theirs1 - theirs0);
		} else if (!direct) {
			printf(", videocodecd's not known (it was not running at the start, or was started again)");
		}
		printf("; the SoC %.1f C before, %.1f C after\n", heat0, heat1);
		if (!direct && a.session != NULL) {
			VTDecompressionSessionInvalidate(a.session);
		}
		return ok && a.wrong == 0 && a.errors == 0 && a.right > 0 ? 0 : 1;
	}
}
