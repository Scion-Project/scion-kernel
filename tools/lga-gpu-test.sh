#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Tensor G5's GPU from off to a powered, clocked, identified PowerVR core and back, as this kernel does it
# (drivers/soc/lga/gpu/hakios.lga_gpu_seq.h over drivers/gpu/pvr/hakios.pvr_core.h, and the messages of its service in
# Trusty, drivers/soc/lga/gpu/hakios.lga_gpu_ta.h; what the Pixel 10's GPU driver,
# hakios.lga_gpu.c, is made of) on this machine: tools/lga_gpu_test.c built against them under the address and
# undefined-behaviour sanitizers and run against a model of the subsystem. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_gpu_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_seq.h drivers/soc/lga/gpu/hakios.lga_gpu_ta.h drivers/gpu/pvr/hakios.pvr_core.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_test"
"$tmp/lga_gpu_test"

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
    sys.exit("lga-gpu-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-gpu-test: caught: $4"
}
mistake hakios.pvr_core.h 'uint64_t high = io->rd32(io->ctx, off + 4);
	return high << 32 | io->rd32(io->ctx, off);' 'uint64_t high = io->rd32(io->ctx, off);
	return high << 32 | io->rd32(io->ctx, off + 4);' 'a wide register'\''s two words the wrong way round'
mistake hakios.pvr_core.h '{ { 71, 2, 2448, 1212 },' '{ { 71, 2, 2448, 1213 },' 'another core'\''s number in the table'
mistake hakios.pvr_core.h '(uint16_t)(id >> 48), (uint16_t)(id >> 32), (uint16_t)(id >> 16), (uint16_t)id' '(uint16_t)(id >> 48), (uint16_t)(id >> 32), (uint16_t)id, (uint16_t)(id >> 16)' 'the config and the core'\''s number swapped'
mistake hakios.pvr_core.h 'if (k->branch == b.branch && k->version == b.version && k->config == b.config && k->core == b.core) {' 'if (k->branch == b.branch && k->config == b.config && k->core == b.core) {' 'any version of the core taken for the known one'
mistake hakios.pvr_core.h 'if (k->branch == b.branch && k->version == b.version && k->config == b.config && k->core == b.core) {' 'if (k->branch == b.branch && k->version == b.version && k->config == b.config) {' 'any core of the family taken for the known one'
mistake hakios.pvr_core.h '	if (first != second) {
		return "the GPU core'\''s identity did not read the same twice";
	}
' '	(void)second;
' 'an identity that changes between reads believed'
mistake hakios.pvr_core.h 'if (first == 0 || first == ~0ULL) {' 'if (first == ~0ULL) {' 'a bus that reads zero given another reason'
mistake hakios.pvr_core.h 'if (first == 0 || first == ~0ULL) {' 'if (first == 0) {' 'a bus that reads all ones given another reason'
mistake hakios.pvr_core.h '		if (io->rd32(io->ctx, PVR_CR_TIMER + 4) == high) {' '		if (io->rd32(io->ctx, PVR_CR_TIMER + 4) == high || n == 0) {' 'a timer read across a carry believed'
mistake hakios.pvr_core.h '#define PVR_TIMER_TRIES         3' '#define PVR_TIMER_TRIES         2' 'the timer given up on after two tries'
mistake hakios.pvr_core.h '*count = ((uint64_t)high << 32 | low) & PVR_TIMER_VALUE;' '*count = ((uint64_t)high << 32 | low);' 'the flag above the count counted'
mistake hakios.pvr_core.h '	io->wait_us(io->ctx, gap_us);
' '	io->wait_us(io->ctx, gap_us / 2);
' 'the clock judged over half the time it was told'
mistake hakios.pvr_core.h '	{ 0xe240, false, "SLC_FAULT_STOP_STATUS" },
' '' 'a register of the survey dropped'
mistake hakios.pvr_core.h '{ 0xe260, true, "SLC_STATUS_DEBUG" }' '{ 0xfffc, true, "SLC_STATUS_DEBUG" }' 'a wide register across the end of the view'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_GATE_OPEN       0x0u' '#define LGA_GPU_GATE_OPEN       0x1u' 'a value the gate'\''s register does not take'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_GATE_CLOSED     0x8u' '#define LGA_GPU_GATE_CLOSED     0x0u' 'the gate opened for closed: the subsystem cut under it'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_GATE_POLLS      100u' '#define LGA_GPU_GATE_POLLS      50u' 'a slow gate given up on at half the time'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_GATE_POLLS      100u' '#define LGA_GPU_GATE_POLLS      300u' 'a dead gate waited on three times as long'
mistake hakios.lga_gpu_seq.h '	hw->wr32(hw->ctx, LGA_GPU_CONTROL, 0, value);
	for' '	*seen = hw->rd32(hw->ctx, LGA_GPU_CONTROL, 0);
	hw->wr32(hw->ctx, LGA_GPU_CONTROL, 0, value);
	for' 'the gate'\''s register read before it is written'
