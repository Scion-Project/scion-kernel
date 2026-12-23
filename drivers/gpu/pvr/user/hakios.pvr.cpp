/* SPDX-License-Identifier: MIT-0 */
/*
 * HakiosPVR: a PowerVR core for programs to draw and compute with. hakios.pvr_user.h is what a program sees of it, and
 * this file is only the way there: one connection of the device's (hakios.pvr_device.h) for every open service, a
 * program's structures copied in and out, and memory, which is IOKit's here.
 *
 * Who may open it: whoever asks, as with the Adreno and the Mali. The window server's process does not run as root. What
 * a connection can reach on the GPU is what it was given here and nothing else, so there is nothing to ask for.
 *
 * Caches: the GPU reads and writes memory and is taken not to look into the processors' caches (no phone has shown yet
 * that it does). New memory is mapped without one unless the program wants it otherwise. Memory that was somebody's
 * before, a program's own pages or a surface's, is written back whole when it comes: a line of it that is written out
 * later would land on what the GPU drew, and until then the GPU would see whatever was in that memory before. From then
 * on it is PVR_USER_SYNC.
 *
 * Not one lock here: the device has its own, and IOKit keeps a connection there for as long as a call of it runs.
 *
 * Status: compiled, and never run on a phone.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <mach/vm_param.h>
#include <sys/errno.h>
#include <sys/systm.h>

extern "C" {
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);      /* osfmk/arm64/caches_asm.s */
vm_offset_t phystokv(uint64_t pa);                              /* the kernel's alias of memory */
boolean_t pmap_valid_address(uint64_t addr);                    /* memory the kernel manages, which has that alias */
void pmap_set_cache_attributes(ppnum_t page, unsigned int attributes);
void MiniIOMobileFramebufferShow(const uint8_t * pixels, uint32_t width, uint32_t height, uint32_t rowBytes);
}

#include "hakios.gpu_client.h"          /* the client's own pages: as with the Adreno and the Mali */
#include "hakios.pvr_device.h"
#include "hakios.pvr_surface.h"

#if __has_include("SweetSurface.h")     /* the iOS 27 fork: small daemons that draw get more memory before they are killed */
extern "C" void sweet_memstat_gpu_client(struct proc * p);      /* bsd/kern/kern_memorystatus.c */
extern "C" void * get_bsdtask_info(task_t task);
static void
pvr_client_limits(task_t task)
{
	struct proc * p = static_cast<struct proc *>(get_bsdtask_info(task));

	if (p != NULL) {
		sweet_memstat_gpu_client(p);
	}
}
#else
static void
pvr_client_limits(task_t task __unused)
{
}
#endif

#define PVR_ONE_MOST    (1ull << 30)    /* bytes of one piece of memory; all of a connection's are the device's to count */

/* -- memory -- */

/*
 * New memory. Its pages can have had another kind of mapping than the rest of the kernel's memory (without a cache), and
 * keep that when they are free: whoever got one next would have memory on which atomic instructions fault. So they are
 * made ordinary again when nobody has them mapped any more, which is when this goes.
 */
class HakiosPVRBuffer : public IOBufferMemoryDescriptor
{
	OSDeclareDefaultStructors(HakiosPVRBuffer);

	uint64_t fCounted;                      /* bytes in gPVRBufferBytes; 0: it never got its memory */

public:
	static HakiosPVRBuffer * make(uint64_t size, IOOptionBits cache);
	virtual void free(void) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosPVRBuffer, IOBufferMemoryDescriptor);

/* all there are, or are being made: at most a third of the phone's memory, as none can be taken back while the programs live */
static SInt64 gPVRBufferBytes;

