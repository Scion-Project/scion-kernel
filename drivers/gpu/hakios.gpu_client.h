/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.gpu_client.h: what the two GPU user clients do alike, written once.
 *
 * HakiosGPU (the Adreno, hakios.gpu.cpp) and HakiosMali (the Mali, mali/hakios.mali.cpp) grew from one file: each has a
 * table of buffers a client names by handle, takes pages of the client's own as a buffer, and copies a client's pixels
 * to the panel for tests. Each had its own copy of that code, and a fix to one did not reach the other: the limit on
 * the pixels' size was in HakiosGPU for months before HakiosMali had it (scion-kernel #929). The copies are here now, so
 * a check added here is in both.
 *
 * What stays in each client: its buffer record (the two GPUs keep different things), how a buffer is entered into the
 * GPU's address space, its waits and its submissions, and every log line. The functions here take no lock: the caller
 * holds its own (gGPULock, gMaliLock) where its table is read.
 *
 * For a file that has included IOKit's headers (IOLib.h, IOMemoryDescriptor through IOUserClient.h) and declared
 * MiniIOMobileFramebufferShow().
 */
#ifndef HAKIOS_GPU_CLIENT_H
#define HAKIOS_GPU_CLIENT_H

/*
 * The slot of a handle, or NULL: handle n is table[n - 1], 0 is no handle, and a slot with no memory is free. B is the
 * client's buffer record; all it needs here is a `memory' pointer.
 */
template <typename B>
static inline B *
HakiosGPUClientSlot(B * table, uint32_t count, uint32_t handle)
{
	if (handle == 0 || handle > count || table[handle - 1].memory == NULL) {
		return NULL;
	}
	return &table[handle - 1];
}

/*
 * A free slot and its handle, looked for from *next on and round the table, so that a handle just freed is not the next
 * one given (a program that still names it then draws into nothing, not into someone's new buffer). NULL: the table is
 * full. *next is moved past the slot found.
 */
template <typename B>
static inline B *
HakiosGPUClientFreeSlot(B * table, uint32_t count, uint32_t * next, uint32_t * handle)
{
	for (uint32_t n = 0; n < count; n++) {
		uint32_t i = (*next + n) % count;

		if (table[i].memory == NULL) {
			*handle = i + 1;
			*next = i + 1;
			return &table[i];
		}
	}
	return NULL;
}

/*
 * Pages of the client's own, wired, as a memory descriptor: `size' bytes at `address' of `task', both whole pages, at
 * most `most' bytes. Wired for writing; where the client may only read them (a window server's view of another
 * program's backing store) for reading, and *readOnly says so: the GPU must then only read them.
 *   kIOReturnBadArgument  not whole pages, nothing, more than `most', or no task
 *   kIOReturnNoMemory     no descriptor
 *   kIOReturnVMError      the pages cannot be wired either way; *wired has IOKit's own code
 * On success *memory is prepared: the caller completes and releases it if it does not keep it.
 */
static inline IOReturn
HakiosGPUClientUserPages(task_t task, uint64_t address, uint64_t size, uint64_t most, IOMemoryDescriptor ** memory,
    bool * readOnly, IOReturn * wired)
{
	*memory = NULL;
	*readOnly = false;
	*wired = kIOReturnNoMemory;
	if ((address & PAGE_MASK) || (size & PAGE_MASK) || size == 0 || size > most || task == NULL) {
		return kIOReturnBadArgument;
	}
	for (int pass = 0; pass < 2; pass++) {
		IOMemoryDescriptor * m = IOMemoryDescriptor::withAddressRange(address, size,
		    pass == 0 ? kIODirectionInOut : kIODirectionOut, task);

		if (m == NULL) {
			return kIOReturnNoMemory;
		}
		*wired = m->prepare();
		if (*wired == kIOReturnSuccess) {
			*memory = m;
			*readOnly = pass == 1;
			return kIOReturnSuccess;
		}
		m->release();
	}
	return kIOReturnVMError;
}

/*
 * A client's pixels (32 bits each, blue first; `rowBytes' a row) copied in and shown on the panel, for tests.
 * rowBytes is the caller's: without `most' one call could ask for terabytes of wired memory.
 *   kIOReturnBadArgument  no picture, one over 4096 a side, rows shorter than their pixels, or more than `most' bytes
 *   kIOReturnNoMemory     no memory for the copy
 *   kIOReturnVMError      the client's pixels cannot be read
 */
static inline IOReturn
HakiosGPUClientShow(uint64_t pixels, uint32_t width, uint32_t height, uint32_t rowBytes, uint64_t most)
{
	uint64_t size = (uint64_t) rowBytes * height;
	IOReturn ret = kIOReturnSuccess;
	uint8_t * copy;

	if (width == 0 || width > 4096 || height == 0 || height > 4096 || rowBytes < 4 * width || size > most) {
		return kIOReturnBadArgument;
	}
	copy = (uint8_t *) IOMallocData(size);
	if (copy == NULL) {
		return kIOReturnNoMemory;
	}
	if (copyin((user_addr_t) pixels, copy, size) != 0) {
		ret = kIOReturnVMError;
	} else {
		MiniIOMobileFramebufferShow(copy, width, height, rowBytes);
	}
	IOFreeData(copy, size);
	return ret;
}

#endif /* HAKIOS_GPU_CLIENT_H */
