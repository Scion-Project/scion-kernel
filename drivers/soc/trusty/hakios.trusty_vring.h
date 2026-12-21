/*
 * The two queues between this kernel and Trusty's message device, and the table Trusty describes the device with,
 * in plain C with no kernel headers (tools/trusty_test.c runs them against a model).
 *
 * Trusty offers its devices as a remoteproc resource table: one of them is the message device (virtio id 13, two
 * queues: 0 carries Trusty's messages to this side, 1 this side's to Trusty). A queue is a split virtqueue as virtio
 * 1.0 lays it out in one piece of memory: a table of buffers, the ring of those offered, and the ring of those
 * Trusty has finished with. A buffer is named by its FF-A handle where a virtio device would have its address.
 *
 *   trusty_rsc_ipc()        where the message device is in a resource table, 0 if it has none that is sound
 *   trusty_vq_used_off()    where a queue's used ring starts, and trusty_vq_bytes() the queue's size
 *   trusty_vq_add()         a buffer offered
 *   trusty_vq_pop()         the next buffer Trusty finished with, if any
 *
 * Trusty runs only when called and this side calls from one CPU, so nothing here races; the barriers are for the
 * memory to be written before the call.
 *
 * Sources: virtio 1.0 (the split virtqueue), Linux's remoteproc.h resource table (the layout as Trusty's own
 * trusty_virtio headers, MIT, repeat it), and the Pixel 10 Pro port's client (blazer_aoc.c, MIT; see NOTICE).
 */
#ifndef _HAKIOS_TRUSTY_VRING_H_
#define _HAKIOS_TRUSTY_VRING_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.trusty_le.h"

/* the resource table */
#define TRUSTY_RSC_VERSION      1u
#define TRUSTY_RSC_MAX          16u             /* entries looked through */
#define TRUSTY_RSC_HDR          16u             /* version, count, two reserved words; then an offset an entry */
#define TRUSTY_RSC_VDEV         3u              /* an entry's type */
#define TRUSTY_VDEV_IPC         13u             /* VIRTIO_ID_TRUSTY_IPC */
/* a device's entry after its type word */
#define TRUSTY_VDEV_ID          0u
#define TRUSTY_VDEV_NOTIFY      4u
#define TRUSTY_VDEV_GFEATURES   12u
#define TRUSTY_VDEV_CONFIG_LEN  16u
#define TRUSTY_VDEV_STATUS      20u
#define TRUSTY_VDEV_QUEUES      21u             /* how many: two */
#define TRUSTY_VDEV_QUEUE0      24u
#define TRUSTY_VDEV_QUEUE       20u             /* each: handle's low word, align, num, notify id, handle's high word */
#define TRUSTY_VDEV_SIZE        (TRUSTY_VDEV_QUEUE0 + 2u * TRUSTY_VDEV_QUEUE)
#define TRUSTY_VDEV_OK          7u              /* ACKNOWLEDGE | DRIVER | DRIVER_OK */

#define TRUSTY_VQ_DESC          16u             /* a buffer: handle, length, flags, next */
#define TRUSTY_VQ_WRITE         2u              /* VRING_DESC_F_WRITE: Trusty writes this buffer */
#define TRUSTY_VQ_MAX           256u

struct trusty_vq {
	uint8_t *base;
	uint32_t num, align, notify, used_off;
	uint16_t avail_idx, last_used;
};

static inline uint32_t
trusty_rsc_ipc(const uint8_t *d, uint32_t size)
{
	uint32_t n;

	if (size < TRUSTY_RSC_HDR || trusty_g32(d) != TRUSTY_RSC_VERSION) {
		return 0;
	}
	n = trusty_g32(d + 4);
	if (n > TRUSTY_RSC_MAX || TRUSTY_RSC_HDR + n * 4 > size) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t off = trusty_g32(d + TRUSTY_RSC_HDR + i * 4);
		const uint8_t *v;

		if (off > size || size - off < 4 + TRUSTY_VDEV_SIZE) {
			continue;
		}
		v = d + off + 4;
		if (trusty_g32(d + off) == TRUSTY_RSC_VDEV && trusty_g32(v + TRUSTY_VDEV_ID) == TRUSTY_VDEV_IPC &&
		    v[TRUSTY_VDEV_QUEUES] == 2 && trusty_g32(v + TRUSTY_VDEV_CONFIG_LEN) <= size - off - 4 - TRUSTY_VDEV_SIZE) {
			return off + 4;
		}
	}
	return 0;
}

/* num and align: powers of two, num at most TRUSTY_VQ_MAX. */
static inline bool
trusty_vq_sound(uint32_t num, uint32_t align)
{
	return num != 0 && num <= TRUSTY_VQ_MAX && (num & (num - 1)) == 0 && align != 0 && (align & (align - 1)) == 0 &&
	       align <= 65536;
}

static inline uint32_t
trusty_vq_used_off(uint32_t num, uint32_t align)
{
	return (num * TRUSTY_VQ_DESC + 2 * (3 + num) + align - 1) & ~(align - 1);
}

static inline uint32_t
trusty_vq_bytes(uint32_t num, uint32_t align)
{
	return trusty_vq_used_off(num, align) + 6 + 8 * num;
}

static inline void
trusty_vq_add(struct trusty_vq *q, uint16_t desc, uint64_t handle, uint32_t len, uint16_t flags)
{
	uint8_t *d = q->base + (uint32_t)desc * TRUSTY_VQ_DESC, *avail = q->base + q->num * TRUSTY_VQ_DESC;

	trusty_p64(d, handle);
	trusty_p32(d + 8, len);
	trusty_p16(d + 12, flags);
	trusty_p16(d + 14, 0);
	trusty_p16(avail + 4 + 2 * (q->avail_idx % q->num), desc);
	__sync_synchronize();
	q->avail_idx++;
	trusty_p16(avail + 2, q->avail_idx);
	__sync_synchronize();
}

static inline uint16_t
trusty_vq_used_idx(const struct trusty_vq *q)
{
	__sync_synchronize();
	return trusty_g16(q->base + q->used_off + 2);
}

static inline bool
trusty_vq_pop(struct trusty_vq *q, uint32_t *id, uint32_t *len)
{
	const uint8_t *e;

	if (q->last_used == trusty_vq_used_idx(q)) {
		return false;
	}
	e = q->base + q->used_off + 4 + (uint32_t)(q->last_used % q->num) * 8;
	*id = trusty_g32(e);
	*len = trusty_g32(e + 4);
	q->last_used++;
	return true;
}

#endif
