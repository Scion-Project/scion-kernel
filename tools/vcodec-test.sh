#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The interface every hardware video codec of this kernel is written to (drivers/media/codec/hakios.vcodec.h): what a
# block can do, where a picture's planes are, which encoder settings cannot be. Under the sanitizers; then the same
# with one rule at a time broken. usage: tools/vcodec-test.sh
set -e
cd "$(dirname "$0")/.."
. tools/wave6/mutate.sh
sources=tools/vcodec_test.c
subject=drivers/media/codec/hakios.vcodec.h
run
mutant "a decoder found for an encoder" 's/c->codec != codec || c->encode != encode/c->codec != codec/'
mutant "a format shifted past its word" 's/format >= VCODEC_FORMATS || !(c->formats & (1u << format))/!(c->formats \& (1u << format))/'
mutant "a format it does not have" 's/ || !(c->formats & (1u << format))) {/) {/'
mutant "the first row alone" 's/^			reason = "the block does not take a picture of this size";$/&\n			break;/'
mutant "any size" 's/width < c->min_width || height < c->min_height || width > c->max_width || height > c->max_height/0/'
mutant "too low" 's/ || height < c->min_height//'
mutant "too high" 's/ || height > c->max_height//'
mutant "no reason" 's/^		\*why = reason;$//'
mutant "a layout too wide" 's/ || width > 16384//'
mutant "a stride off its alignment" 's/^	stride = (stride + stride_align - 1) & .*$//'
mutant "alignments that are no power of two" 's/(stride_align & (stride_align - 1)) != 0 || //'
mutant "a stride alignment of nothing" 's/stride_align == 0 ||$/0 ||/'
mutant "odd rows" 's/row_align < 2 || //'
mutant "row alignments that are no power of two" 's/ || (row_align & (row_align - 1)) != 0) {/) {/'
mutant "P010 in one byte" 's/(format == VCODEC_P010 ? 2 : 1);/1;/'
mutant "an odd width's last chroma pair" 's/((uint64_t)width + (width & 1))/(uint64_t)width/'
mutant "a plane past 31 bits" 's/^	if (stride \* rows > 0x7fffffffu) {$/	if (0) {/'
mutant "chroma as large as luma" 's/(uint32_t)(stride \* rows \/ 2)/(uint32_t)(stride * rows)/'
mutant "4:2:2 in a 4:2:0 surface" 's/^	if (i->chroma != 1) {$/	if (0) {/'
mutant "nine bits in eight" 's/i->depth == 8 ? VCODEC_NV12/i->depth < 10 ? VCODEC_NV12/'
mutant "twelve bits in ten" 's/i->depth == 10 ? VCODEC_P010/i->depth >= 10 ? VCODEC_P010/'
mutant "an encoder of an odd height" 's/ || (c->height & 1) != 0//'
mutant "no frames a second" 's/c->frame_rate < 1 || //'
mutant "too many frames a second" 's/ || c->frame_rate > 960//'
mutant "a rate control that is none" 's/c->rate >= VCODEC_RATES || //'
mutant "quantiser limits crossed" 's/c->min_qp > c->max_qp || //'
mutant "a quantiser past 51" 's/ || c->max_qp > 51//'
mutant "a quantiser below its limit" 's/c->qp < c->min_qp || //'
mutant "a quantiser above its limit" 's/ || c->qp > c->max_qp//'
mutant "less than a bit a picture" 's/c->bitrate <= c->frame_rate || //'
mutant "a bit rate past the last" 's/ || c->bitrate > 1500000000u//'
mutant "a largest rate below the rate" 's/c->max_bitrate < c->bitrate || //'
mutant "a largest rate past the last" 's/ || c->max_bitrate > 1500000000u//'
mutant "no largest rate refused" 's/c->max_bitrate != 0 \&\& //'
mutant "no buffer" 's/c->buffer_ms < 10 || //'
mutant "a buffer of minutes" 's/ || c->buffer_ms > 100000//'
mutant "a level no standard has" 's/^	if (c->level > 62) {$/	if (0) {/'
mutant "an error with no name" 's/e >= 0 \&\& e < VCODEC_ERRS ? names\[e\]/e >= 0 \&\& e < VCODEC_ERRS - 1 ? names[e]/'
done_all
