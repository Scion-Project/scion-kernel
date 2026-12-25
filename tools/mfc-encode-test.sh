#!/bin/sh
# SPDX-License-Identifier: MIT-0
# An encode session with the Exynos video codec block's firmware (drivers/media/mfc/hakios.mfc_encode.h, what the iOS 27
# fork's bsd/dev/hakios.mfc_enc.h runs) on this machine, with no phone and no firmware:
#   1. tools/mfc_encode_test.c: the session against a model of the protocol, under the address and undefined-behaviour sanitizers;
#   2. the same with the header broken on purpose, one rule at a time: every broken one has to fail.
# usage: tools/mfc-encode-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=drivers/media/mfc

run() { # the headers' directory, the warnings
	cc -O1 -g $2 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/mfc_encode_test.c -o "$tmp/t" || return 2
	"$tmp/t"
}
run "$src" "-Wall -Wextra -Werror"

caught=0
mkdir -p "$tmp/m"
cp "$src/hakios.mfc_stream.h" "$src/hakios.mfc_check.h" "$src/hakios.mfc_session.h" "$tmp/m/"
while IFS='~' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$src/hakios.mfc_encode.h" > "$tmp/m/hakios.mfc_encode.h"
	if cmp -s "$src/hakios.mfc_encode.h" "$tmp/m/hakios.mfc_encode.h"; then echo "mfc-encode-test: the broken variant '$name' changed nothing"; exit 1; fi
	set +e; run "$tmp/m" -w > "$tmp/log" 2>&1; status=$?; set -e
	[ $status != 2 ] || { cat "$tmp/log"; echo "mfc-encode-test: the broken variant '$name' does not compile"; exit 1; }
	[ $status != 0 ] || { echo "mfc-encode-test: NOT CAUGHT: $name"; exit 1; }
	caught=$((caught + 1))
done <<'BROKEN'
the source picture not counted~s/ + mfc_encode_picture_bytes(p->width, p->height) + MFC_ENCODE_SCRATCH/ + MFC_ENCODE_SCRATCH/
one reference picture fewer counted~s/#define MFC_ENCODE_DPB          3u/#define MFC_ENCODE_DPB          2u/
pieces that do not fit taken~s/if (at > s->end || bytes > s->end - at) {/if (0) {/
pieces on no page~s/const uint64_t at = MFC_ROUND_UP((uint64_t)s->at, 4096);/const uint64_t at = s->at;/
every piece in one place~s/^	s->at = (uint32_t)at + bytes;$//
luma rows not to 32~s/MFC_ROUND_UP(height, 32) + 64, 64)/height + 64, 64)/
the bytes past a chroma plane left out~s/MFC_ROUND_UP(height, 32) \/ 2 + 64, 64)/MFC_ROUND_UP(height, 32) \/ 2, 64)/
chroma read from the luma~s/io->wr(io->ctx, MFC_R_E_SOURCE_SECOND, s->uv_at);/io->wr(io->ctx, MFC_R_E_SOURCE_SECOND, s->y_at);/
the context not cleared~s/^	io->clear(io->ctx, context, MFC_ENCODE_CONTEXT);$//
a decoder's instance~s/#define MFC_FW_CODEC_H264_ENC   20/#define MFC_FW_CODEC_H264_ENC   0/
an odd width taken~s/((width | height) \& 1) == 0/(height \& 1) == 0/
too many macroblocks taken~s/<= 8160;/<= 81600;/
a rate of 0 taken~s/return bitrate >= MFC_ENCODE_MIN_RATE \&\& /return /
the header's answers not looked at~s/if (s->header_bytes == 0 || .*$/if (0 \&\&/
more pictures than there are registers~s/ || s->dpbs > MFC_ENCODE_MAX_DPB ||/ || s->dpbs > 32 ||/
the scratch rounded before it is looked at~s/s->scratch = io->rd(io->ctx, MFC_R_E_MIN_SCRATCH);/s->scratch = (io->rd(io->ctx, MFC_R_E_MIN_SCRATCH) + 255) \& ~255u;/
a session that did not start left open~s/^	return mfc_encode_close(s, io) != 0 ? EIO : e;$/	return e;/
a refused close forgotten~s/^		s->state = MFC_S_DEAD;          .*$/		s->state = MFC_S_CLOSED;/
no answer, and the block is not dead~/^mfc_encode_command/,/^}/s/^	s->state = MFC_S_DEAD;$//
a refusal is the end of the block~/^mfc_encode_command/,/^}/s/^		return EBADMSG;$/		s->state = MFC_S_DEAD; return EIO;/
the instance not named~s/^	io->wr(io->ctx, MFC_R_INSTANCE_ID, s->inst);$//
every picture an IDR picture~s/idr ? 1 : 0/1/
the rate's change not told~s/change ? 1u << 2 : 0/0/
a rate told each time~s/ \&\& bitrate != s->bitrate;/;/
a length past the buffer taken~s/if (r->bytes > MFC_ENCODE_STREAM) {/if (0) {/
the firmware spun for~s/MFC_H2R_NAL_START, MFC_R2H_FRAME_DONE, true/MFC_H2R_NAL_START, MFC_R2H_FRAME_DONE, false/
a second session over the first~s/^	if (s->state != MFC_S_CLOSED) {$/	if (0) {/
an open on a dead block~/^mfc_encode_open/,/^}/s/^	if (s->state == MFC_S_DEAD) {$/	if (0) {/
high without its transform~s/p->profile == 2 ? 3u << 12 : 0/0/
baseline with CABAC~s/(p->profile != 0) | /1 | /
a level too low for 60 pictures a second~s/p->fps <= 108000 ? 31 : 32/p->fps <= 108000 ? 31 : 31/
BROKEN
echo "mfc-encode-test: all of it holds, and each of the $caught variants broken on purpose was caught"
