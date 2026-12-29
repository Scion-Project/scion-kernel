/* SPDX-License-Identifier: MIT-0 */
/* pvr-compositor: scenes of layers that CoreAnimation draws once with this Mac's GPU and once with the Pixel 10's driver. */
#pragma once

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

enum { COMPOSITOR_SIDE = 512 };

/* puts its layers into the one it is given, which is black and COMPOSITOR_SIDE on both sides */
typedef void (^CompositorScene)(CALayer *root);
typedef NSDictionary<NSString *, CompositorScene> CompositorScenes;

CompositorScenes *compositor_plain_scenes(void);  /* scenes_plain.mm: what any program can ask of a layer */
CompositorScenes *compositor_media_scenes(void);  /* scenes_media.mm: videos, bitmaps of any kind, wide colours, particles */
CompositorScenes *compositor_filter_scenes(void); /* scenes_filters.mm: CoreAnimation's own filters and blends, as the system's interface uses them */
CompositorScenes *compositor_glass_scenes(void);  /* scenes_glass.mm: shapes as fields of distances, and Liquid Glass made of them */

/* layers.mm: what the scenes are made of */
id rgb(CGFloat r, CGFloat g, CGFloat b, CGFloat a); /* a CGColor in sRGB */
static inline CGColorRef
color(id c)
{
	return (__bridge CGColorRef)c;
}
CALayer *plain_box(CALayer *in, CGRect frame, id background);
id chessboard(int side); /* a CGImage: 8 x 8 fields of different colours and a light disc over them */
CALayer *wallpaper(CALayer *in);
id ca_filter(NSString *type, NSDictionary *values);
CALayer *backdrop(CALayer *in, CGRect frame, NSArray *filters); /* what is behind it, filtered */
NSValue *color_matrix(double k);

/* device.mm: the device CoreAnimation is given */
void compositor_pose(id<MTLDevice> device, long family); /* the Mac's GPU says it is Apple's family FAMILY at most */
void compositor_trace(id<MTLDevice> device, int how);    /* 1: what is asked of the device and made with it; 2: every draw too */
