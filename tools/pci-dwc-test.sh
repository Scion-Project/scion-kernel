#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A PCI function's configuration space and the DesignWare PCIe core's common part (drivers/soc/pci/hakios.pci_cfg.h,
# hakios.dwc_pcie.h, hakios.dwc_pcie_regs.h: what the root complexes' drivers set a port and an endpoint up with) on
# this machine: tools/pci_dwc_test.c built against them under the address and undefined-behaviour sanitizers, and run
# against a made-up endpoint and a model of the core, in both layouts of the iATU. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pci-dwc-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/pci_dwc_test.c -o "$2"
}
build drivers/soc/pci "$tmp/pci_dwc_test"
"$tmp/pci_dwc_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/pci/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pci-dwc-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pci-dwc-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pci-dwc-test: caught: $4"
}
mistake hakios.pci_cfg.h '} else if (mask) {' '} else {' 'an absent 32-bit BAR taken for one of 4 GB'
mistake hakios.pci_cfg.h 'at < PCI_CFG_CAP_FIRST || (at & 3)' 'at < PCI_CFG_CAP_FIRST' 'an unaligned capability pointer followed'
mistake hakios.pci_cfg.h 'bars[i].size > bars[pick].size' 'bars[i].size < bars[pick].size' 'the smallest BAR placed first'
mistake hakios.pci_cfg.h 'if (!bars[pick].is64 && a + bars[pick].size > 0x100000000ull) {' 'if (0) {' 'a 32-bit BAR placed above 4 GB'
mistake hakios.pci_cfg.h 'c->wr32(c->ctx, off, was);' '(void)was;' 'a probed BAR not put back'
mistake hakios.dwc_pcie.h 'dwc_dbi_wr(p, DWC_MISC_CONTROL_1, misc & ~DWC_DBI_RO_WR_EN);' '(void)misc;' 'the read-only fields left open'
mistake hakios.dwc_pcie.h 'bus == 1 ? DWC_ATU_TYPE_CFG0 : DWC_ATU_TYPE_CFG1' 'bus == 1 ? DWC_ATU_TYPE_CFG1 : DWC_ATU_TYPE_CFG0' 'type 0 and type 1 requests swapped'
mistake hakios.dwc_pcie.h '(dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL) & 0xffff) | DWC_EXP_LNKCTL_RETRAIN' 'dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL) | DWC_EXP_LNKCTL_RETRAIN' 'a retrain that clears the link status'
mistake hakios.dwc_pcie.h '(uint32_t)(base + size - 1)' '(uint32_t)(base + size)' 'a window one byte too long'
mistake hakios.dwc_pcie_regs.h '((uint32_t)(dev) << 19)' '((uint32_t)(dev) << 20)' 'the device number in the wrong bits'
echo "pci-dwc-test: $n mistakes, all caught"
