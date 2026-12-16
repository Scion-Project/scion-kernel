// SPDX-License-Identifier: MIT-0
// avfprobe: does AVFoundation see and play a video file on this root? (docs/ios27/VIDEO.md, "AVFoundation from a tool")
//   avfprobe asset FILE          the asset's tracks, as AVURLAsset reports them
//   avfprobe reader FILE         every video frame through AVAssetReader ('420v'); count and CRC-32 of the luma of the first
//   avfprobe player FILE SECONDS AVPlayer, muted, volume 0, no layer: frames taken from an AVPlayerItemVideoOutput
//   avfprobe serve DIR PORT SECONDS   a file server on 127.0.0.1 (GET, byte ranges), for a browser's <video>
// Silent by construction: the player is muted with volume 0 and the tool refuses a file with an audio track unless
// AVFPROBE_AUDIO_OK=1. Run it as a launchd job (DEVSH.md): from the dev shell no media service can be looked up.
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

static void say(NSString *f, ...) NS_FORMAT_FUNCTION(1, 2);
static void say(NSString *f, ...)
{
	va_list ap;
	va_start(ap, f);
	NSString *s = [[NSString alloc] initWithFormat:f arguments:ap];
	va_end(ap);
	printf("avfprobe: %s\n", s.UTF8String);
	fflush(stdout);
}

static NSArray<AVAssetTrack *> *tracks_of(AVURLAsset *a, NSString *type, double wait)
{
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	[a loadValuesAsynchronouslyForKeys:@[ @"tracks", @"duration", @"playable" ]
			 completionHandler:^{
			   dispatch_semaphore_signal(done);
			 }];
	if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(wait * NSEC_PER_SEC))) != 0)
		say(@"the asset did not finish loading in %.0f s", wait);
	for (NSString *k in @[ @"tracks", @"duration", @"playable" ]) {
		NSError *e = nil;
		AVKeyValueStatus st = [a statusOfValueForKey:k error:&e];
		if (st != AVKeyValueStatusLoaded)
			say(@"key %@: status %ld, error %@ %ld (%@)", k, (long)st, e.domain, (long)e.code,
			    e.userInfo[NSUnderlyingErrorKey] ?: e.localizedDescription);
	}
	return type ? [a tracksWithMediaType:type] : a.tracks;
}

static AVURLAsset *open_asset(const char *path)
{
	NSURL *u = [NSURL fileURLWithPath:@(path)];
	AVURLAsset *a = [AVURLAsset URLAssetWithURL:u options:nil];
	NSArray *all = tracks_of(a, nil, 15);
	say(@"%s: %lu tracks, %.3f s, playable %d", path, (unsigned long)all.count, CMTimeGetSeconds(a.duration), a.playable);
	for (AVAssetTrack *t in all) {
		CMFormatDescriptionRef fd = (__bridge CMFormatDescriptionRef)t.formatDescriptions.firstObject;
		uint32_t c = fd ? CMFormatDescriptionGetMediaSubType(fd) : 0;
		say(@"  track %d: %@ '%c%c%c%c' %.0fx%.0f, %.2f a second", t.trackID, t.mediaType, c >> 24, (c >> 16) & 255,
		    (c >> 8) & 255, c & 255, t.naturalSize.width, t.naturalSize.height, t.nominalFrameRate);
	}
	if ([a tracksWithMediaType:AVMediaTypeAudio].count && !getenv("AVFPROBE_AUDIO_OK")) {
		say(@"the file has an audio track: refused (quiet phones)");
		exit(4);
	}
	return a;
}

static uint32_t luma_crc(CVPixelBufferRef pb)
{
	CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
	size_t w = CVPixelBufferGetWidthOfPlane(pb, 0), h = CVPixelBufferGetHeightOfPlane(pb, 0);
	size_t row = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
	const uint8_t *p = CVPixelBufferGetBaseAddressOfPlane(pb, 0);
	uint32_t c = (uint32_t)crc32(0, NULL, 0);
	for (size_t y = 0; p && y < h; y++)
		c = (uint32_t)crc32(c, p + y * row, (uInt)w);
	CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
	return c;
}

