#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What a PowerVR core's firmware and the kernel share, and the commands between them
# (drivers/gpu/pvr/hakios.pvr_fwshare.h, hakios.pvr_kccb.h, over the numbers in hakios.pvr_fwif_71.h) on this machine:
# tools/pvr_fwshare_test.c built against the headers under the address and undefined-behaviour sanitizers and run
# against an array standing for the GPU's reserved memory (it counts any access outside it or to the firmware's
# private part) and a model of the firmware's side of the rings. No firmware is in this repository or needed here.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-fwshare-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/pvr_fwshare_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_fwif_71.h drivers/gpu/pvr/hakios.pvr_fwshare.h drivers/gpu/pvr/hakios.pvr_kccb.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_fwshare_test"
"$tmp/pvr_fwshare_test"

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
    sys.exit("pvr-fwshare-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-fwshare-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pvr-fwshare-test: caught: $4"
}
F=hakios.pvr_fwif_71.h
S=hakios.pvr_fwshare.h
K=hakios.pvr_kccb.h
# the numbers
mistake $F '#define PVR71_CONFIG_HEAP       0x1fd0000u' '#define PVR71_CONFIG_HEAP       0x1fc0000u' 'the fixed blocks somewhere else'
mistake $F '#define PVR71_VA_UNCACHED       0x40000000u' '#define PVR71_VA_UNCACHED       0xc0000000u' 'the cached address of a block'
mistake $F '#define PVR71_RAW_HEAP_VA       0xe1c0000000ULL' '#define PVR71_RAW_HEAP_VA       0xc0000000ULL' 'the core memory section by its firmware address'
mistake $F '#define PVR71_KCCB_LOG2         10u' '#define PVR71_KCCB_LOG2         9u' 'a ring of half the commands'
mistake $F '#define PVR71_SZ_KCCB_CMD       0x70u' '#define PVR71_SZ_KCCB_CMD       0x68u' 'a shorter command'
mistake $F '#define PVR71_OI_KCCB           0x4u' '#define PVR71_OI_KCCB           0x8u' 'the ring where its return words go'
mistake $F '#define PVR71_SI_COREMEM_DATA   0x150u' '#define PVR71_SI_COREMEM_DATA   0x158u' 'the core memory address one field on'
mistake $F '#define PVR71_SI_STARTED        0xc0u' '#define PVR71_SI_STARTED        0xc4u' '"started" read from the next word'
mistake $F '#define PVR71_FW_ACTIVE         2u' '#define PVR71_FW_ACTIVE         1u' 'a firmware that is only ready taken for active'
mistake $F '#define PVR71_RC_POW_UNITS      0x14u' '#define PVR71_RC_POW_UNITS      0x18u' 'the power units where the ray-tracing units go'
mistake $F '0x1e0, 0x1e0, 0x0, 0x1e0, 0x0, 0x1e0, 0x68, 0x58, 0x4, 0xc, 0x0, 0x4, 0x8 }' '0x1e0, 0x1e0, 0x0, 0x1e0, 0x0, 0x1e0, 0x68, 0x58, 0x4, 0xc, 0x0, 0x4, 0xc }' 'a size the firmware does not have'
mistake $F '#define PVR71_RTN_EXECUTED      0x1u' '#define PVR71_RTN_EXECUTED      0x2u' '"busy" taken for "executed"'
# the layout
mistake $S '	uint32_t whole = (len + 0xfffu) & ~0xfffu;' '	uint32_t whole = (len + 3u) & ~3u;' 'blocks packed, not 4 KiB apart'
mistake $S '	if (whole == 0 || off > PVR71_CONFIG_HEAP || whole > PVR71_CONFIG_HEAP - off) {' '	if (whole == 0 || off > PVR71_CONFIG_HEAP || whole > PVR71_RAW_SIZE - off) {' 'a block over the fixed ones'
mistake $S '	if (whole == 0 || off > PVR71_CONFIG_HEAP || whole > PVR71_CONFIG_HEAP - off) {' '	if (off > PVR71_CONFIG_HEAP || whole > PVR71_CONFIG_HEAP - off) {' 'a size that wraps to none'
mistake $S '	if (whole == 0 || off > PVR71_CONFIG_HEAP || whole > PVR71_CONFIG_HEAP - off) {' '	if (whole == 0 || whole > PVR71_CONFIG_HEAP - off) {' 'a heap already past its end'
mistake $S '	pvr_share_zero(io, off, (len + 3u) & ~3u);' '	pvr_share_zero(io, off, 4);' 'a block with what was there before, but for its first word'
mistake $S '		io->wr32(io->ctx, at, PVR71_VA_UNCACHED | off);' '		io->wr32(io->ctx, at, off);' 'a block named by its offset alone'
mistake $S '	uint32_t next = PVR71_MAIN_HEAP, align;' '	uint32_t next = 0x100000u, align;' 'blocks in the firmware'\''s private memory'
mistake $S '	pvr_share_zero(io, os, PVR71_SZ_OSINIT);' '	pvr_share_zero(io, os, 0x40);' 'half of this OS'\''s start data left as it was'
mistake $S '	pvr_share_zero(io, si, PVR71_SZ_SYSINIT);' '	pvr_share_zero(io, si, 0x100);' 'most of the system'\''s start data left as it was'
mistake $S '	pvr_share_zero(io, s->conn, PVR71_SZ_CONNECTION);' '	pvr_share_zero(io, s->conn, 8);' 'the connection'\''s second half left as it was'
mistake $S '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_MASK, (1u << PVR71_KCCB_LOG2) - 1);' '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_MASK, 1u << PVR71_KCCB_LOG2);' 'the ring'\''s length for its mask'
mistake $S '	io->wr32(io->ctx, s->fwccb_ctl + PVR71_CCB_MASK, (1u << PVR71_FWCCB_LOG2) - 1);' '	io->wr32(io->ctx, s->fwccb_ctl + PVR71_CCB_MASK, (1u << PVR71_KCCB_LOG2) - 1);' 'the firmware'\''s ring given the kernel'\''s mask'
mistake $S 'PVR71_SD_CONFIG, PVR71_SD_SETTINGS);' 'PVR71_SD_CONFIG, 0);' 'the system'\''s settings left unsaid'
mistake $S 'PVR71_OD_CONFIG, PVR71_OD_TWO_CATALOGUES);' 'PVR71_OD_CONFIG, 0);' 'the second catalogue kept to itself'
mistake $S '	io->wr32(io->ctx, os + PVR71_OI_HWR_DUMP_LIMIT, 1);' '	io->wr32(io->ctx, os + PVR71_OI_HWR_DUMP_LIMIT, 0);' 'no limit on the firmware'\''s dumps'
mistake $S '	pvr_share_w64(io, si + PVR71_SI_FAULT_PA, cfg->reserved_pa + s->fault);' '	pvr_share_w64(io, si + PVR71_SI_FAULT_PA, s->fault);' 'the fault page by its offset, not its address'
mistake $S '		io->wr32(io->ctx, s->fault + i, 0xdeadbeefu);   /* what a faulting read sees: plainly not data */' '		io->wr32(io->ctx, s->fault, 0xdeadbeefu);' 'a fault page marked in its first word only'
mistake $S '	io->wr32(io->ctx, off + 4, (uint32_t)(value >> 32));' '	io->wr32(io->ctx, off + 4, 0);' 'the top half of every 64-bit address dropped'
mistake $S '	pvr_share_w64(io, si + PVR71_SI_USC_BASE, PVR71_USC_BASE);' '	pvr_share_w64(io, si + PVR71_SI_USC_BASE, PVR71_PDS_BASE);' 'two heaps at one address'
mistake $S '	io->wr32(io->ctx, align, PVR71_ALIGN_KM_N);' '	io->wr32(io->ctx, align, PVR71_ALIGN_KM_N + 1);' 'a count one over the list'
mistake $S '		io->wr32(io->ctx, align + 4 + i * 4, km[i]);' '		io->wr32(io->ctx, align + i * 4, km[i]);' 'the list written over its count'
mistake $S '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_CORE_HZ, cfg->core_hz);' '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_CORE_HZ, cfg->soc_hz);' 'the timer'\''s clock for the core'\''s'
mistake $S '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_APM_PERSISTENT, 1);' '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_APM_PERSISTENT, 0);' 'an idle time the firmware may change'
mistake $S '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_RAC_UNITS, cfg->rac_units);' '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_RAC_UNITS, cfg->pow_units);' 'ray-tracing units a core may not have'
mistake $S '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_WDG_US, PVR71_WDG_US);' '	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_WDG_US, 0);' 'no watchdog period'
mistake $S '	io->wr32(io->ctx, si + PVR71_SI_MARKER, 1);' '	io->wr32(io->ctx, si + PVR71_SI_MARKER, 0);' 'no marker'
mistake $S '	io->wr32(io->ctx, si + PVR71_SI_APM_MS, cfg->apm_ms);' '	io->wr32(io->ctx, si + PVR71_SI_APM_MS, 1);' 'the stock idle time, which nothing here can serve'
mistake $S '		pvr_share_w64(io, si + PVR71_SI_COREMEM_DATA, PVR71_RAW_HEAP_VA + cfg->coremem_off);' '		pvr_share_w64(io, si + PVR71_SI_COREMEM_DATA, cfg->reserved_pa + cfg->coremem_off);' 'the core memory section by its physical address'
mistake $S '	if (cfg->coremem_off != 0) {' '	if (cfg->coremem_off == 0) {' 'the core memory section told when it was not given'
mistake $S '	    cfg->coremem_off >= PVR71_MAIN_HEAP || (cfg->coremem_off & 0xfffu) != 0) {' '	    (cfg->coremem_off & 0xfffu) != 0) {' 'a section outside the private part'
mistake $S '	    cfg->coremem_off >= PVR71_MAIN_HEAP || (cfg->coremem_off & 0xfffu) != 0) {' '	    cfg->coremem_off >= PVR71_MAIN_HEAP) {' 'a section not on a page'
mistake $S '	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->pow_units == 0 ||' '	if (cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->pow_units == 0 ||' 'a core with no clock'
mistake $S '	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->pow_units == 0 ||' '	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->pow_units == 0 ||' 'an idle time of nothing'
mistake $S '	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->pow_units == 0 ||' '	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->rac_units == 0 ||' 'a core refused for having no ray tracing'
mistake $S '	s->end = next;
	/* last: everything above is in place when the firmware reads this */
	io->wr32(io->ctx, s->conn + PVR71_CC_OS, PVR71_OS_READY);' '	io->wr32(io->ctx, s->conn + PVR71_CC_OS, PVR71_OS_READY);
	s->end = next;
	io->wr32(io->ctx, s->conn + 8, 0);' '"ready" not the last word written'
