#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's GPU firmware on its way to the service that starts it (drivers/soc/lga/gpu/hakios.lga_gpu_fw.h over
# hakios.lga_gpu_ta.h: the file checked, placed in the GPU's private memory, and the message that hands it over) on
# this machine: tools/lga_gpu_fw_test.c built against the headers under the address and undefined-behaviour
# sanitizers and run on a made-up image of the real one's shape. No firmware is in this repository or needed here.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-fw-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_gpu_fw_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_fw.h drivers/soc/lga/gpu/hakios.lga_gpu_ta.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_fw_test"
"$tmp/lga_gpu_fw_test"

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
    sys.exit("lga-gpu-fw-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-fw-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-gpu-fw-test: caught: $4"
}
mistake hakios.lga_gpu_fw.h '	if (image != len - 4 || (image & 3) != 0 ||' '	if (image > len - 4 || (image & 3) != 0 ||' 'an image shorter than its file'
mistake hakios.lga_gpu_fw.h '(image & 3) != 0 || image <' 'image <' 'an image that is not whole words'
mistake hakios.lga_gpu_fw.h 'image < LGA_GPU_FW_HDR_SIZE + LGA_GPU_FW_INFO_BACK) {' 'image < 4) {' 'an image too short to describe itself'
mistake hakios.lga_gpu_fw.h 'lga_gpu_ta_g32(img) != LGA_GPU_FW_HDR_VERSION || ' '' 'any header version'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_FW_HDR_MAGIC_AT 0x864u' '#define LGA_GPU_FW_HDR_MAGIC_AT 0x860u' 'the header'\''s mark looked for a word early'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_ta_g32(foot) != LGA_GPU_FW_ABI || lga_gpu_ta_g32(foot + 4) != LGA_GPU_FW_FOOT_MAGIC) {' '	if (lga_gpu_ta_g32(foot + 4) != LGA_GPU_FW_FOOT_MAGIC) {' 'any interface version'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_ta_g32(foot) != LGA_GPU_FW_ABI || lga_gpu_ta_g32(foot + 4) != LGA_GPU_FW_FOOT_MAGIC) {' '	if (lga_gpu_ta_g32(foot) != LGA_GPU_FW_ABI) {' 'a footer without its mark'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_FW_ABI          41u' '#define LGA_GPU_FW_ABI          40u' 'the interface version before this one'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_ta_g32(info) != LGA_GPU_FW_INFO_VERSION || head' '	if (head' 'any kind of description'
mistake hakios.lga_gpu_fw.h 'head < LGA_GPU_FW_INFO_MIN || head > LGA_GPU_FW_INFO_BACK ||' 'head > LGA_GPU_FW_INFO_BACK ||' 'a description with too short a head'
mistake hakios.lga_gpu_fw.h 'head < LGA_GPU_FW_INFO_MIN || head > LGA_GPU_FW_INFO_BACK ||' 'head < LGA_GPU_FW_INFO_MIN ||' 'a head that wraps the sum'
mistake hakios.lga_gpu_fw.h 'n > LGA_GPU_FW_ENTRIES ||' 'n > LGA_GPU_FW_ENTRIES + 1 ||' 'more sections than can be'
mistake hakios.lga_gpu_fw.h '	    lga_gpu_ta_g32(info + 12) != LGA_GPU_FW_ENTRY || n >' '	    n >' 'entries of any size'
mistake hakios.lga_gpu_fw.h '	    head + n * LGA_GPU_FW_ENTRY > LGA_GPU_FW_INFO_BACK) {' '	    head > LGA_GPU_FW_INFO_BACK) {' 'entries read past the image'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_ta_g32(info + 16) != LGA_GPU_FW_BVNC_LOW || lga_gpu_ta_g32(info + 20) != LGA_GPU_FW_BVNC_HIGH) {' '	if (lga_gpu_ta_g32(info + 16) != LGA_GPU_FW_BVNC_LOW) {' 'a core that differs in its high word'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_ta_g32(info + 16) != LGA_GPU_FW_BVNC_LOW || lga_gpu_ta_g32(info + 20) != LGA_GPU_FW_BVNC_HIGH) {' '	if (lga_gpu_ta_g32(info + 20) != LGA_GPU_FW_BVNC_HIGH) {' 'a core that differs in its low word'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_fw_g16(info + 32) != LGA_GPU_FW_MAJOR || lga_gpu_fw_g16(info + 34) != LGA_GPU_FW_MINOR) {' '	if (lga_gpu_fw_g16(info + 32) != LGA_GPU_FW_MAJOR) {' 'any minor version'
mistake hakios.lga_gpu_fw.h '	if (lga_gpu_fw_g16(info + 32) != LGA_GPU_FW_MAJOR || lga_gpu_fw_g16(info + 34) != LGA_GPU_FW_MINOR) {' '	if (lga_gpu_fw_g16(info + 34) != LGA_GPU_FW_MINOR) {' 'any major version'
mistake hakios.lga_gpu_fw.h '		if (type == 0 || type >= LGA_GPU_FW_SECTIONS || size > LGA_GPU_FW_PRIVATE) {' '		if (type >= LGA_GPU_FW_SECTIONS || size > LGA_GPU_FW_PRIVATE) {' 'a section of no type'
mistake hakios.lga_gpu_fw.h '		if (type == 0 || type >= LGA_GPU_FW_SECTIONS || size > LGA_GPU_FW_PRIVATE) {' '		if (type == 0 || type > LGA_GPU_FW_SECTIONS + 1 || size > LGA_GPU_FW_PRIVATE) {' 'a section'\''s type used past the table'
mistake hakios.lga_gpu_fw.h '		if (type == 0 || type >= LGA_GPU_FW_SECTIONS || size > LGA_GPU_FW_PRIVATE) {' '		if (type == 0 || type >= LGA_GPU_FW_SECTIONS) {' 'sizes that wrap their sum'
mistake hakios.lga_gpu_fw.h '		sizes[type] += size;' '		sizes[type] = size;' 'a section in two pieces counted as its last'
mistake hakios.lga_gpu_fw.h '	for (unsigned t = LGA_GPU_FW_CODE; t < LGA_GPU_FW_SECTIONS; t++) {' '	for (unsigned t = LGA_GPU_FW_CODE; t < LGA_GPU_FW_CDATA; t++) {' 'the last section'\''s size not looked at'
mistake hakios.lga_gpu_fw.h '[LGA_GPU_FW_CCODE] = 0xc000, [LGA_GPU_FW_CDATA] = 0x4840,' '[LGA_GPU_FW_CCODE] = 0xc000, [LGA_GPU_FW_CDATA] = 0x4000,' 'another image'\''s core memory data'
mistake hakios.lga_gpu_fw.h '	if (fw->body_size > LGA_GPU_FW_OFF_HDR - LGA_GPU_FW_OFF_BODY) {' '	if (fw->body_size > LGA_GPU_FW_OFF_HDR) {' 'a body written over the header'\''s place'
mistake hakios.lga_gpu_fw.h '	fw->body = img + LGA_GPU_FW_HDR_SIZE;' '	fw->body = img;' 'the header handed over as the body'
mistake hakios.lga_gpu_fw.h '	fw->body_size = image - LGA_GPU_FW_HDR_SIZE;' '	fw->body_size = image;' 'a body counted with its header'
mistake hakios.lga_gpu_fw.h '	for (uint32_t off = 0; off < LGA_GPU_FW_PRIVATE; off += 4) {
		wr32(ctx, off, 0);
	}
' '' 'private memory not cleared'
mistake hakios.lga_gpu_fw.h '	for (uint32_t off = 0; off < LGA_GPU_FW_PRIVATE; off += 4) {' '	for (uint32_t off = 0; off <= LGA_GPU_FW_PRIVATE; off += 4) {' 'a word cleared past the private memory'
mistake hakios.lga_gpu_fw.h '			memcpy(w, part[p].from + i, part[p].len - i < 4 ? part[p].len - i : 4);' '			memcpy(w, part[p].from + i, 4);' 'bytes read past the image'\''s end'
mistake hakios.lga_gpu_fw.h '		{ LGA_GPU_FW_OFF_HDR, fw->hdr, fw->hdr_size },' '		{ LGA_GPU_FW_OFF_HDR, fw->body, fw->hdr_size },' 'the body'\''s start where the header goes'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_FW_OFF_BODY     0x3c000u' '#define LGA_GPU_FW_OFF_BODY     0x3c004u' 'the body a word late'
mistake hakios.lga_gpu_fw.h '	lga_gpu_fw_p32(m + 4, (uint32_t)(pa >> 32));' '	lga_gpu_fw_p32(m + 4, (uint32_t)pa);' 'an address'\''s low word twice'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_FW_PA           0xb9f00000ULL' '#define LGA_GPU_FW_PA           0xb9e00000ULL' 'another reserved range'
mistake hakios.lga_gpu_fw.h '	lga_gpu_fw_mem(req + 56, LGA_GPU_FW_OFF_DATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_DATA]);
	lga_gpu_fw_mem(req + 72, LGA_GPU_FW_OFF_RODATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_RODATA]);' '	lga_gpu_fw_mem(req + 72, LGA_GPU_FW_OFF_DATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_DATA]);
	lga_gpu_fw_mem(req + 56, LGA_GPU_FW_OFF_RODATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_RODATA]);' 'data and read-only data in each other'\''s place'