mistake hakios.lga_gpu_seq.h '		if (*seen & LGA_GPU_GATE_ACK) {' '		if (1) {' 'the gate not waited for'
mistake hakios.lga_gpu_seq.h '#define   LGA_GPU_PFSM_VALID    (1u << 5)' '#define   LGA_GPU_PFSM_VALID    (1u << 4)' 'the wrong bit taken for a valid clock'
mistake hakios.lga_gpu_seq.h '#define   LGA_GPU_PFSM_ERRORS   ((1u << 8) | (1u << 9))' '#define   LGA_GPU_PFSM_ERRORS   (1u << 8)' 'one of the clock'\''s errors passed over'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_PFSM_STATUS     0x8u' '#define LGA_GPU_PFSM_STATUS     0x4u' 'the clock'\''s state read from the wrong word'
mistake hakios.lga_gpu_seq.h 'if (!(s->pfsm & LGA_GPU_PFSM_VALID) || (s->pfsm & LGA_GPU_PFSM_ERRORS)) {' 'if (0) {' 'the core read with no valid clock'
mistake hakios.lga_gpu_seq.h '	if (!lga_gpu_gate(hw, LGA_GPU_GATE_OPEN, &s->control)) {
		return "the GPU'\''s power gate did not acknowledge opening: nothing more is written, its subsystem is left on";
	}
' '	(void)lga_gpu_gate(hw, LGA_GPU_GATE_OPEN, &s->control);
' 'the core read behind a gate that never opened'
mistake hakios.lga_gpu_seq.h '	const char *why = hw->power(hw->ctx, true);
	if (why != NULL) {
		return why;
	}
' '	const char *why = hw->power(hw->ctx, true);
' 'the subsystem touched after the CPM refused it'
mistake hakios.lga_gpu_seq.h '(s->core = pvr_core_known(s->id)) == NULL) {' '(s->core = pvr_core_known(s->id)) == NULL && s->id == 0) {' 'a core this kernel does not know left running'
mistake hakios.lga_gpu_seq.h '	if (why != NULL) {
		(void)lga_gpu_power_off(hw, s);' '	if (why != NULL && s->pfsm == 0) {
		(void)lga_gpu_power_off(hw, s);' 'a GPU that failed its checks left powered'
mistake hakios.lga_gpu_seq.h '	if (!lga_gpu_gate(hw, LGA_GPU_GATE_CLOSED, &s->control)) {
		return "the GPU'\''s power gate did not acknowledge closing: its subsystem is left on";
	}
	return hw->power(hw->ctx, false);' '	(void)lga_gpu_gate(hw, LGA_GPU_GATE_CLOSED, &s->control);
	return hw->power(hw->ctx, false);' 'the subsystem cut under a gate that did not close'
mistake hakios.lga_gpu_seq.h '	return hw->power(hw->ctx, false);' '	return NULL;' 'the subsystem left on after the gate closed'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_SLC_ENTRIES     128u' '#define LGA_GPU_SLC_ENTRIES     127u' 'the last kind of request left to the shared cache'
mistake hakios.lga_gpu_seq.h '#define LGA_GPU_SLC_STRIDE      0x20u' '#define LGA_GPU_SLC_STRIDE      0x4u' 'the shared cache'\''s table taken for words side by side'
mistake hakios.lga_gpu_seq.h '		return why;
	}
	for (uint32_t i' '	}
	for (uint32_t i' 'the shared cache'\''s table written with the subsystem off'
mistake hakios.lga_gpu_ta.h '	if (len != LGA_GPU_TA_RSP_LEN) {' '	if (len < LGA_GPU_TA_RSP_LEN) {' 'a longer answer taken for the service'\''s'
mistake hakios.lga_gpu_ta.h '	if (lga_gpu_ta_g32(rsp) != command) {' '	if (lga_gpu_ta_g32(rsp) != command && lga_gpu_ta_g32(rsp) != 1) {' 'another command'\''s answer taken'
mistake hakios.lga_gpu_ta.h '	*result = lga_gpu_ta_g32(rsp + 4);' '	*result = lga_gpu_ta_g32(rsp + 4) & 0xffff;' 'half of the service'\''s result'
mistake hakios.lga_gpu_ta.h '	memset(req, 0, LGA_GPU_TA_REQ_LEN);' '	memset(req, 0, LGA_GPU_TA_REQ_LEN / 2);' 'a ping with whatever was in its second word'
echo "lga-gpu-test: $n mistakes, all caught"