mistake $S '	return io->rd32(io->ctx, s->conn + PVR71_CC_FW) == PVR71_FW_ACTIVE;' '	return io->rd32(io->ctx, s->conn + PVR71_CC_FW) != 0;' 'any word from the firmware taken for active'
mistake $S '	return io->rd32(io->ctx, s->sysinit + PVR71_SI_STARTED) != 0;' '	return io->rd32(io->ctx, s->sysinit + PVR71_SI_MARKER) != 0;' 'the kernel'\''s own marker taken for "started"'
# the rings
mistake $K '	if (((wr + 1) & mask) == rd) {' '	if (wr == rd && wr != 0) {' 'a full ring written over'
mistake $K '	if (((wr + 1) & mask) == rd) {' '	if (wr + 1 == rd) {' 'full not seen across the wrap'
mistake $K '	if (wait) {
		io->wr32(io->ctx, s->kccb_rtn + wr * 4u, 0);
	}' '	(void)wait;' 'an old answer left where the new one is waited for'
mistake $K '	if (wait) {
		io->wr32(io->ctx, s->kccb_rtn + wr * 4u, 0);' '	if (wait || 1) {
		io->wr32(io->ctx, s->kccb_rtn + wr * 4u, 0);' 'a return word cleared that nobody asked to wait for'
mistake $K '	pvr_share_zero(io, cmd, PVR71_SZ_KCCB_CMD);' '	pvr_share_zero(io, cmd, 8);' 'the last command'\''s payload left in the slot'
mistake $K '		io->wr32(io->ctx, cmd + PVR71_CMD_DATA + i * 4u, data[i]);' '		io->wr32(io->ctx, cmd + 4 + i * 4u, data[i]);' 'the payload a word early'
mistake $K '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_WRITE, (wr + 1) & mask);
	flush(io->ctx);' '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_WRITE, (wr + 1) & mask);' 'the index not flushed'
