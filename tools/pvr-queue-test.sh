#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Work for a PowerVR core and what is done when it goes wrong (drivers/gpu/pvr/queue: hakios.pvr_ring.h,
# hakios.pvr_queue.h, hakios.pvr_fwif_71_job.h; drivers/gpu/pvr/recovery: hakios.pvr_fwmsg.h, hakios.pvr_recovery.h) on
# this machine: tools/pvr_queue_test.c built against the headers under the address and undefined-behaviour sanitizers
# and run against tools/pvr_fw_model.h, a firmware that takes the rings apart from its side.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-queue-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/pvr_queue_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_queue_test"
"$tmp/pvr_queue_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.$1.h" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-queue-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-queue-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pvr-queue-test: caught: $4"
}
mistake pvr_fwif_71_job '#define PVR71_JOB_FENCE         0x2abc00d4u' '#define PVR71_JOB_FENCE         0x2abc00d5u' 'a fence that writes'
mistake pvr_fwif_71_job '#define PVR71_CX_MEMCTX         0x68u' '#define PVR71_CX_MEMCTX         0x60u' 'the address space where the last fence goes'
mistake pvr_fwif_71_job '#define PVR71_RG_READ           0x4u' '#define PVR71_RG_READ           0x0u' 'the wrong word for what was read'
mistake pvr_fwif_71_job '#define PVR71_MR_JOB            0x14u' '#define PVR71_MR_JOB            0x10u' 'the engine for the job in a reset message'
mistake pvr_ring '	if (read > mask || (read & 7) != 0 ||' '	if (' 'a read offset from nowhere believed'
mistake pvr_ring '(pairs & 1) != 0 ||' '' 'a job that ends off 16 bytes'
mistake pvr_ring 'job->body_words > PVR_RING_BODY_MAX ||' '' 'a job that never fits'
mistake pvr_ring '	if (2 * bytes + PVR71_SZ_HEAD >= size) {' '	if (0) {' '... for the two pieces of a picture together'
mistake pvr_ring 'job->n_fences == 0 || ' '' 'a job with no fence at all'
mistake pvr_ring '(3 + (job->partial.word != 0)) * PVR71_SZ_HEAD' '3 * PVR71_SZ_HEAD' 'the head of the second fence not counted'
mistake pvr_ring 'PVR71_JOB_FENCE_SPILL, 8, job->number), job->partial);' 'PVR71_JOB_FENCE, 8, job->number), job->partial);' 'the fence for full lists an ordinary one'
mistake pvr_ring 'job->also.word != 0 ? 16 : 8, job->number);' '8, job->number);' 'the second word at the end left out'
mistake pvr_ring '	room = (read - w + size - 1) & mask;' '	room = (read - w + size) & mask;' 'a ring filled to the last byte'
mistake pvr_ring '	if (w + bytes + PVR71_SZ_HEAD > size) {' '	if (w + bytes > size + PVR71_SZ_HEAD) {' 'a job over the ring'\''s end'
mistake pvr_ring '		if (room <= size - w + bytes) {' '		if (room <= bytes) {' 'the start of the ring written over unread jobs'
mistake pvr_ring '	} else if (room <= bytes) {' '	} else if (0) {' 'unread jobs written over'
mistake pvr_ring 'PVR71_JOB_PADDING, size - w - PVR71_SZ_HEAD, 0);' 'PVR71_JOB_PADDING, size - w, 0);' 'a padding command longer than what is left'
mistake pvr_ring 'r, at, type, job->body_words * 4, job->number);' 'r, at, type, job->body_words * 4 + PVR71_SZ_HEAD, job->number);' 'a size that counts the head too'
mistake pvr_ring '	r->io->wr32(r->io->ctx, r->bytes + at + 12, number);' '	r->io->wr32(r->io->ctx, r->bytes + at + 12, 0);' 'half of a job'\''s number'
mistake pvr_ring '	       r->io->rd32(r->io->ctx, r->ctl + PVR71_RG_FENCED) == r->written;' '	       1;' 'a ring called empty behind a closed fence'
mistake pvr_queue 'PVR71_RAW_HEAP_VA + ring);' 'PVR71_VA_UNCACHED + ring);' 'the ring'\''s address on the GPU in the firmware'\''s form'
mistake pvr_queue '	io->wr32(io->ctx, ctl + PVR_QUEUE_WORDS + PVR_QUEUE_JOBS * 4u, PVR_QUEUE_OPEN);
' '' 'a fence that is never open'
mistake pvr_queue '			end = name[i + k] == 0 || i + k == PVR71_CX_NAME_LEN - 1;' '			end = name[i + k] == 0;' 'a name with no end'
mistake pvr_queue '	io->wr32(io->ctx, cx + PVR71_CX_ENGINE, engine);' '	io->wr32(io->ctx, cx + PVR71_CX_ENGINE, 0);' 'a compute queue for no engine'
mistake pvr_queue '		if (q->io->rd32(q->io->ctx, pvr_queue_word(q, next)) != next) {' '		if (q->io->rd32(q->io->ctx, pvr_queue_word(q, next)) == 0) {' 'an older job'\''s word taken for this one'\''s'
mistake pvr_queue '	if (q->sent - q->done >= PVR_QUEUE_JOBS ||' '	if (q->sent - q->done > PVR_QUEUE_JOBS ||' 'one job more than there are words'
mistake pvr_queue ' || q->watched[next % PVR_QUEUE_JOBS] != 0) {' ') {' 'a word used again under another queue'\''s fence'
mistake pvr_queue '		case PVR_JOB_DONE:
			break;
		case' '		case PVR_JOB_DONE:
		case' 'a fence for a job long done'