HakiosPVRBuffer *
HakiosPVRBuffer::make(uint64_t size, IOOptionBits cache)
{
	HakiosPVRBuffer * b;

	/* counted before it is there: of two that ask at once the second sees the first's */
	if ((uint64_t) OSAddAtomic64((SInt64) size, &gPVRBufferBytes) + size > max_mem / 3) {
		(void)OSAddAtomic64(-(SInt64) size, &gPVRBufferBytes);
		return NULL;
	}
	b = OSTypeAlloc(HakiosPVRBuffer);
	if (b != NULL && b->initWithPhysicalMask(kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared | cache, size, PAGE_SIZE, 0)) {
		b->fCounted = size;
		return b;
	}
	OSSafeReleaseNULL(b);
	(void)OSAddAtomic64(-(SInt64) size, &gPVRBufferBytes);
	return NULL;
}

void
HakiosPVRBuffer::free(void)
{
	for (uint64_t off = 0; off < fCounted; off += PAGE_SIZE) {
		const addr64_t page = getPhysicalSegment(off, NULL, kIOMemoryMapperNone);

		if (page != 0) {
			pmap_set_cache_attributes((ppnum_t) atop_64(page), 0);
		}
	}
	(void)OSAddAtomic64(-(SInt64) fCounted, &gPVRBufferBytes);
	IOBufferMemoryDescriptor::free();
}

/* what the device has of a piece of memory. Counted, as a call may be at work with it when the program frees it */
struct pvr_held {
	struct hakios_pvr_memory memory;        /* first: the device knows only this */
	SInt32 users;
	IOMemoryDescriptor * pages;
	bool wired;                             /* here, with prepare(): not our own memory */
	IOOptionBits cache;                     /* of a program's mapping */
};

static struct pvr_held *
pvr_held_of(struct hakios_pvr_memory * m)
{
	return reinterpret_cast<struct pvr_held *>(m);
}

static uint64_t
pvr_held_where(struct hakios_pvr_memory * m, uint64_t off, uint64_t * len)
{
	IOByteCount bytes = 0;
	const addr64_t page = pvr_held_of(m)->pages->getPhysicalSegment(off, &bytes, kIOMemoryMapperNone);

	*len = bytes & ~(uint64_t) PAGE_MASK;
	return page;
}

static void
pvr_held_keep(struct hakios_pvr_memory * m)
{
	OSIncrementAtomic(&pvr_held_of(m)->users);
}

static void
pvr_held_drop(struct hakios_pvr_memory * m)
{
	struct pvr_held * h = pvr_held_of(m);

	if (OSDecrementAtomic(&h->users) != 1) {
		return;
	}
	if (h->wired) {
		h->pages->complete();
	}
	h->pages->release();
	IOFreeType(h, struct pvr_held);
}

/* takes `pages` as they are: a reference, and one prepare() where `wired`. surface: whose they are, or 0 */
static struct hakios_pvr_memory *
pvr_held_make(IOMemoryDescriptor * pages, bool wired, IOOptionBits cache, uint32_t surface)
{
	struct pvr_held * h = IOMallocType(struct pvr_held);

	h->memory.where = pvr_held_where;
	h->memory.back = pvr_held_drop;
	h->memory.surface = surface;
	h->users = 1;
	h->pages = pages;
	h->wired = wired;
	h->cache = cache;
	return &h->memory;
}

/*
 * Lines written back and dropped, page by page through the kernel's alias, which reaches every other mapping's lines. Not
 * with performOperation(): for much memory that empties the cache by its sets, which other processors' caches do not see
 */
static void
pvr_flush(IOMemoryDescriptor * pages, uint64_t off, uint64_t size)
{
	while (size != 0) {
		IOByteCount len = 0;
		const addr64_t at = pages->getPhysicalSegment(off, &len, kIOMemoryMapperNone);
		uint64_t n = PAGE_SIZE - (at & PAGE_MASK);

		n = n < size ? n : size;
		if (at == 0 || len == 0) {
			return;
		}
		n = n < len ? n : len;
		if (pmap_valid_address(at)) {
			FlushPoC_DcacheRegion(phystokv(at), n);
		}
		off += n;
		size -= n;
	}
}