mistake $K '	flush(io->ctx);                                 /* the whole command, before the index that shows it */
	io->wr32' '	io->wr32' 'the command not flushed before its index'
mistake $K '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_WRITE, (wr + 1) & mask);' '	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_WRITE, wr + 1);' 'an index that leaves the ring'
mistake $K '	if (words * 4u > PVR_KCCB_DATA_MAX || pvr_ccb_indexes' '	if (pvr_ccb_indexes' 'a payload longer than a command'
mistake $K '	return (*wr > mask || *rd > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;' '	return (*rd > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;' 'a write index outside the ring followed'
mistake $K '	return (*wr > mask || *rd > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;' '	return (*wr > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;' 'a read index outside the ring believed'
mistake $K '	return (*wr > mask || *rd > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;' '	return (*wr > mask || *rd > mask) ? -1 : 0;' 'a ring whose mask changed'
mistake $K '	return ((slot - rd) & mask) >= ((wr - rd) & mask);' '	return rd > slot;' 'consumed not seen across the wrap'
mistake $K '	return ((slot - rd) & mask) >= ((wr - rd) & mask);' '	return ((slot - rd) & mask) > ((wr - rd) & mask);' 'the next free slot taken for unread'
mistake $K '	return rtn == PVR71_RTN_EXECUTED ? 1 : -1;' '	return (rtn & PVR71_RTN_EXECUTED) ? 1 : -1;' 'executed with an error bit taken for success'
mistake $K '	if (rtn == 0) {
		return 0;
	}
	return rtn' '	return rtn' 'no answer yet taken for an error'
mistake $K '	if (slot >= (1u << PVR71_KCCB_LOG2)) {
		return -1;
	}
	rtn' '	rtn' 'a return word read from past the ring'
mistake $K '	return (int)((wr - rd) & ((1u << PVR71_FWCCB_LOG2) - 1));' '	return (int)(wr - rd);' 'messages miscounted across the wrap'
mistake $K '	return io->rd32(io->ctx, s->fwccb + rd * PVR71_SZ_FWCCB_CMD + PVR71_CMD_TYPE);' '	return io->rd32(io->ctx, s->fwccb + wr * PVR71_SZ_FWCCB_CMD + PVR71_CMD_TYPE);' 'the newest message shown as the oldest'
echo "pvr-fwshare-test: $n mistakes, all caught"