mistake hakios.lga_gpu_fw.h 'LGA_GPU_FW_HEAP_VA + LGA_GPU_FW_OFF_CCODE, lga_gpu_fw_sizes[LGA_GPU_FW_CCODE]);' '0, lga_gpu_fw_sizes[LGA_GPU_FW_CCODE]);' 'core memory code without the firmware'\''s address for it'
mistake hakios.lga_gpu_fw.h '	    (lga_gpu_fw_sizes[LGA_GPU_FW_CDATA] + 0xfffu) & ~0xfffu);' '	    lga_gpu_fw_sizes[LGA_GPU_FW_CDATA]);' 'core memory data not rounded to pages'
mistake hakios.lga_gpu_fw.h '	lga_gpu_fw_p32(req + 120, LGA_GPU_TA_VIA_TF_A);
' '' 'the way the core is started left unsaid'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_TA_PAGE_SHIFT   12u' '#define LGA_GPU_TA_PAGE_SHIFT   14u' 'this kernel'\''s page size said for the service'\''s'
mistake hakios.lga_gpu_fw.h '#define LGA_GPU_TA_SEND         1u' '#define LGA_GPU_TA_SEND         2u' 'another command'
mistake hakios.lga_gpu_fw.h '	memset(req, 0, LGA_GPU_TA_SEND_LEN);' '	memset(req, 0, 128);' 'the rest of the message left as it was'
echo "lga-gpu-fw-test: $n mistakes, all caught"