static IOReturn
pvr_answer(int why)
{
	switch (why) {
	case 0:
		return kIOReturnSuccess;
	case EINVAL:
		return kIOReturnBadArgument;
	case ENOMEM:
		return kIOReturnNoMemory;
	case EINTR:
		return kIOReturnAborted;
	case ETIMEDOUT:
		return kIOReturnTimeout;
	default:
		return kIOReturnOffline;
	}
}

/* -- the service -- */

class HakiosPVR : public IOService
{
	OSDeclareDefaultStructors(HakiosPVR);
};

OSDefineMetaClassAndStructors(HakiosPVR, IOService);

void
hakios_pvr_publish(void)
{
	IOService * provider = IOService::getPlatform();
	HakiosPVR * gpu = OSTypeAlloc(HakiosPVR);

	if (gpu == NULL || provider == NULL || !gpu->init() || !gpu->attach(provider)) {
		OSSafeReleaseNULL(gpu);
		IOLog("HakiosPVR: cannot create the service\n");
		return;
	}
	gpu->setName(PVR_USER_SERVICE);
	gpu->setProperty(kIOUserClientClassKey, "HakiosPVRUserClient");
	if (gpu->start(provider)) {
		gpu->registerService();
		IOLog("HakiosPVR: the GPU is there for programs\n");
	} else {
		gpu->detach(provider);
		IOLog("HakiosPVR: the service did not start\n");
	}
	gpu->release();
}

/* -- one connection -- */

union pvr_call {
	struct pvr_user_info info;
	struct pvr_user_memory memory;
	struct pvr_user_surface surface;
	struct pvr_user_handle handle;
	struct pvr_user_sync sync;
	struct pvr_user_job job;
	struct pvr_user_wait wait;
	struct pvr_user_written written;
	struct pvr_user_drawn drawn;
};

/* 0: there is no such call */
static uint32_t
pvr_call_size(uint32_t selector)
{
	switch (selector) {
	case PVR_USER_INFO:
		return sizeof(struct pvr_user_info);
	case PVR_USER_MEMORY:
		return sizeof(struct pvr_user_memory);
	case PVR_USER_SURFACE:
		return sizeof(struct pvr_user_surface);
	case PVR_USER_FREE:
		return sizeof(struct pvr_user_handle);
	case PVR_USER_SYNC:
		return sizeof(struct pvr_user_sync);
	case PVR_USER_SUBMIT:
		return sizeof(struct pvr_user_job);
	case PVR_USER_WAIT:
		return sizeof(struct pvr_user_wait);
	case PVR_USER_WRITTEN:
		return sizeof(struct pvr_user_written);
	case PVR_USER_DRAWN:
		return sizeof(struct pvr_user_drawn);
	default:
		return 0;
	}
}

class HakiosPVRUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(HakiosPVRUserClient);

	task_t                          fTask;
	struct hakios_pvr_connection *  fConnection;
	HakiosPVRBuffer *               fStatus;

	IOReturn newMemory(struct pvr_user_memory * r);
	IOReturn ownPages(struct pvr_user_memory * r);
	IOReturn surface(struct pvr_user_surface * r);
	IOReturn sync(const struct pvr_user_sync * r);
	IOReturn call(uint32_t selector, union pvr_call * r);

public:
	virtual bool initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch * dispatch,
	    OSObject * target, void * reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosPVRUserClient, IOUserClient);

bool
HakiosPVRUserClient::initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties)
{
	if (type != 0 || !IOUserClient::initWithTask(owningTask, securityID, type, properties)) {
		return false;
	}
	fTask = owningTask;
	/* iOS 27: no right is asked for, and IOKit's lock is not: a call that waits would hold up all others of the program */
#ifdef kIOUserClientEntitlementsKey
	setProperty(kIOUserClientEntitlementsKey, kOSBooleanFalse);
#endif
#ifdef kIOUserClientDefaultLockingKey
	setProperty(kIOUserClientDefaultLockingKey, kOSBooleanFalse);
#endif
	fStatus = HakiosPVRBuffer::make(PAGE_SIZE, 0);
	if (fStatus == NULL) {
		return false;
	}
	bzero(fStatus->getBytesNoCopy(), PAGE_SIZE);
	pvr_client_limits(owningTask);
	return hakios_pvr_open(static_cast<struct pvr_user_status *>(fStatus->getBytesNoCopy()), &fConnection) == 0;
}

