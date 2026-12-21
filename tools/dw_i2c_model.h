// SPDX-License-Identifier: MIT-0
/*
 * A model of the DesignWare I2C master for tools/dw_i2c_test.c (and for the tests of the drivers above it): the
 * block with FIFOs of a given depth in front of one device with 256 registers (a byte written first is the register's
 * number; each byte after it, written or read, is the next register). Bytes go over the wire only while time passes
 * (the driver's wait), a few at a time or none, as on a real bus, where a byte takes far longer than a register
 * access. The model writes down what was on the wire and counts what a real block or bus would not forgive.
 */
#ifndef _DW_I2C_MODEL_H_
#define _DW_I2C_MODEL_H_

#include <stdio.h>
#include <string.h>
#include "hakios.dw_i2c.h"

#define M_FIFO_MAX 64

struct i2c_model {
	/* what there is */
	bool there;                     /* false: every register reads as zero */
	uint32_t clock_hz, tx_depth, rx_depth, spike;
	uint32_t dev_addr;              /* 0: no device */
	uint8_t reg[256];
	int refuse_after;               /* the device refuses the byte after this many accepted in a message; -1: never */
	int short_read;                 /* the bus stops after this many bytes read; -1: never */
	unsigned pace;                  /* bytes per wait: 0 to pace by chance; 0: nothing ever moves */
	bool stuck_busy, stuck_on, lose_bus;
	uint32_t seed;
	/* the block */
	uint32_t con, tar, ss_h, ss_l, fs_h, fs_l, hold, mask, raw, source;
	bool enabled, in_message, reading, pointer_next;
	uint16_t txq[M_FIFO_MAX];
	uint8_t rxq[M_FIFO_MAX];
	uint32_t ntx, nrx, accepted, read_bytes;
	uint8_t pointer;
	/* seen */
	char wire[2048];                /* "S 63W 0c Sr 63R =02 P" */
	unsigned late_config, cmd_while_off, tx_overflow, rx_lost, empty_mid_message, unmasked, device_writes;
	uint32_t writes;                /* register writes of any kind */
	uint64_t waited;
	uint32_t hz_seen, high_ns, low_ns, hold_ns;
};

static inline uint32_t
m_rnd(struct i2c_model *m)
{
	m->seed = m->seed * 1664525u + 1013904223u;
	return m->seed >> 8;
}

static inline void
m_wire(struct i2c_model *m, const char *fmt, uint32_t v)
{
	size_t n = strlen(m->wire);
	snprintf(m->wire + n, sizeof(m->wire) - n, fmt, v);
}

static inline void
m_text(struct i2c_model *m, const char *text)
{
	size_t n = strlen(m->wire);
	snprintf(m->wire + n, sizeof(m->wire) - n, "%s", text);
}

static inline void
m_abort(struct i2c_model *m, uint32_t source)
{
	m->ntx = 0;
	m->source |= source;
	m->raw |= DW_I2C_INTR_TX_ABRT | DW_I2C_INTR_STOP_DET;
	m->in_message = false;
	m_text(m, "P");
}

/* one command from the FIFO onto the wire */
static inline void
m_step(struct i2c_model *m)
{
	uint16_t cmd = m->txq[0];
	bool read = (cmd & DW_I2C_CMD_READ) != 0;
	memmove(m->txq, m->txq + 1, --m->ntx * sizeof(m->txq[0]));
	if (!m->in_message || (cmd & DW_I2C_CMD_RESTART) || read != m->reading) {
		m_wire(m, m->in_message ? "Sr %02x" : "S %02x", m->tar);
		m_text(m, read ? "R " : "W ");
		m->in_message = true;
		m->reading = read;
		m->accepted = 0;
		m->pointer_next = !read;
		if (m->lose_bus) {
			m_abort(m, DW_I2C_ABRT_LOST);
			return;
		}
		if (m->dev_addr == 0 || m->tar != m->dev_addr) {
			m_abort(m, DW_I2C_ABRT_NO_ADDR);
			return;
		}
	}
	if (read) {
		uint8_t v = m->reg[m->pointer++];
		m_wire(m, "=%02x ", v);
		if (m->nrx < m->rx_depth) {
			m->rxq[m->nrx++] = v;
		} else {
			m->rx_lost++;
			m->raw |= DW_I2C_INTR_RX_OVER;
		}
		m->read_bytes++;
		if (m->short_read >= 0 && (int)m->read_bytes >= m->short_read) {
			m->ntx = 0;
			m->in_message = false;
			m->raw |= DW_I2C_INTR_STOP_DET;
			m_text(m, "P");
			return;
		}
	} else {
		if (m->refuse_after >= 0 && (int)m->accepted >= m->refuse_after) {
			m_wire(m, "%02x! ", cmd & 0xff);
			m_abort(m, DW_I2C_ABRT_NO_DATA);
			return;
		}
		m_wire(m, "%02x ", cmd & 0xff);
		m->accepted++;
		if (m->pointer_next) {
			m->pointer = (uint8_t)cmd;
			m->pointer_next = false;
		} else {
			m->reg[m->pointer++] = (uint8_t)cmd;
			m->device_writes++;
		}
	}
	if (cmd & DW_I2C_CMD_STOP) {
		m->in_message = false;
		m->raw |= DW_I2C_INTR_STOP_DET;
		m_text(m, "P");
	} else if (m->ntx == 0) {
		m->empty_mid_message++;         /* some builds of the block now send a stop of their own */
	}
}

