/* SPDX-License-Identifier: MIT-0 */
/*
 * An IOSurface's memory for the GPU, whichever class keeps surfaces in this kernel: SweetSurface in the iOS 27 fork,
 * MiniIOSurface in the iOS 16.5 one. For hakios.pvr.cpp, behind IOKit's headers.
 */
#ifndef _HAKIOS_PVR_SURFACE_H_
#define _HAKIOS_PVR_SURFACE_H_

struct HakiosPVRSurface {
	IOMemoryDescriptor * memory;            /* the caller's to release; its pixels may start behind its beginning */
	uint32_t offset, stride, width, height, format, planes;
};

#if __has_include("SweetSurface.h")
#include "SweetSurface.h"

static inline IOReturn
HakiosPVRSurfaceCopy(uint32_t surface, HakiosPVRSurface * out)
{
	SweetSurface * s = sweet_surface_copy(surface);

	if (s == NULL || s->memory == NULL) {
		OSSafeReleaseNULL(s);
		return kIOReturnNotFound;
	}
	*out = (HakiosPVRSurface){ s->memory, s->offset, s->bytesPerRow, s->width, s->height, s->pixelFormat, s->planeCount };
	out->memory->retain();
	s->release();
	return kIOReturnSuccess;
}
#else
#include <IOKit/IOSubMemoryDescriptor.h>
#include "MiniIOSurface.h"

static inline IOReturn
HakiosPVRSurfaceCopy(uint32_t surface, HakiosPVRSurface * out)
{
	MiniIOSurface * s = MiniIOSurfaceCopy(surface);
	IOReturn ret = kIOReturnSuccess;

	if (s == NULL) {
		return kIOReturnNotFound;
	}
	*out = (HakiosPVRSurface){ NULL, (uint32_t) s->info.offset, (uint32_t) s->info.bytesPerRow, (uint32_t) s->info.width,
		(uint32_t) s->info.height, s->info.pixelFormat, (uint32_t) s->info.planeCount };
	if (s->client != NULL) {                /* a program's own memory with a surface around it: not whole pages */
		ret = kIOReturnUnsupported;
	} else {
		/* the first page of its memory is the state programs share, unless the display's own memory has the pixels */
		out->memory = s->scan != NULL ? IOSubMemoryDescriptor::withSubRange(s->scan, 0, round_page_64(s->info.allocSize), kIODirectionInOut) :
		    IOSubMemoryDescriptor::withSubRange(s->memory, PAGE_SIZE, round_page_64(s->info.allocSize), kIODirectionInOut);
		ret = out->memory == NULL ? kIOReturnNoMemory : kIOReturnSuccess;
	}
	MiniIOSurfaceDrop(s);
	return ret;
}
#endif

#endif /* _HAKIOS_PVR_SURFACE_H_ */
