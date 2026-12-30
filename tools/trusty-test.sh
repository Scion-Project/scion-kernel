#!/bin/sh
# SPDX-License-Identifier: MIT-0
# This kernel's link to Trusty, the secure side's operating system on the Pixel 10 (drivers/soc/trusty:
# hakios.trusty_smc.h the calls, hakios.trusty_ffa.h FF-A's shared memory, hakios.trusty_vring.h the two queues,
# hakios.trusty_tipc.h the messages, hakios.trusty_link.h the link that puts them together, hakios.trusty_le.h their
# bytes; what hakios.trusty.c is made of) on this machine: tools/trusty_test.c built against the headers under the address and undefined-behaviour
# sanitizers and run against a model of Trusty. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/trusty-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/trusty_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/trusty/hakios.trusty_*.h "$tmp/src/"
build "$tmp/src" "$tmp/trusty_test"
"$tmp/trusty_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("trusty-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "trusty-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "trusty-test: caught: $4"
}
mistake hakios.trusty_smc.h '	case TRUSTY_FC_GET_VERSION: case TRUSTY_FC_API_VERSION:
' '	case TRUSTY_FC_GET_VERSION: case TRUSTY_FC_API_VERSION: case TRUSTY_NC_VDEV_KICK_VQ:
' 'a kick let through as a function of its own'
mistake hakios.trusty_smc.h '	if (c->stopped) {
		return false;
	}
	if (!trusty_smc_listed' '	if (!trusty_smc_listed' 'an SMC after a stop'
mistake hakios.trusty_smc.h '		return trusty_stop(c, "an SMC function that is not on the list");' '		(void)trusty_stop(c, "an SMC function that is not on the list");' 'a function that is not on the list sent anyway'
mistake hakios.trusty_smc.h '	if (!c->stopped) {
		c->stopped = why;
	}' '	c->stopped = why;' 'a later reason written over the first'
mistake hakios.trusty_smc.h '			ret = trusty_call32(c, TRUSTY_SC_RESTART_FIQ, 0, 0, 0);' '			ret = trusty_call32(c, TRUSTY_SC_RESTART_LAST, 0, 0, 0);' 'a call a FIQ interrupted restarted as any other'
mistake hakios.trusty_smc.h '		} else if (ret == TRUSTY_ERR_CPU_IDLE) {
			c->sleep_ms(c->ctx, 1);' '		} else if (ret == TRUSTY_ERR_CPU_IDLE) {' 'an idle Trusty called again at once'
mistake hakios.trusty_smc.h '			c->sleep_ms(c->ctx, 1);
			ret = trusty_call32(c, fn, a0, a1, a2);' '			c->sleep_ms(c->ctx, 1);
			ret = trusty_call32(c, TRUSTY_SC_RESTART_LAST, 0, 0, 0);' 'a busy Trusty asked to restart a call it never took'
mistake hakios.trusty_smc.h '		if (ret == TRUSTY_ERR_PANIC) {
			trusty_stop(c, "Trusty says it has crashed");
			return ret;
		}
