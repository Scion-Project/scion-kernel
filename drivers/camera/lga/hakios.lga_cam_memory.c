/* SPDX-License-Identifier: MIT-0 */
/*
 * Memory the Pixel 10's camera front end writes its pictures to: each place in one physical piece, the kernel's own, below
 * the receiver's 2^36. The stock tree calls the block cache-coherent; whether that holds without the stock translation is
 * for a phone to tell (hakios_lga_cam_coherent()), so nothing here relies on it: a place is cleaned out of the caches
 * before the hardware gets it, and again before it is read. "Clean and invalidate" is right in both cases, because no
 * processor writes to a place while the hardware has it.
 *
 * Never given back: a receiver that did not stop must not find somebody else's memory there. Not run on a phone.
 */
#include <stdint.h>
#include <kern/kalloc.h>
#include <libkern/libkern.h>
#include <mach/vm_param.h>
#include <sys/hakios.xnu.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377 (ios-27): kmem_alloc_contig and its flags are declared here */
#include <vm/vm_kern_xnu.h>
#endif
#include "hakios.lga_cam_hw.h"
#include "hakios.lga_fe_judge.h"

#define CACHE_LINE      64u
#define LOOKED_AT       PAGE_SIZE       /* the piece kept in the caches to see whether the hardware's writes reach them */

static vm_offset_t place[LGA_FE_RING_MOST], records;
static uint32_t place_bytes;

static void
out_of_caches(vm_offset_t at, uint64_t bytes)
{
	__asm__ volatile ("dsb sy" : : : "memory");
	for (vm_offset_t line = at; line < at + bytes; line += CACHE_LINE) {
		__asm__ volatile ("dc civac, %0" : : "r" (line) : "memory");
	}
	__asm__ volatile ("dsb sy" : : : "memory");
}

static vm_offset_t
piece(vm_size_t bytes)
{
	vm_offset_t va = 0;
	return kmem_alloc_contig(kernel_map, &va, bytes, 0, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS ? va : 0;
}

static uint64_t
number(void *ctx __unused, unsigned slot)
{
	const vm_offset_t at = records + slot * LGA_FE_RECORD_BYTES;
	out_of_caches(at, LGA_FE_RECORD_BYTES);
	return *(volatile uint64_t *)at;
}

/* as stock leaves a record for the hardware: the head's number and the frame's first word all ones, the rest 0 */
static void
wipe(void *ctx __unused, unsigned slot)
{
	const vm_offset_t at = records + slot * LGA_FE_RECORD_BYTES;
	bzero((void *)at, LGA_FE_RECORD_BYTES);
	*(volatile uint64_t *)at = LGA_FE_NO_NUMBER;
	*(volatile uint32_t *)(at + 32) = ~0u;
	out_of_caches(at, LGA_FE_RECORD_BYTES);
}

const char *
hakios_lga_cam_memory(struct lga_fe_ring *ring, unsigned slots, uint32_t bytes)
{
	const uint32_t size = (uint32_t)round_page(bytes);
	if (slots > LGA_FE_RING_MOST || (place_bytes != 0 && size > place_bytes)) {
		return "the pictures' places are too few or too small";
	}
	if (records == 0) {
		records = piece(PAGE_SIZE);
	}
	place_bytes = place_bytes != 0 ? place_bytes : size;
	for (unsigned i = 0; i < slots; i++) {
		if (place[i] == 0) {
			place[i] = piece(place_bytes);
		}
		if (place[i] == 0 || records == 0) {
			return "no memory for the pictures in one piece";
		}
		ring->address[i] = kvtophys(place[i]);
		ring->record[i] = kvtophys(records) + i * LGA_FE_RECORD_BYTES;
		out_of_caches(place[i], place_bytes);
	}
	ring->slots = slots;
	ring->number = number;
	ring->wipe = wipe;
	return NULL;                    /* whether the receiver reaches it: lga_fe_output_fits() */
}

void
hakios_lga_cam_fill(unsigned slot, uint32_t bytes)
{
	uint16_t *p = (uint16_t *)place[slot];
	uint16_t sum = 0;
	for (uint32_t i = 0; i < bytes / 2; i++) {
		p[i] = LGA_FE_BEFORE;
	}
	out_of_caches(place[slot], bytes);
	for (uint32_t i = 0; i < LOOKED_AT / 2; i++) {  /* back in */
		sum ^= ((volatile uint16_t *)p)[i];
	}
	(void)sum;
}

bool
hakios_lga_cam_coherent(unsigned slot)
{
	const volatile uint16_t *p = (const volatile uint16_t *)place[slot];
	uint32_t old = 0;
	for (uint32_t i = 0; i < LOOKED_AT / 2; i++) {
		old += p[i] == LGA_FE_BEFORE;
	}
	return old < LOOKED_AT / 4;
}

const uint16_t *
hakios_lga_cam_pixels(unsigned slot, uint32_t bytes)
{
	out_of_caches(place[slot], bytes);
	return (const uint16_t *)place[slot];
}

uint16_t *
hakios_lga_cam_frames(uint32_t bytes)
{
	static vm_offset_t frames;
	static uint32_t got;
	if (frames == 0 && kmem_alloc(kernel_map, &frames, round_page(bytes), KMA_DATA | KMA_ZERO, VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
		got = bytes;
	}
	return frames != 0 && bytes <= got ? (uint16_t *)frames : NULL;
}
