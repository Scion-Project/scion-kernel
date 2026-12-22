#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The memory of a Wave6 video codec's session (drivers/media/wave6/hakios.wave6_mem.h): sizes, layout, and the look at
# the firmware file, under the sanitizers; then the same with one rule at a time broken. usage: tools/wave6-mem-test.sh
set -e
cd "$(dirname "$0")/.."
. tools/wave6/mutate.sh
sources=tools/wave6_mem_test.c
subject=drivers/media/wave6/hakios.wave6_mem.h
run
mutant "ten bits in the room of eight" 's/depth > 8 ? stride \* 5 \/ 4 : stride/stride/'
mutant "ten-bit chroma in the room of eight" 's/depth > 8 ? half \* 5 \/ 4 : half/half/'
mutant "rows not to 32" 's/rows = wave6_up(h, 32);/rows = h;/'
mutant "the encoder's stride without its room" 's/(uint64_t)width + 63, 64/(uint64_t)width, 64/'
mutant "the encoder's chroma stride without its room" 's/(uint64_t)width + 31, 32/(uint64_t)width, 32/'
mutant "the luma table's rows on 128" 's/r.luma_table = (uint32_t)wave6_up(wave6_up(w, 256)/r.luma_table = (uint32_t)wave6_up(wave6_up(w, 128)/'
mutant "the chroma table as large as luma's" 's/wave6_up((w + 1) \/ 2, 256)/wave6_up(w, 256)/'
mutant "HEVC's motion vectors of H.264's size" 's/wave6_up(h, 64) \/ 16) \* 16);/wave6_up(h, 64) \/ 16) * 80);/'
mutant "H.264's motion vectors of HEVC's size" 's/wave6_up(h, 16) \/ 16) \* 80);/wave6_up(h, 16) \/ 16) * 16);/'
mutant "the HEVC encoder's motion vectors halved" 's/\* 128);/* 64);/'
mutant "the H.264 encoder's motion vectors on 256" 's/wave6_up(w, 512) \/ 512/wave6_up(w, 256) \/ 256/'
mutant "no small picture for the encoder" 's/^	if (encode) {$/	if (0 \&\& encode) {/'
mutant "a region that starts off a page" 's/(base & (W6_PAGE - 1)) != 0 || //'
mutant "a region that ends off a page" 's/(bytes & (W6_PAGE - 1)) != 0 || //'
mutant "a region past 40 bits" 's/base >> 40 != 0 ||/0 ||/'
mutant "a region over a 4 GB line" 's/ || (base & 0xffffffffu) + bytes > 0x100000000ull) {/) {/'
mutant "a part past the region's end" 's/if (bytes == 0 || bytes > room || wave6_up(bytes, W6_PAGE) > room) {/if (bytes == 0) {/'
mutant "parts not on pages" 's/a->at = at + wave6_up(bytes, W6_PAGE);/a->at = at + bytes;/'
mutant "pictures half laid out" 's/ || wave6_ref_total(b) > (a->end - a->at) \/ count//'
mutant "more pictures than registers" 's/ || count > W6_FB_MAX//'
mutant "the second chroma table on the first" 's/refs\[i\].chroma_half = refs\[i\].chroma_table + b->chroma_table \/ 2;/refs[i].chroma_half = refs[i].chroma_table;/'
mutant "the small picture not counted" 's/ + wave6_up(b->motion, W6_PAGE) + wave6_up(b->small, W6_PAGE);/ + wave6_up(b->motion, W6_PAGE);/'
mutant "the encoder's table not counted" 's/ + (b.small != 0 ? W6_PAGE : 0);/;/'
mutant "a frame in another window" 's/at >> 32 == a->base >> 32 \&\& //'
mutant "a frame over the window's end" 's/ \&\& bytes <= 0x100000000ull - (at & 0xffffffffu);/;/'
mutant "a frame at 0" 's/return at != 0 \&\& /return /'
mutant "a file too short" 's/bytes < W6_FIRMWARE_MIN/bytes < 1/'
mutant "a file too long" 's/if (bytes > most) {/if (0) {/'
mutant "an ELF file" "s/file\[1\] == 'E'/file[1] == 'e'/"
mutant "a zip" "s/file\[0\] == 'P'/file[0] == 'p'/"
mutant "a gzip" 's/file\[1\] == 0x8b/file[1] == 0x8c/'
mutant "a zstd" 's/file\[3\] == 0xfd/file[3] == 0xfc/'
mutant "an empty file" 's/if (zeros == W6_PAGE) {/if (0) {/'
done_all