static int do_reader(const char *path)
{
	AVURLAsset *a = open_asset(path);
	AVAssetTrack *v = [a tracksWithMediaType:AVMediaTypeVideo].firstObject;
	if (!v) {
		say(@"reader: NO VIDEO TRACK");
		return 2;
	}
	NSError *e = nil;
	AVAssetReader *r = [AVAssetReader assetReaderWithAsset:a error:&e];
	if (!r) {
		say(@"reader: none: %@", e);
		return 2;
	}
	AVAssetReaderTrackOutput *o = [AVAssetReaderTrackOutput
	    assetReaderTrackOutputWithTrack:v
			     outputSettings:@{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)}];
	[r addOutput:o];
	if (![r startReading]) {
		say(@"reader: did not start: %@", r.error);
		return 2;
	}
	int n = 0;
	uint32_t first = 0, last = 0;
	CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
	for (CMSampleBufferRef s; (s = [o copyNextSampleBuffer]); CFRelease(s)) {
		CVPixelBufferRef pb = CMSampleBufferGetImageBuffer(s);
		if (!pb)
			continue;
		last = luma_crc(pb);
		if (n++ == 0) {
			first = last;
			say(@"reader: the first frame %zux%zu, IOSurface %s", CVPixelBufferGetWidth(pb), CVPixelBufferGetHeight(pb),
			    CVPixelBufferGetIOSurface(pb) ? "yes" : "no");
		}
	}
	say(@"reader: %d frames in %.2f s, status %ld, error %@; luma CRC first %08x last %08x", n, CFAbsoluteTimeGetCurrent() - t0,
	    (long)r.status, r.error, first, last);
	return r.status == AVAssetReaderStatusCompleted && n > 0 ? 0 : 2;
}