mistake pvr_queue '			return PVR_QUEUE_BAD;
		}
	}
	if (t->before' '			break;
		}
	}
	if (t->before' 'waiting for a job that was never sent'
mistake pvr_queue 'pvr_queue_word(w->queue, w->number), w->number };' 'pvr_queue_word(q, w->number), w->number };' 'waiting at its own word'
mistake pvr_queue '	kick[1] = (uint32_t)end;' '	kick[1] = q->ring.written;' 'the ring announced as it was before'
mistake pvr_queue '	if (why == 0) {
		*number' '	if (1) {
		*number' 'a job kept that was never announced'
mistake pvr_queue '			w->queue->watched[w->number % PVR_QUEUE_JOBS]--;
' '' 'a word held for ever'
mistake pvr_queue '		q->done = next;
		pvr_queue_unwatch(q, next);' '		q->done = next;' '... by a job that is done'
mistake pvr_queue '		q->io->wr32(q->io->ctx, pvr_queue_word(q, n), n);
' '' 'who waits for a killed job waiting for ever'
mistake pvr_queue '	q->failed_from = q->done + 1;' '	q->failed_from = q->done + 2;' 'the job that hung called done or still running'
mistake pvr_queue '	if (q->dead || next == 0) {' '	if (next == 0) {' 'work for a context the firmware does not have'
mistake pvr_queue '	kick[2] = q->ring.size - 1;' '	kick[2] = PVR71_RING_SIZE - 1;' 'every ring announced as the usual size'
mistake pvr_queue '		kick[3] = 1;
' '' 'a count for the firmware that it is not told of'
mistake pvr_queue 'pvr_pool_give(pool, page, 1);' '0;' 'a page lost when there is no room for a queue'
mistake pvr_queue '	if (t->before.word != 0) {' '	if (0) {' 'the caller'\''s own fence left out'
mistake pvr_queue '(job.partial.word != 0) + 1 + (job.also.word != 0)) & 1)' '1) & 1)' 'the fences counted without what comes behind them'
mistake pvr_queue '(!q->dead && q->done != q->sent)) {' '0) {' 'memory given back under a job'
mistake pvr_queue '		if (q->watched[i] != 0) {' '		if (0) {' '... or under another queue'\''s fence'
mistake pvr_fwmsg 'i < PVR71_SZ_FWCCB_CMD / 4; i++) {' 'i < 4; i++) {' 'a message'\''s beginning only'
mistake pvr_fwmsg '(rd + 1) & ((1u << PVR71_FWCCB_LOG2) - 1));' 'rd + 1);' 'a read index that leaves the ring'
mistake pvr_fwmsg '	if (wr == rd) {
		return 0;
	}' '	if (wr <= rd) {
		return 0;
	}' 'messages lost where the ring goes round'
mistake pvr_fwmsg '		return -1;
	}
	if (wr' '		return 0;
	}
	if (wr' 'a ring that makes no sense called empty'
mistake pvr_recovery '	return r->health == PVR_UP;' '	return r->health != PVR_LOST;' 'work sent into a reset'
mistake pvr_recovery '	if (r->health == PVR_LOST || r->health == PVR_DOWN) {' '	if (r->health == PVR_DOWN) {' 'a second try after the last'
mistake pvr_recovery '		return PVR_DO_NOTHING;          /* already on it: its end says whether it worked */' '		return PVR_DO_RESTART;' 'a restart in a restart'
mistake pvr_recovery '	if (r->mended && now_ms - r->mended_ms < PVR_MEND_AGAIN_MS) {' '	if (0) {' 'a hang mended for ever'
mistake pvr_recovery 'now_ms - r->mended_ms < PVR_MEND_AGAIN_MS) {' 'now_ms - r->mended_ms <= PVR_MEND_AGAIN_MS) {' 'a moment too strict'
mistake pvr_recovery '	r->generation++;
	r->mended = false;' '	r->generation++;' 'the last firmware'\''s hangs held against this one'
mistake pvr_recovery '	case PVR71_MSG_DUMP:            /* it wants its state written down: the caller says it in the log */
' '	case PVR71_MSG_DUMP:
	case PVR71_MSG_LIST_GROW:
' 'a request nobody serves passed over'
mistake pvr_recovery '(pvr_fwmsg_field(m, PVR71_MR_FLAGS) & PVR71_MR_EVERYONE) != 0,' '(pvr_fwmsg_field(m, PVR71_MR_FLAGS) & PVR71_MR_PAGE_FAULT) != 0,' 'a page fault taken for everyone'\''s'
mistake pvr_recovery '	if (!answered || (state & PVR71_STATE_BAD) != 0) {' '	if (!answered) {' 'the firmware'\''s own word not looked at'
mistake pvr_recovery '	if (!answered || (state' '	if ((state' 'a firmware that does not answer called well'
mistake pvr_recovery '		r->health = PVR_LOST;
' '		pvr_recovery_up(r);
' 'a failed restart called a good one'
echo "pvr-queue-test: $n mistakes, all caught"