' '' 'a crashed Trusty called again'
mistake hakios.trusty_smc.h '#define TRUSTY_STD_TRIES        200000u' '#define TRUSTY_STD_TRIES        200001u' 'a standard call'\''s bound moved'
mistake hakios.trusty_smc.h '	} while (ret == TRUSTY_ERR_NOP_INTR && ++n < TRUSTY_NOP_TRIES);' '	} while (ret == TRUSTY_ERR_NOP_INTR && ++n < 2);' 'an interrupted NOP given up on after two'
mistake hakios.trusty_smc.h '		out[n++] = (ch >= 32 && ch < 127) ? (char)ch : '\''?'\'';' '		out[n++] = (char)ch;' 'a build'\''s unprintable character kept'
mistake hakios.trusty_smc.h '	if (len <= 0) {
		return trusty_stop(c, "Trusty gives no build' '	if (len < 0) {
		return trusty_stop(c, "Trusty gives no build' 'a Trusty without a build believed'
mistake hakios.trusty_ffa.h '	if ((uint32_t)v[0] >> 16 != 1) {' '	if ((uint32_t)v[0] >> 16 == 0) {' 'FF-A 2 taken for FF-A 1'
mistake hakios.trusty_ffa.h '	f->version = (uint32_t)v[0] > TRUSTY_FFA_V1_1 ? TRUSTY_FFA_V1_1 : (uint32_t)v[0];' '	f->version = (uint32_t)v[0];' 'a later FF-A 1 not held to 1.1'
mistake hakios.trusty_ffa.h '	if ((uint32_t)s[0] != TRUSTY_FFA_SUCCESS) {
		return trusty_stop(c, "FF-A does not share memory");
	}
' '' 'an FF-A that does not share memory used'
mistake hakios.trusty_ffa.h '	f->id = (uint16_t)i[2];' '	f->id = (uint16_t)i[1];' 'this side'\''s id taken from the wrong register'
mistake hakios.trusty_ffa.h '		if (turn == 0 && (uint32_t)r[0] == TRUSTY_FFA_ERROR && (int32_t)(uint32_t)r[2] == TRUSTY_FFA_DENIED) {' '		if (turn == 0 && (uint32_t)r[0] == TRUSTY_FFA_ERROR) {' 'message pages unmapped after any refusal'
mistake hakios.trusty_ffa.h '(uint64_t)f->id << 16, 0, 0, 0, 0, 0, 0 };' '(uint64_t)f->id, 0, 0, 0, 0, 0, 0 };' 'the id of an unmap in the wrong half'
mistake hakios.trusty_ffa.h '		if (run && pa[i] == pa[i - 1] + TRUSTY_FFA_PAGE) {' '		if (run && pa[i] == pa[i - 1] + TRUSTY_FFA_PAGE && 0) {' 'neighbours never joined into a run'
mistake hakios.trusty_ffa.h '		if (run && pa[i] == pa[i - 1] + TRUSTY_FFA_PAGE) {' '		if (run && (pa[i] == pa[i - 1] + TRUSTY_FFA_PAGE || pa[i] + TRUSTY_FFA_PAGE == pa[i - 1])) {' 'a page below taken for the next of a run'
mistake hakios.trusty_ffa.h '			if (range0 + (ranges + 1) * TRUSTY_FFA_RANGE > TRUSTY_FFA_PAGE) {' '			if (range0 + ranges * TRUSTY_FFA_RANGE > TRUSTY_FFA_PAGE) {' 'a run written past the message page'
mistake hakios.trusty_ffa.h '#define TRUSTY_FFA_HDR_1_1      48u' '#define TRUSTY_FFA_HDR_1_1      32u' 'FF-A 1.1 described in 1.0'\''s layout'
mistake hakios.trusty_ffa.h '	m[receiver + 2] = perm;' '	m[receiver + 2] = perm | TRUSTY_FFA_RW;' 'everything shared writable'
mistake hakios.trusty_ffa.h '	trusty_p32(m + composite, pages);' '	trusty_p32(m + composite, ranges);' 'the count of runs where the count of pages goes'
mistake hakios.trusty_ffa.h '	*handle = (r[2] & 0xffffffffULL) | r[3] << 32;' '	*handle = (r[2] & 0xffffffffULL);' 'half of a handle'
mistake hakios.trusty_ffa.h '	if ((uint32_t)r[0] != TRUSTY_FFA_SUCCESS) {
		return trusty_stop(c, "FF-A refused to share memory");
	}
' '' 'a refused share taken for a handle'
mistake hakios.trusty_vring.h '		if (trusty_g32(d + off) == TRUSTY_RSC_VDEV && trusty_g32(v + TRUSTY_VDEV_ID) == TRUSTY_VDEV_IPC &&' '		if (trusty_g32(d + off) == TRUSTY_RSC_VDEV &&' 'the first device taken for the message device'
mistake hakios.trusty_vring.h '#define TRUSTY_VDEV_IPC         13u' '#define TRUSTY_VDEV_IPC         12u' 'another device'\''s number'
mistake hakios.trusty_vring.h '	return num != 0 && num <= TRUSTY_VQ_MAX && (num & (num - 1)) == 0 &&' '	return num != 0 && num <= TRUSTY_VQ_MAX &&' 'a queue whose length is no power of two'
mistake hakios.trusty_vring.h '	return (num * TRUSTY_VQ_DESC + 2 * (3 + num) + align - 1) & ~(align - 1);' '	return (num * TRUSTY_VQ_DESC + 2 * (2 + num) + align - 1) & ~(align - 1);' 'a used ring a half-word early'
mistake hakios.trusty_vring.h '	trusty_p16(avail + 4 + 2 * (q->avail_idx % q->num), desc);' '	trusty_p16(avail + 4 + 2 * (q->avail_idx % q->num), 0);' 'the first buffer offered every time'
mistake hakios.trusty_vring.h '	q->avail_idx++;
	trusty_p16(avail + 2, q->avail_idx);' '	q->avail_idx++;
	trusty_p16(avail + 2, q->avail_idx % q->num);' 'the count of offers wrapped at the queue'\''s length'