/* the program closed it, or died: its jobs and memory go now, and this once no call of it runs */
IOReturn
HakiosPVRUserClient::clientClose(void)
{
	if (fConnection != NULL) {
		hakios_pvr_close(fConnection);
	}
	terminate();
	return kIOReturnSuccess;
}

void
HakiosPVRUserClient::free(void)
{
	if (fConnection != NULL) {
		hakios_pvr_close(fConnection);
		hakios_pvr_drop(fConnection);
	}
	OSSafeReleaseNULL(fStatus);
	IOUserClient::free();
}

/*
 * Only memory made here is mapped. Own pages and surfaces are mapped already where the program can use them, and a program
 * chooses how a mapping is cached, which on ARM is a property of the page: one without a cache would change it for
 * everybody who has that page.
 */
IOReturn
HakiosPVRUserClient::clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory)
{
	struct hakios_pvr_memory * m;
	struct pvr_held * h;

	*memory = NULL;
	if (type == PVR_USER_STATUS_TYPE) {
		fStatus->retain();
		*memory = fStatus;
		*options = kIOMapReadOnly;
		return kIOReturnSuccess;
	}
	m = hakios_pvr_keep(fConnection, type, pvr_held_keep);
	if (m == NULL) {
		return kIOReturnBadArgument;
	}
	h = pvr_held_of(m);
	if (!h->wired) {
		h->pages->retain();
		*memory = h->pages;
		*options = h->cache;
	}
	pvr_held_drop(m);
	return *memory != NULL ? kIOReturnSuccess : kIOReturnNotPermitted;
}

IOReturn
HakiosPVRUserClient::newMemory(struct pvr_user_memory * r)
{
	const IOOptionBits cache = (r->flags & PVR_USER_CACHED) != 0 ? 0 : kIOMapWriteCombineCache;
	HakiosPVRBuffer * b;

	if (r->pages != 0 || r->size == 0 || r->size > PVR_ONE_MOST) {
		return kIOReturnBadArgument;
	}
	r->size = round_page_64(r->size);
	b = HakiosPVRBuffer::make(r->size, cache);
	if (b == NULL) {
		return kIOReturnNoMemory;
	}
	/* nothing of it in a cache from before, then zeros, and those out of the cache too where there is one */
	pvr_flush(b, 0, r->size);
	bzero(b->getBytesNoCopy(), r->size);
	if (cache == 0) {
		pvr_flush(b, 0, r->size);
	}
	return pvr_answer(hakios_pvr_add(fConnection, r->heap, r->size, (r->flags & PVR_USER_READ_ONLY) != 0, pvr_held_make(b, false, cache, 0),
	           &r->handle, &r->gpu));
}

/* pages the program may only read are the GPU's to read only as well */
IOReturn
HakiosPVRUserClient::ownPages(struct pvr_user_memory * r)
{
	IOMemoryDescriptor * pages;
	bool readOnly;
	IOReturn wired, ret;

	if (r->heap != PVR_USER_GENERAL) {
		return kIOReturnBadArgument;
	}
	ret = HakiosGPUClientUserPages(fTask, r->pages, r->size, PVR_ONE_MOST, &pages, &readOnly, &wired);
	if (ret != kIOReturnSuccess) {
		return ret;
	}
	pvr_flush(pages, 0, r->size);
	return pvr_answer(hakios_pvr_add(fConnection, r->heap, r->size, readOnly || (r->flags & PVR_USER_READ_ONLY) != 0,
	           pvr_held_make(pages, true, 0, 0), &r->handle, &r->gpu));
}

