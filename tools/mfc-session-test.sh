#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A decode session with the Exynos video codec block's firmware (drivers/media/mfc/hakios.mfc_session.h: what the iOS 27
# fork's bsd/dev/starlte_mfc.c runs for its self-test and its device, H.264 and HEVC) on this machine, with no phone and no firmware:
#   1. tools/mfc_session_test.c and its parts in tools/mfc-session/ built against it under the address and undefined-behaviour sanitizers, and run: the
#      session against a model of the firmware (what the model is, and is not, is said at the top of that file; there
#      is no recorded decode of either line to replay), over made-up streams with sync frames, references, display
#      order unlike decode order, errors of every kind the protocol has, and a client that holds frames as the decoder
#      library does;
#   2. the same again with the header broken on purpose, one rule at a time: every broken one has to fail.
# usage: tools/mfc-session-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=drivers/media/mfc

run_all() { # the headers' directory
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tools \
	    tools/mfc_session_test.c tools/mfc-session/model.c tools/mfc-session/frames.c -o "$tmp/mfc_session_test" || return 1
	timeout 60 "$tmp/mfc_session_test" || return 1
}

run_all "$src"

caught=0
mutant() { # name, sed expression (on hakios.mfc_session.h)
	mkdir -p "$tmp/m"
	cp "$src/hakios.mfc_stream.h" "$src/hakios.mfc_check.h" "$tmp/m/"
	sed "$2" "$src/hakios.mfc_session.h" > "$tmp/m/hakios.mfc_session.h"
	if cmp -s "$src/hakios.mfc_session.h" "$tmp/m/hakios.mfc_session.h"; then
		echo "mfc-session-test: the broken variant '$1' changed nothing: its sed expression is stale"
		exit 1
	fi
	if run_all "$tmp/m" >"$tmp/m.log" 2>&1; then
		echo "mfc-session-test: NOT CAUGHT: $1"
		exit 1
	fi
	caught=$((caught + 1))
}
mutant "frames the block holds offered for the next picture" 's/io->wr(io->ctx, MFC_R_D_AVAILABLE_LOWER, 1u << slot);/io->wr(io->ctx, MFC_R_D_AVAILABLE_LOWER, s->used | (1u << slot));/'
mutant "HEVC opened as H.264 with the firmware" 's/codec == MFC_STREAM_H264 ? MFC_FW_CODEC_H264 : MFC_FW_CODEC_HEVC/MFC_FW_CODEC_H264/'
mutant "HEVC's luma rows to 32 as H.264's" 's/s->codec == MFC_STREAM_H264 ? (uint32_t)MFC_ROUND_UP(rows, 32) : rows/(uint32_t)MFC_ROUND_UP(rows, 32)/'
mutant "H.264's luma rows not to 32" 's/s->codec == MFC_STREAM_H264 ? (uint32_t)MFC_ROUND_UP(rows, 32) : rows/rows/'
mutant "a codec that is neither taken" 's/if ((codec != MFC_STREAM_H264 \&\& codec != MFC_STREAM_HEVC) || /if (/'
mutant "the instance context not cleared" 's/^	io->clear(io->ctx, s->ctx_at, MFC_SESSION_CONTEXT);.*$//'
mutant "a stream buffer larger than the session's memory" 's/if (bytes < MFC_SESSION_CONTEXT || cpb_bytes > bytes - MFC_SESSION_CONTEXT) {/if (bytes < MFC_SESSION_CONTEXT) {/'
mutant "memory past 4 GB taken" 's/ || bytes > 0x100000000ull - base || / || /'
mutant "the stream buffer on top of the context" 's/s->cpb_at = s->ctx_at + MFC_SESSION_CONTEXT;/s->cpb_at = s->ctx_at;/'
mutant "codec buffers that do not fit taken" 's/if (codec_bytes > mfc_session_room_left(s)) {/if (0) {/'
mutant "the room left counted from the stream buffer" 's/return end - s->codec_at;/return end - s->cpb_at;/'
mutant "the MV buffers all at one address" 's/for (uint32_t i = 0; i < s->mv_count; i++, at += s->mv_bytes) {/for (uint32_t i = 0; i < s->mv_count; i++) {/'
mutant "the MV buffers on top of the scratch" 's/at = s->codec_at + s->scratch;/at = s->codec_at;/'
mutant "a header into the stream buffer's pad" 's/if (bytes == 0 || bytes > mfc_session_stream_room(s)) {/if (bytes == 0) {/'
mutant "an access unit into the stream buffer's pad" 's/^	if (bytes > mfc_session_stream_room(s)) {$/	if (0) {/'
mutant "an access unit too large does not mark what follows" 's/^		s->tainted = true;              \/\* an access unit the block never gets.*$//'
mutant "a crop outside the picture taken" 's/if (!mfc_crop_inside(s->width, s->height, c1, c2)) {/if (0) {/'
mutant "the two readers may disagree" 's/if (probe != NULL \&\& (s->crop_w != probe->shown_width/if (0 \&\& (s->crop_w != probe->shown_width/'
mutant "the firmware's sizes not checked" 's/if (!mfc_sizes_sane(min0, min1, min_scratch, s->mv_count, MFC_MV_REGISTERS) || s->min_dpb > MFC_SESSION_MAX_DPB) {/if (0) {/'
mutant "the firmware's larger luma plane ignored" 's/MFC_ROUND_UP(s->plane0 > min0 ? s->plane0 : min0, 256)/MFC_ROUND_UP(s->plane0, 256)/'
mutant "the firmware's larger chroma plane ignored" 's/MFC_ROUND_UP(s->plane1 > min1 ? s->plane1 : min1, 256)/MFC_ROUND_UP(s->plane1, 256)/'
mutant "no frames beyond the stream's own" 's/s->slots = s->min_dpb + MFC_SESSION_EXTRA_DPB;/s->slots = s->min_dpb;/'
mutant "more than 32 slots" 's/^	if (s->slots > MFC_SESSION_MAX_DPB) {$/	if (s->slots > 64) {/'
mutant "a frame at address 0 taken" 's/ || y == 0 || uv == 0 || / || /'
mutant "a held frame given again" 's/^			return EBUSY;$/			break;/'
mutant "a frame waiting to be shown has a free slot" 's/for (slot = 0; slot < s->slots \&\& ((s->used | s->pending) \& (1u << slot)); slot++) {/for (slot = 0; slot < s->slots \&\& (s->used \& (1u << slot)); slot++) {/'
mutant "the client not told of frames waiting to be shown" 's/^	r->held = s->used | s->pending;\n	s->given/XX/; s/^	r->held = s->used | s->pending;$/	r->held = s->used;/'
mutant "every waiting frame given up at once" 's/^		s->pending \&= ~(1u << slot);$/		s->pending = 0;/'
mutant "a reference given up" 's/if ((s->pending \& ~s->used \& (1u << i)) \&\& (oldest == s->slots/if ((s->pending \& (1u << i)) \&\& (oldest == s->slots/'
mutant "the newest waiting frame given up" 's/(int32_t)(s->slot_seq\[i\] - s->slot_seq\[oldest\]) < 0/(int32_t)(s->slot_seq[i] - s->slot_seq[oldest]) > 0/'
mutant "nothing given up: the session stops" 's/^		slot = oldest;$/		return ENOSPC;/'
mutant "a refused access unit does not mark what follows" 's/^		s->given \&= ~(1u << slot);\n		s->tainted = true;/XX/; /^	if (answer == MFC_R2H_ERR) {$/,/^	}$/s/^		s->tainted = true;$//'
mutant "a flagged decode does not mark what follows" 's/^		s->tainted = true;              \/\* the decode was flagged.*$//'
mutant "a mark that never lifts" 's/^		s->tainted = false;             .*$//'
mutant "a mark lifted by any frame" 's/} else if ((flags \& MFC_FRAME_SYNC) \&\& (decoded == 0 || decoded == 1)) {/} else if (decoded == 0 || decoded == 1) {/'
mutant "pictures decoded under a mark go out" 's/^			if (s->tainted) {$/			if (0) {/'
mutant "a frame flagged when shown goes out" 's/ || (error >> 16) != 0 || !(s->tagged \& (1u << at)) ||/ || !(s->tagged \& (1u << at)) ||/'
mutant "a frame flagged when shown marks the next sync frame's pictures" 's/if ((error >> 16) != 0 \&\& s->slot_epoch\[at\] == s->epoch) {/if ((error >> 16) != 0) {/'
mutant "a picture shown from another picture's memory goes out" 's/^		    r->shown_tag != s->slot_tag\[at\];$/		    false;/'
mutant "a shown chroma plane that is no frame's" 's/if (at < 0 || s->slot_uv\[at\] != shown_uv) {/if (at < 0) {/'
mutant "a size change not noticed" 's/^	if ((status >> 4) \& 3) {$/	if (0) {/'
mutant "no answer and the block is not dead" 's/^	s->state = MFC_S_DEAD;\n	return EIO;/XX/; /^mfc_session_expect/,/^}/s/^	s->state = MFC_S_DEAD;$//'
mutant "an answer the protocol does not have taken as a frame" 's/if (answer != MFC_R2H_COMPLETE_SEQ \&\& answer != MFC_R2H_FRAME_DONE \&\& answer != MFC_R2H_FIELD_DONE) {/if (answer == 0) {/'
mutant "a frame after the drain" 's/^		s->state = MFC_S_DONE;\n		return 0;/XX/; /r->finished = true;/{n;s/s->state = MFC_S_DONE;/s->state = MFC_S_RUNNING;/;}'
mutant "a refused close forgotten" 's/^		s->state = MFC_S_DEAD;          \/\* a close the firmware refuses.*$//'
mutant "an open on a dead block" '/^mfc_session_open/,/^}/s/^	if (s->state == MFC_S_DEAD) {$/	if (0) {/'
mutant "the answer not waited for long enough" 's/#define MFC_ANSWER_MS           2000u/#define MFC_ANSWER_MS           20u/'
mutant "frame buffers not one with each frame" 's/io->wr(io->ctx, MFC_R_D_INIT_OPTIONS, 1u << 3); /io->wr(io->ctx, MFC_R_D_INIT_OPTIONS, 0);       /'
mutant "stale addresses kept for slots the block let go" 's/^	s->given \&= r->held;            .*$//'
mutant "the pool: a frame larger than a piece given one" 's/if (bytes == 0 || bytes > MFC_POOL_PIECE) {/if (bytes == 0) {/'
mutant "the pool: a piece given to two frames" '/^mfc_pool_take/,/^}/s/^			p->taken |= 1u << i;$//'
mutant "the pool: a piece still mapped given again" '/^mfc_pool_take/,/^}/s/if (((p->taken | p->lost) \& (1u << i)) == 0) {/if ((p->taken \& (1u << i)) == 0) {/'
mutant "the pool: a piece still mapped not marked" '/^mfc_pool_give/,/^}/s/^		p->lost |= 1u << piece;$//'
mutant "the pool: a piece that is no frame's given back" '/^mfc_pool_give/,/^}/s/if (piece >= p->pieces || (p->taken \& (1u << piece)) == 0) {/if (piece >= 32) {/'
mutant "the pool: a piece back stays taken" '/^mfc_pool_give/,/^}/s/^	p->taken \&= ~(1u << piece);$//'
mutant "the pool: more pieces than it has" 's/p->pieces = pieces > MFC_POOL_PIECES ? MFC_POOL_PIECES : pieces;/p->pieces = pieces;/'
mutant "the pool: a piece too small for a 1080p frame" 's/#define MFC_POOL_PIECE          0x380000u/#define MFC_POOL_PIECE          0x300000u/'
mutant "decoding order asked for, the option not set" 's/MFC_DEC_OPTIONS | (s->decode_order ? MFC_DEC_OPTION_DELAY : 0)/MFC_DEC_OPTIONS/'
mutant "decoding order: a delay that is not 0" 's/io->wr(io->ctx, MFC_R_D_DISPLAY_DELAY, 0);/io->wr(io->ctx, MFC_R_D_DISPLAY_DELAY, 2);/'
mutant "decoding order: the wrong option bit" 's/#define MFC_DEC_OPTION_DELAY    (1u << 3)/#define MFC_DEC_OPTION_DELAY    (1u << 4)/'
mutant "decoding order asked for after the header" '/^mfc_session_decode_order/,/^}/s/if (s->state != MFC_S_OPEN) {/if (s->state == MFC_S_DEAD) {/'
echo "mfc-session-test: all of it holds, and each of the $caught variants broken on purpose was caught"