mistake hakios.trusty_vring.h '	e = q->base + q->used_off + 4 + (uint32_t)(q->last_used % q->num) * 8;' '	e = q->base + q->used_off + 4 + (uint32_t)(q->last_used % (q->num / 2)) * 8;' 'the used ring read at half its length'
mistake hakios.trusty_vring.h '	*len = trusty_g32(e + 4);' '	*len = trusty_g32(e);' 'a finished buffer'\''s number taken for its length'
mistake hakios.trusty_tipc.h '	trusty_p16(b + 12, len);' '	trusty_p16(b + 10, len);' 'a message'\''s length in the wrong half'
mistake hakios.trusty_tipc.h '	if (len < TRUSTY_TIPC_HDR || (uint32_t)trusty_g16(b + 12) + TRUSTY_TIPC_HDR != len) {' '	if (len < TRUSTY_TIPC_HDR) {' 'a message whose lengths disagree believed'
mistake hakios.trusty_tipc.h '	if (n == 0 || n >= TRUSTY_TIPC_NAME) {' '	if (n == 0 || n > TRUSTY_TIPC_NAME) {' 'a port'\''s name without its end'
mistake hakios.trusty_tipc.h '		c->status = trusty_g32(m->body + 12);
		c->remote = trusty_g32(m->body + 16);' '		c->status = trusty_g32(m->body + 16);
		c->remote = trusty_g32(m->body + 12);' 'an answer'\''s status and address swapped'
mistake hakios.trusty_link.h '	if (l->api != TRUSTY_API) {
		return trusty_stop(&l->cpu, "Trusty does not speak API 5");
	}
' '' 'another API spoken to'
mistake hakios.trusty_link.h '		if (pa[i] == 0 || (pa[i] & (TRUSTY_FFA_PAGE - 1)) != 0) {' '		if ((pa[i] & (TRUSTY_FFA_PAGE - 1)) != 0) {' 'a page without an address shared'
mistake hakios.trusty_link.h '	if (tx_pa == 0 || rx_pa == 0) {' '	if (tx_pa == 0) {' 'a message page without an address given to FF-A'
mistake hakios.trusty_link.h '		} else if (c.type == TRUSTY_TIPC_CONN_RSP && (ch = trusty_link_chan(l, c.target)) != NULL && !ch->answered) {' '		} else if (c.type == TRUSTY_TIPC_CONN_RSP && (ch = trusty_link_chan(l, c.target)) != NULL) {' 'a channel answered twice'
mistake hakios.trusty_link.h '			ch->open = c.status == 0;' '			ch->open = true;' 'a refused channel open'
mistake hakios.trusty_link.h '	if (!ch || !ch->open || m.from != ch->remote) {' '	if (!ch || !ch->open) {' 'a message from another service taken'
mistake hakios.trusty_link.h '	} else if (ch->full || m.len > TRUSTY_BOX) {' '	} else if (m.len > TRUSTY_BOX) {' 'a message nobody took written over'
mistake hakios.trusty_link.h '		if (id >= TRUSTY_RX_BUFS || len > l->msg_max) {' '		if (len > l->msg_max) {' 'a buffer this side never gave read'
mistake hakios.trusty_link.h '		trusty_vq_add(&l->vq[0], (uint16_t)id, l->rxh[id], l->msg_max, TRUSTY_VQ_WRITE);
	}
	if (n) {' '	}
	if (n) {' 'a read buffer never offered again'
mistake hakios.trusty_link.h '		trusty_vq_add(&l->vq[0], (uint16_t)i, l->rxh[i], l->msg_max, TRUSTY_VQ_WRITE);' '		trusty_vq_add(&l->vq[0], (uint16_t)i, l->rxh[i], l->msg_max, 0);' 'Trusty offered buffers it may not write'
mistake hakios.trusty_link.h '		if (l->mem.now_ms(l->mem.ctx) >= end) {
			return false;
		}
		(void)trusty_nop(&l->cpu, 0, 0, 0);' '		(void)trusty_nop(&l->cpu, 0, 0, 0);
		if (l->mem.now_ms(l->mem.ctx) > end + 20) {
			return false;
		}' 'a wait that runs over its time'
mistake hakios.trusty_link.h '		(void)trusty_nop(&l->cpu, 0, 0, 0);
		trusty_link_poll(l);
		if (*flag || l->cpu.stopped) {
			return *flag;
		}
		l->cpu.sleep_ms' '		l->cpu.sleep_ms' 'a wait that never gives Trusty the CPU'
