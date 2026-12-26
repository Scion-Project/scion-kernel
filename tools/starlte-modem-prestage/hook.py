#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Run in a copy of xnuloader/sboot: xnu_boot.c calls cppre.c's cp_pre_stage() once the MMU is known to be off, and enters the
kernel slot it returns; build.sh links cppre.c. Every place is asserted, so a changed loader is an error, not a bad image."""
from pathlib import Path

ANCHOR = '''        return fatal(log, -11, "MMU ALREADY ON");
    boot_info();
'''
HOOK = '''    {
        uintptr_t cp_pre_stage(uint64_t);
        uintptr_t slot = cp_pre_stage(el);
        if (slot) {
            star_fb_restore((uint32_t)log[77]);
            log[10] = 0x200;
            log[15] = slot;
            log[17] = fdt;
            clean_bytes(LOG_BASE, LOG_BASE + PAGE_SIZE);
            __asm__ volatile("ic iallu; dsb sy; isb" : : : "memory");
            return slot;
        }
    }
'''
p = Path('xnu_boot.c')
t = p.read_text(encoding='utf8')
assert t.count(ANCHOR) == 1, 'xnu_boot.c: the place for the call was not found'
p.write_text(t.replace(ANCHOR, ANCHOR + HOOK), encoding='utf8')

b = Path('build.sh')
s = b.read_text(encoding='utf8')
for old, new in (('image xnu_boot xnu_boot.S xnu_boot.c ', 'image xnu_boot xnu_boot.S xnu_boot.c cppre.c '),
                 ('if [ -f ../../starbite/engineer/build.sh ]; then', 'if false; then')):
    assert s.count(old) == 1, 'build.sh: not found: ' + old
    s = s.replace(old, new)
b.write_text(s, encoding='utf8')