static inline void
m_wait(void *ctx, uint32_t us)
{
	struct i2c_model *m = ctx;
	m->waited += us;
	for (unsigned k = m->pace ? m_rnd(m) % (m->pace + 1) : 0; k != 0 && m->enabled && m->ntx != 0; k--) {
		m_step(m);
	}
}

static inline uint32_t
m_rd(void *ctx, uint32_t off)
{
	struct i2c_model *m = ctx;
	uint32_t v;
	if (!m->there) {
		return 0;
	}
	switch (off) {
	case DW_I2C_CON: return m->con;
	case DW_I2C_TAR: return m->tar;
	case DW_I2C_DATA_CMD:
		if (m->nrx == 0) {
			return 0;
		}
		v = m->rxq[0];
		memmove(m->rxq, m->rxq + 1, --m->nrx);
		return v;
	case DW_I2C_INTR_MASK: return m->mask;
	case DW_I2C_RAW_INTR_STAT: return m->raw;
	case DW_I2C_CLR_INTR: m->raw = 0; m->source = 0; return 0;
	case DW_I2C_ENABLE: return m->enabled;
	case DW_I2C_STATUS: return (m->stuck_busy || m->in_message || m->ntx != 0) ? DW_I2C_STATUS_MASTER : 0;
	case DW_I2C_TXFLR: return m->ntx;
	case DW_I2C_RXFLR: return m->nrx;
	case DW_I2C_TX_ABRT_SOURCE: return m->source;
	case DW_I2C_ENABLE_STATUS: return m->enabled || m->stuck_on;
	case DW_I2C_FS_SPKLEN: return m->spike;
	case DW_I2C_COMP_PARAM_1: return (m->rx_depth - 1) << 8 | (m->tx_depth - 1) << 16;
	case DW_I2C_COMP_TYPE: return 0x44570140u;        /* "DW", 0x0140: restated, not the header's */
	default: return 0;
	}
}

static inline void
m_wr(void *ctx, uint32_t off, uint32_t v)
{
	struct i2c_model *m = ctx;
	uint32_t *config = NULL;
	m->writes++;
	if (!m->there) {
		return;
	}
	switch (off) {
	case DW_I2C_CON: config = &m->con; break;
	case DW_I2C_TAR: config = &m->tar; break;
	case DW_I2C_SS_SCL_HCNT: config = &m->ss_h; break;
	case DW_I2C_SS_SCL_LCNT: config = &m->ss_l; break;
	case DW_I2C_FS_SCL_HCNT: config = &m->fs_h; break;
	case DW_I2C_FS_SCL_LCNT: config = &m->fs_l; break;
	case DW_I2C_SDA_HOLD: config = &m->hold; break;
	case DW_I2C_INTR_MASK: m->mask = v; break;
	case DW_I2C_ENABLE:
		if ((v & 1) && !m->enabled) {
			/* the clock this message will have, from what was written */
			bool fast = (m->con & (3u << 1)) == DW_I2C_CON_FAST;
			uint64_t high = (uint64_t)(fast ? m->fs_h : m->ss_h) + m->spike + 7, low = (uint64_t)(fast ? m->fs_l : m->ss_l) + 1;
			m->hz_seen = (uint32_t)(m->clock_hz / (high + low));
			m->high_ns = (uint32_t)(high * 1000000000u / m->clock_hz);
			m->low_ns = (uint32_t)(low * 1000000000u / m->clock_hz);
			m->hold_ns = (uint32_t)((uint64_t)m->hold * 1000000000u / m->clock_hz);
			if (m->mask != 0) {
				m->unmasked++;
			}
		}
		if (!(v & 1)) {
			m->ntx = m->nrx = 0;
			m->in_message = false;
		}
		m->enabled = v & 1;
		break;
	case DW_I2C_DATA_CMD:
		if (!m->enabled) {
			m->cmd_while_off++;
		} else if (m->ntx >= m->tx_depth) {
			m->tx_overflow++;
		} else {
			m->txq[m->ntx++] = (uint16_t)v;
		}
		break;
	default: break;
	}
	if (config != NULL) {
		if (m->enabled) {
			m->late_config++;
		}
		*config = v;
	}
}

/* a block with a device, everything else zero */
static inline void
m_new(struct i2c_model *m, uint32_t clock_hz, uint32_t depth, uint32_t dev_addr)
{
	memset(m, 0, sizeof(*m));
	m->there = true;
	m->clock_hz = clock_hz;
	m->tx_depth = m->rx_depth = depth;
	m->spike = 5;
	m->dev_addr = dev_addr;
	m->refuse_after = m->short_read = -1;
	m->pace = 3;
	m->seed = depth * 7919u + dev_addr;
	m->mask = 0x8ff;                /* the block's own reset value: everything unmasked */
	for (unsigned i = 0; i < 256; i++) {
		m->reg[i] = (uint8_t)(i * 3 + 1);
	}
}

static inline unsigned
m_violations(const struct i2c_model *m)
{
	return m->late_config + m->cmd_while_off + m->tx_overflow + m->rx_lost + m->empty_mid_message + m->unmasked;
}

#endif /* _DW_I2C_MODEL_H_ */