static int do_player(const char *path, double secs)
{
	AVURLAsset *a = open_asset(path);
	AVPlayerItem *item = [AVPlayerItem playerItemWithAsset:a];
	AVPlayerItemVideoOutput *out = [[AVPlayerItemVideoOutput alloc]
	    initWithPixelBufferAttributes:@{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)}];
	[item addOutput:out];
	AVPlayer *p = [AVPlayer playerWithPlayerItem:item];
	p.muted = YES;
	p.volume = 0;
	p.actionAtItemEnd = AVPlayerActionAtItemEndPause;
	[p play];
	int n = 0;
	double first_at = -1, last_pts = -1;
	CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
	long last_status = -1;
	while (CFAbsoluteTimeGetCurrent() - t0 < secs) {
		[[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
		if (item.status != last_status) {
			last_status = item.status;
			say(@"player: +%.2f s item status %ld%@", CFAbsoluteTimeGetCurrent() - t0, last_status,
			    item.error ? [NSString stringWithFormat:@", error %@", item.error] : @"");
		}
		CMTime now = [out itemTimeForHostTime:CACurrentMediaTime()];
		if ([out hasNewPixelBufferForItemTime:now]) {
			CMTime shown;
			CVPixelBufferRef pb = [out copyPixelBufferForItemTime:now itemTimeForDisplay:&shown];
			if (pb) {
				if (n++ == 0)
					first_at = CFAbsoluteTimeGetCurrent() - t0;
				last_pts = CMTimeGetSeconds(shown);
				CVPixelBufferRelease(pb);
			}
		}
		if (p.rate == 0 && n > 0 && CMTimeGetSeconds(p.currentTime) >= CMTimeGetSeconds(a.duration) - 0.05)
			break;
	}
	say(@"player: %d frames taken in %.2f s (the first after %.2f s, the last at %.3f s of the film); item status %ld, rate %.1f, "
	    @"time %.3f s, error %@",
	    n, CFAbsoluteTimeGetCurrent() - t0, first_at, last_pts, (long)item.status, p.rate, CMTimeGetSeconds(p.currentTime),
	    item.error ?: p.error);
	for (AVPlayerItemErrorLogEvent *ev in item.errorLog.events)
		say(@"player: error log: %ld %@ %@", (long)ev.errorStatusCode, ev.errorDomain, ev.errorComment);
	[p pause];
	return n > 0 ? 0 : 2;
}

// The file server: one request at a time is enough for one <video>; GET and HEAD, one byte range.
static void serve_one(int c, const char *dir)
{
	char req[4096];
	ssize_t n = 0, got;
	while (n < (ssize_t)sizeof(req) - 1 && (got = read(c, req + n, sizeof(req) - 1 - (size_t)n)) > 0) {
		n += got;
		req[n] = 0;
		if (strstr(req, "\r\n\r\n"))
			break;
	}
	req[n > 0 ? n : 0] = 0;
	char method[8] = "", name[256] = "";
	if (sscanf(req, "%7s /%255[^ ?]", method, name) < 1 || strstr(name, "..")) {
		dprintf(c, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		return;
	}
	if (!name[0])
		strcpy(name, "index.html");
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		say(@"serve: %s /%s -> 404", method, name);
		dprintf(c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		if (fd >= 0)
			close(fd);
		return;
	}
	long long a = 0, b = st.st_size - 1;
	int ranged = 0;
	const char *r = strcasestr(req, "\r\nRange: bytes=");
	if (r) {
		long long x = -1, y = -1;
		int k = sscanf(r + 15, "%lld-%lld", &x, &y);
		if (k >= 1 && x >= 0 && x < st.st_size) {
			ranged = 1;
			a = x;
			if (k == 2 && y >= x && y < st.st_size)
				b = y;
		}
	}
	const char *dot = strrchr(name, '.');
	const char *type = dot && !strcmp(dot, ".html") ? "text/html" : dot && !strcmp(dot, ".mp4") ? "video/mp4"
									       : dot && !strcmp(dot, ".mov") ? "video/quicktime"
													     : "application/octet-stream";
	say(@"serve: %s /%s bytes %lld-%lld of %lld%s", method, name, a, b, (long long)st.st_size, ranged ? " (range)" : "");
	if (ranged)
		dprintf(c, "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes %lld-%lld/%lld\r\n", a, b, (long long)st.st_size);
	else
		dprintf(c, "HTTP/1.1 200 OK\r\n");
	dprintf(c, "Content-Type: %s\r\nContent-Length: %lld\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
		type, b - a + 1);
	if (strcmp(method, "HEAD")) {
		char buf[65536];
		lseek(fd, a, SEEK_SET);
		for (long long left = b - a + 1; left > 0;) {
			ssize_t k = read(fd, buf, left < (long long)sizeof(buf) ? (size_t)left : sizeof(buf));
			if (k <= 0 || write(c, buf, (size_t)k) != k)
				break;
			left -= k;
		}
	}
	close(fd);
}

static int do_serve(const char *dir, int port, double secs)
{
	int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sa = {.sin_len = sizeof(sa), .sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) || listen(s, 8)) {
		say(@"serve: port %d: %s", port, strerror(errno));
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	say(@"serve: %s on 127.0.0.1:%d for %.0f s", dir, port, secs);
	CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
	while (CFAbsoluteTimeGetCurrent() - t0 < secs) {
		fd_set f;
		FD_ZERO(&f);
		FD_SET(s, &f);
		struct timeval tv = {1, 0};
		if (select(s + 1, &f, NULL, NULL, &tv) <= 0)
			continue;
		int c = accept(s, NULL, NULL);
		if (c < 0)
			continue;
		setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
		dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
		  serve_one(c, dir);
		  close(c);
		});
	}
	say(@"serve: over");
	return 0;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc == 3 && !strcmp(argv[1], "asset"))
			return [open_asset(argv[2]) tracksWithMediaType:AVMediaTypeVideo].count ? 0 : 2;
		if (argc == 3 && !strcmp(argv[1], "reader"))
			return do_reader(argv[2]);
		if (argc == 4 && !strcmp(argv[1], "player"))
			return do_player(argv[2], atof(argv[3]));
		if (argc == 5 && !strcmp(argv[1], "serve"))
			return do_serve(argv[2], atoi(argv[3]), atof(argv[4]));
		fprintf(stderr, "usage: avfprobe asset FILE | reader FILE | player FILE SECONDS | serve DIR PORT SECONDS\n");
		return 64;
	}
}