mistake hakios.trusty_link.h '	trusty_p32(e + 16, (uint32_t)(handle >> 32));' '	trusty_p32(e + 16, 0);' 'half of a queue'\''s handle'
mistake hakios.trusty_link.h '	l->msg_max = config >= 4 ? trusty_g32(l->vdev + TRUSTY_VDEV_SIZE) : TRUSTY_FFA_PAGE;' '	l->msg_max = config != 99 ? trusty_g32(l->vdev + TRUSTY_VDEV_SIZE) : TRUSTY_FFA_PAGE;' 'settings read from a table that has none'
mistake hakios.trusty_link.h '	if (l->msg_max < TRUSTY_MSG_MIN || l->msg_max > l->mem.page) {' '	if (l->msg_max < TRUSTY_MSG_MIN) {' 'messages longer than a buffer'
mistake hakios.trusty_link.h '	trusty_p32(l->vdev + TRUSTY_VDEV_GFEATURES, 0);         /* no features asked for */
' '' 'the device'\''s features left as Trusty wrote them'
mistake hakios.trusty_link.h '	if (l->vq[0].num < TRUSTY_RX_BUFS || l->vq[1].num < TRUSTY_TX_BUFS) {' '	if (l->vq[1].num < TRUSTY_TX_BUFS) {' 'more buffers than the queue is long'
mistake hakios.trusty_link.h '		if (!l->txbuf[i] || !trusty_link_share(l, l->txbuf[i], bytes, TRUSTY_FFA_RO, &l->txh[i])) {' '		if (!l->txbuf[i] || !trusty_link_share(l, l->txbuf[i], bytes, TRUSTY_FFA_RW, &l->txh[i])) {' 'this side'\''s messages shared for Trusty to write'
mistake hakios.trusty_link.h '	l->vdev[TRUSTY_VDEV_STATUS] = TRUSTY_VDEV_OK;
' '' 'a device started that was never said to be ready'
mistake hakios.trusty_link.h '	    l->descr_size) != 0) {
		return trusty_stop(&l->cpu, "Trusty would not start its devices");
	}' '	    l->descr_size) == TRUSTY_ERR_PANIC) {
		return trusty_stop(&l->cpu, "Trusty would not start its devices");
	}' 'a device that did not start waited for'
mistake hakios.trusty_link.h '#define TRUSTY_ONLINE_MS        3000u' '#define TRUSTY_ONLINE_MS        4000u' 'the wait for Trusty'\''s device moved'
mistake hakios.trusty_link.h '#define TRUSTY_CONNECT_MS       5000u' '#define TRUSTY_CONNECT_MS       3000u' 'the wait for a service moved'
mistake hakios.trusty_link.h '	if (len > 0xffff || len + TRUSTY_TIPC_HDR > l->msg_max) {' '	if (len > 0xffff || len > l->msg_max) {' 'a message with its header longer than a buffer'
mistake hakios.trusty_link.h '		if ((uint16_t)(tx->avail_idx - tx->last_used) >= TRUSTY_TX_BUFS) {
			return trusty_stop' '		if ((uint16_t)(tx->avail_idx - tx->last_used) > TRUSTY_TX_BUFS) {
			return trusty_stop' 'a buffer Trusty still has written over'
mistake hakios.trusty_link.h '	t = l->tx_next++ % TRUSTY_TX_BUFS;' '	t = 0;' 'one buffer for every message'
mistake hakios.trusty_link.h '	l->chans++;                                     /* an address is used once, answered or not */
' '' 'an address asked for twice'
mistake hakios.trusty_link.h '	ch->local = TRUSTY_TIPC_LOCAL0 + l->chans;' '	ch->local = TRUSTY_TIPC_LOCAL0 + l->chans - 1024 + 1000;' 'an address below this side'\''s own'
mistake hakios.trusty_link.h '	if (!ch->open || (ch->max_msg != 0 && len > ch->max_msg)) {' '	if (!ch->open) {' 'a message longer than the service takes'
mistake hakios.trusty_link.h '	if (!ch->open || (ch->max_msg != 0 && len > ch->max_msg)) {' '	if (ch->max_msg != 0 && len > ch->max_msg) {' 'a message on a closed channel'
mistake hakios.trusty_link.h '	if (!trusty_link_wait(l, &ch->full, ms) || ch->len > cap) {' '	if (!trusty_link_wait(l, &ch->full, ms) || ch->len > cap + 4) {' 'a message copied past the caller'\''s buffer'
mistake hakios.trusty_link.h '	*len = ch->len;
	ch->full = false;' '	*len = ch->len;' 'a message received twice'
echo "trusty-test: $n mistakes, all caught"
