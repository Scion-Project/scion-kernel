/* SPDX-License-Identifier: MIT-0 */
#include "pvr_service.h"

#include "mm_log.h"

#ifdef __APPLE__

#include <IOKit/IOKitLib.h>

static io_connect_t
pvr_service_connection(void *ctx)
{
	return (io_connect_t)(uintptr_t)ctx;
}

static uint32_t
pvr_service_call(void *ctx, enum pvr_user_call call, void *arg, size_t bytes)
{
	size_t back = bytes;

	return (uint32_t)IOConnectCallStructMethod(pvr_service_connection(ctx), (uint32_t)call, arg, bytes, arg, &back);
}

static void *
pvr_service_map(void *ctx, uint32_t type)
{
	const IOOptionBits how = kIOMapAnywhere | (type == PVR_USER_STATUS_TYPE ? kIOMapReadOnly : 0);
	mach_vm_address_t at = 0;
	mach_vm_size_t size = 0;

	return IOConnectMapMemory64(pvr_service_connection(ctx), type, mach_task_self(), &at, &size, how) == KERN_SUCCESS ? (void *)(uintptr_t)at : NULL;
}

static void
pvr_service_unmap(void *ctx, uint32_t type, void *cpu)
{
	(void)IOConnectUnmapMemory64(pvr_service_connection(ctx), type, mach_task_self(), (mach_vm_address_t)(uintptr_t)cpu);
}

static void
pvr_service_close(void *ctx)
{
	(void)IOServiceClose(pvr_service_connection(ctx));
}

bool
pvr_service_open(struct pvr_service *service)
{
	static const struct pvr_service_ops ops = { pvr_service_call, pvr_service_map, pvr_service_unmap, pvr_service_close };
	const io_service_t is = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(PVR_USER_SERVICE));
	io_connect_t connection = IO_OBJECT_NULL;
	kern_return_t why;

	if (is == IO_OBJECT_NULL) {
		mm_set_error(MM_DRIVER ": the kernel has no " PVR_USER_SERVICE);
		return false;
	}
	why = IOServiceOpen(is, mach_task_self(), 0, &connection);
	IOObjectRelease(is);
	if (why != KERN_SUCCESS) {
		mm_set_error(MM_DRIVER ": " PVR_USER_SERVICE " does not open: %#x", (unsigned)why);
		return false;
	}
	*service = (struct pvr_service){ &ops, (void *)(uintptr_t)connection };
	return true;
}

#else

bool
pvr_service_open(struct pvr_service *service)
{
	(void)service;
	mm_set_error(MM_DRIVER ": not supported: the phone's own GPU on another system");
	return false;
}

#endif