IOReturn
HakiosPVRUserClient::surface(struct pvr_user_surface * r)
{
	HakiosPVRSurface s;
	IOReturn ret = HakiosPVRSurfaceCopy(r->surface, &s);

	if (ret != kIOReturnSuccess) {
		return ret;
	}
	r->size = s.memory->getLength();
	if (r->size == 0 || (r->size & PAGE_MASK) != 0) {
		s.memory->release();
		return kIOReturnUnsupported;
	}
	ret = s.memory->prepare();
	if (ret != kIOReturnSuccess) {
		s.memory->release();
		return ret;
	}
	pvr_flush(s.memory, 0, r->size);
	r->offset = s.offset;
	r->stride = s.stride;
	r->width = s.width;
	r->height = s.height;
	r->format = s.format;
	r->planes = s.planes;
	return pvr_answer(hakios_pvr_add(fConnection, PVR_USER_GENERAL, r->size, (s.memory->getDirection() & kIODirectionIn) == 0,
	           pvr_held_make(s.memory, true, 0, r->surface), &r->handle, &r->gpu));
}

IOReturn
HakiosPVRUserClient::sync(const struct pvr_user_sync * r)
{
	struct hakios_pvr_memory * m = hakios_pvr_keep(fConnection, r->handle, pvr_held_keep);
	IOReturn ret = kIOReturnBadArgument;

	if (m == NULL) {
		return ret;
	}
	const uint64_t size = pvr_held_of(m)->pages->getLength();
	if (r->offset <= size && r->size <= size - r->offset) {
		pvr_flush(pvr_held_of(m)->pages, r->offset, r->size);
		ret = kIOReturnSuccess;
	}
	pvr_held_drop(m);
	return ret;
}

/* r: the kernel's copy, which goes back to the program after a success */
IOReturn
HakiosPVRUserClient::call(uint32_t selector, union pvr_call * r)
{
	switch (selector) {
	case PVR_USER_INFO:
		if (r->info.version != PVR_USER_VERSION) {
			return kIOReturnUnsupported;
		}
		hakios_pvr_info(&r->info);
		return kIOReturnSuccess;
	case PVR_USER_MEMORY:
		if ((r->memory.flags & ~(PVR_USER_READ_ONLY | PVR_USER_CACHED | PVR_USER_OWN_PAGES)) != 0) {
			return kIOReturnBadArgument;
		}
		return (r->memory.flags & PVR_USER_OWN_PAGES) != 0 ? ownPages(&r->memory) : newMemory(&r->memory);
	case PVR_USER_SURFACE:
		return surface(&r->surface);
	case PVR_USER_FREE:
		return pvr_answer(hakios_pvr_free(fConnection, r->handle.handle));
	case PVR_USER_SYNC:
		return sync(&r->sync);
	case PVR_USER_SUBMIT:
		return pvr_answer(hakios_pvr_submit(fConnection, &r->job));
	case PVR_USER_WAIT:
		return pvr_answer(hakios_pvr_wait(fConnection, &r->wait));
	case PVR_USER_WRITTEN:
		return pvr_answer(hakios_pvr_written(fConnection, &r->written));
	default:                        /* PVR_USER_DRAWN: externalMethod() knows no other */
		r->drawn.state = hakios_pvr_drawn(fConnection, r->drawn.surface, r->drawn.ns) ? PVR_USER_DONE : PVR_USER_NOT_YET;
		return kIOReturnSuccess;
	}
}

IOReturn
HakiosPVRUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * args, IOExternalMethodDispatch * dispatch __unused,
    OSObject * target __unused, void * reference __unused)
{
	const uint32_t size = pvr_call_size(selector);
	union pvr_call r;
	IOReturn ret;

	if (size == 0) {
		return kIOReturnUnsupported;
	}
	/* a large structure comes as a descriptor, with nothing at structureInput: none of these is that large */
	if (args->structureInput == NULL || args->structureInputSize != size || args->structureOutput == NULL || args->structureOutputSize != size) {
		return kIOReturnBadArgument;
	}
	bzero(&r, sizeof(r));
	bcopy(args->structureInput, &r, size);
	ret = call(selector, &r);
	if (ret == kIOReturnSuccess) {
		bcopy(&r, args->structureOutput, size);
	}
	return ret;
}
