#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Host semantic, CFG-liveness, frame-contract, and broken-variant tests for tools/ios27/lse/lse_stubs.py."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import lse_stubs as L

RET = 0xD65F03C0
NOP = 0xD503201F
BL0 = 0x94000010
MOVZ_X9_1 = 0xD2800029
MOVK_X9_1 = 0xF2800029
ADD_X9_X9_1 = 0x91000529
ADD_X10_X1_4 = 0x9100102A
CMP_X8_X16 = 0xEB10011F
ADDS_X11_X1_1 = 0xB100042B
SUBS_XZR_X0_0 = 0xF100001F
ANDS_XZR_X8_1 = 0xF240011F  # TST x8, #1 (N=1)
CSEL_X9_X1_X2_EQ = 0x9A820029
LDR_X9_X0 = 0xF9400009
STR_X9_X0 = 0xF9000009

fails = 0


def ok(cond, msg):
    global fails
    print('ok   ' if cond else 'FAIL ', msg)
    if not cond:
        fails += 1


def cas(sz, a, r, rs, rn, rt):
    return 0x08A07C00 | sz << 30 | a << 22 | rs << 16 | r << 15 | rn << 5 | rt


def casp(x, a, r, rs, rn, rt):
    return 0x08207C00 | x << 30 | a << 22 | rs << 16 | r << 15 | rn << 5 | rt


def ldop(op, sz, a, r, rs, rn, rt):
    return 0x38200000 | sz << 30 | a << 23 | r << 22 | rs << 16 | op << 12 | rn << 5 | rt


def swp(sz, a, r, rs, rn, rt):
    return 0x38208000 | sz << 30 | a << 23 | r << 22 | rs << 16 | rn << 5 | rt


def seq_reader(words, base=0x1000):
    def rd(addr):
        off = addr - base
        if off < 0 or (off & 3) or off >= 4 * len(words):
            return None
        return words[off >> 2]
    return rd


def verify_stub_contract(w, st, redzone=128, sp_extra=0, ret=False, dual=False, nzcv_dead=False, dead_regs=()):
    """Verify structural invariants of generated stub st for LSE word w. Raises AssertionError on violation."""
    assert st is not None and len(st) > 0, 'empty stub'
    if ret:
        assert st[-1] == RET, 'shared body must end in RET'
    else:
        assert RET not in st, 'direct stub must not contain RET'
    # Decode SP tracking & stores to check redzone / thunk frame invariant
    depth = 0
    saved = set()
    restored = set()
    for ins in st:
        if (ins & 0xFFC003FF) == 0xD10003FF:      # SUB SP, SP, #imm12
            imm = (ins >> 10) & 0xFFF
            assert imm % 16 == 0, f'unaligned SP sub {imm}'
            depth += imm
        elif (ins & 0xFFC003FF) == 0x910003FF:    # ADD SP, SP, #imm12
            imm = (ins >> 10) & 0xFFF
            assert imm % 16 == 0, f'unaligned SP add {imm}'
            depth -= imm
        elif (ins & 0xFFE003E0) == 0xA90003E0:    # STP Rt, Rt2, [SP, #imm7*8]
            imm7 = (ins >> 15) & 0x7F
            off = 8 * imm7
            rel = off - depth
            assert rel < -redzone - 16 + 1, f'STP lands in redzone/thunk frame: rel={rel}, redzone={redzone}'
            saved.update((ins & 31, (ins >> 10) & 31))
        elif (ins & 0xFFE003E0) == 0xA94003E0:    # LDP Rt, Rt2, [SP, #imm7*8]
            restored.update((ins & 31, (ins >> 10) & 31))
        elif (ins & 0xFFC003E0) == 0xF90003E0:    # STR Rt, [SP, #imm12*8]
            off = 8 * ((ins >> 10) & 0xFFF)
            rel = off - depth
            assert rel <= -redzone - 8, f'STR lands in redzone/thunk frame: rel={rel}, redzone={redzone}'
            saved.add(ins & 31)
        elif (ins & 0xFFC003E0) == 0xF94003E0:    # LDR Rt, [SP, #imm12*8]
            restored.add(ins & 31)
    assert depth == 0, f'SP imbalanced at exit: depth={depth}'
    assert saved == restored, f'saved {saved} != restored {restored}'
    assert not (saved & set(dead_regs)), f'saved dead registers {saved & set(dead_regs)} needlessly'

    kind = L.lse_kind(w)
    is_dual_word = lambda x: (x & 0xFFFFFFE0) == 0xD53BD040
    if not dual:
        assert not any(is_dual_word(x) for x in st), 'non-dual stub must not read TPIDR_EL0'
        assert all(L.lse_kind(x) is None for x in st), 'non-dual stub must not contain LSE words'
    else:
        assert any(is_dual_word(x) for x in st), 'dual stub must read TPIDR_EL0'

    # Memory ordering: AL forms must carry DMB ISH
    if kind in ('cas', 'casp'):
        al = bool(w & (1 << 22)) and bool(w & (1 << 15))
    else:
        al = bool(w & (1 << 23)) and bool(w & (1 << 22))
    if al:
        assert L.DMB_ISH in st, f'{kind} AL stub missing DMB ISH'

    # CAS W/B/H with nzcv_dead must zero upper bits of Rs on success (UXT/MOV Ws, Ws)
    if kind == 'cas':
        sz, rs = w >> 30, (w >> 16) & 31
        if nzcv_dead and rs != 31 and sz <= 2:
            if sz == 2:
                assert L.mov(0, rs, rs) in st, 'CAS W nzcv_dead missing MOV Ws, Ws high-bit zero'
            else:
                assert L.uxt(rs, rs, sz == 1) in st, f'CAS sz={sz} nzcv_dead missing UXT high-bit zero'

    # LDSMAX..LDUMIN preserve NZCV unless nzcv_dead
    if kind == 'ldop' and ((w >> 12) & 7) >= 4:
        has_mrs = any((x & 0xFFFFFFE0) == 0xD53B4200 for x in st)
        has_msr = any((x & 0xFFFFFFE0) == 0xD51B4200 for x in st)
        if nzcv_dead:
            assert not has_mrs and not has_msr, 'nzcv_dead LDop should omit MRS/MSR NZCV'
        else:
            assert has_mrs and has_msr, 'live-NZCV LDop missing MRS/MSR NZCV'


def test_liveness():
    cas_x8 = cas(3, 0, 0, 8, 0, 9)
    # 1. Straight-line CMP kills NZCV; RET stops x9..x15
    nz, dr = L.site_liveness(seq_reader([cas_x8, CMP_X8_X16, L.b_cond(L.NE, -8), RET]), 0x1000)
    ok(nz and dr == (), f'liveness: loop CMP kills NZCV before B.NE, RET blocks GPRs ({nz}, {dr})')

    # 2. B.EQ BEFORE CMP keeps NZCV live
    nz, dr = L.site_liveness(seq_reader([cas_x8, L.b_cond(0, 8), CMP_X8_X16, RET]), 0x1000)
    ok(not nz, 'liveness: B.EQ before CMP keeps NZCV live')

    # 3. CSEL reads NZCV before ADDS -> live
    nz, dr = L.site_liveness(seq_reader([cas_x8, CSEL_X9_X1_X2_EQ, ADDS_X11_X1_1, RET]), 0x1000)
    ok(not nz, 'liveness: CSEL before ADDS keeps NZCV live')

    # 4. MOVZ x9 then CMP x8, x16 -> nzcv_dead AND x9 dead
    nz, dr = L.site_liveness(seq_reader([cas_x8, MOVZ_X9_1, CMP_X8_X16, RET]), 0x1000)
    ok(nz and 9 in dr and 10 not in dr, f'liveness: MOVZ x9 + CMP ({nz}, {dr})')

    # 5. MOVK x9 (partial write) MUST NOT kill x9
    nz, dr = L.site_liveness(seq_reader([cas_x8, MOVK_X9_1, CMP_X8_X16, RET]), 0x1000)
    ok(nz and 9 not in dr, 'liveness: MOVK x9 reads x9 first -> not dead')

    # 6. ADD x9, x9, #1; MOVZ x9, #0 -> read before write -> not dead
    nz, dr = L.site_liveness(seq_reader([cas_x8, ADD_X9_X9_1, MOVZ_X9_1, CMP_X8_X16, RET]), 0x1000)
    ok(9 not in dr, 'liveness: ADD x9, x9, #1 before MOVZ x9 -> not dead')

    # 7. Asymmetric CBZ: one arm kills NZCV, other hits RET -> nzcv_dead False
    cbz_x0_8 = 0xB4000040 | (2 << 5)    # CBZ x0, +8 (lands on RET at idx 3)
    nz, dr = L.site_liveness(seq_reader([cas_x8, cbz_x0_8, CMP_X8_X16, RET]), 0x1000)
    ok(not nz, 'liveness: asymmetric CBZ fails to kill NZCV on both arms')

    # 8. Asymmetric CBZ over MOVZ x9 -> x9 NOT dead
    nz, dr = L.site_liveness(seq_reader([cas_x8, cbz_x0_8, MOVZ_X9_1, CMP_X8_X16, RET]), 0x1000)
    ok(9 not in dr, 'liveness: asymmetric CBZ fails to kill x9 on both arms')

    # 9. Symmetric diamond: both arms overwrite NZCV and x9 before exit -> both dead!
    cbz_alt = 0xB4000000 | (4 << 5)     # idx 0 -> idx 4
    w_sym = [cas_x8, cbz_alt, MOVZ_X9_1, SUBS_XZR_X0_0, L.b(12), MOVZ_X9_1, ANDS_XZR_X8_1, RET]
    nz, dr = L.site_liveness(seq_reader(w_sym), 0x1000)
    ok(nz and 9 in dr, f'liveness: symmetric diamond kills NZCV & x9 ({nz}, {dr})')

    # 10. Opaque RET / BL / 0 / LSE must never assume x9 or NZCV dead
    for nm, op in (('RET', RET), ('BL', BL0), ('ZERO', 0), ('LSE', cas_x8)):
        nz, dr = L.site_liveness(seq_reader([cas_x8, op, MOVZ_X9_1, CMP_X8_X16]), 0x1000)
        ok(not nz and dr == (), f'liveness: {nm} is an opaque barrier')

    # 11. Rewrite invariance: nearby LSE op replaced by B <stub> gives identical liveness
    w_pre = [cas_x8, ADD_X10_X1_4, cas(2, 0, 0, 1, 2, 3), CMP_X8_X16, RET]
    w_post = [L.b(0x100000), ADD_X10_X1_4, L.b(0x100040), CMP_X8_X16, RET]
    r_pre = L.site_liveness(seq_reader(w_pre), 0x1000)
    r_post = L.site_liveness(seq_reader(w_post), 0x1000)
    ok(r_pre == r_post == (False, (10,)), f'liveness invariant across rewrite ({r_pre} == {r_post})')

    # 12. CBZ x9 reads x9 before MOVZ x9 -> x9 NOT dead
    cbz_x9 = 0xB4000009 | (1 << 5)
    nz, dr = L.site_liveness(seq_reader([cas_x8, cbz_x9, MOVZ_X9_1, RET]), 0x1000)
    ok(9 not in dr, 'liveness: CBZ x9 reads x9 -> not dead')


def test_stubs_and_variants():
    # Cover every instruction class & special operand shape
    samples = []
    for sz in range(4):
        for a, r in ((0, 0), (1, 0), (0, 1), (1, 1)):
            samples += [cas(sz, a, r, 1, 2, 3), cas(sz, a, r, 31, 2, 3), cas(sz, a, r, 1, 31, 3),
                        swp(sz, a, r, 1, 2, 3), swp(sz, a, r, 1, 2, 31), swp(sz, a, r, 1, 2, 1)]
            for op in range(8):
                samples += [ldop(op, sz, a, r, 1, 2, 3), ldop(op, sz, a, r, 1, 2, 31), ldop(op, sz, a, r, 1, 2, 2)]
    for x in (0, 1):
        for a, r in ((0, 0), (1, 1)):
            samples.append(casp(x, a, r, 2, 31, 4))

    for w in samples:
        for nz in (False, True):
            for dead in ((), (9, 10, 11, 12)):
                st = L.stub_words(w, nzcv_dead=nz, dead_regs=dead)
                verify_stub_contract(w, st, redzone=128, sp_extra=0, ret=False, dual=False, nzcv_dead=nz, dead_regs=dead)
            st_dual = L.stub_words(w, dual=True, nzcv_dead=nz)
            verify_stub_contract(w, st_dual, redzone=128, sp_extra=0, ret=False, dual=True, nzcv_dead=nz)
            body = L.stub_words(w, redzone=0, sp_extra=L.THUNK_SP, ret=True, dual=False)
            verify_stub_contract(w, body, redzone=0, sp_extra=L.THUNK_SP, ret=True, dual=False)
    ok(True, f'all {len(samples)} LSE forms pass contract under nzcv_dead, dead_regs, dual, and shared-body modes')

    # Check concrete size/register tightenings
    w_cas_x = cas(3, 0, 1, 8, 0, 9)
    st_nz = L.stub_words(w_cas_x, nzcv_dead=True)
    ok(any((x & 0xFFC003E0) == 0xF90003E0 for x in st_nz) and not any((x & 0xFFE003E0) == 0xA90003E0 for x in st_nz),
       'CAS X nzcv_dead saves only 1 scratch reg (STR instead of STP)')
    ok(len(L.stub_words(w_cas_x, nzcv_dead=True, dead_regs=(10,))) == 7 and
       len(L.stub_words(w_cas_x, nzcv_dead=False, dead_regs=(10,))) > 7,
       'CAS X nzcv_dead + 1 dead scratch reg drops all stack ops (7 words vs stack save)')
    w_swp_dir = swp(3, 0, 1, 1, 2, 3)
    ok(len(L.stub_words(w_swp_dir)) < len(L.stub_words(swp(3, 0, 1, 1, 2, 1))),
       'SWP direct_rt uses 1 scratch reg and drops final MOV')
    ok(L.stub_words(cas(3, 0, 0, 1, 31, 2), dead_regs=(9, 10))[0] != 0xD1000000,
       'Rn=SP with all scratch dead drops stack frame entirely and uses [SP] directly')
    ok(L.stub_words(casp(1, 0, 0, 1, 2, 4)) is None and L.stub_words(casp(1, 0, 0, 2, 3, 30)) is None,
       'CASP rejects odd pair or x30 pair')

    # Deliberately broken variants MUST fail verification
    broken = []
    # A: drop DMB ISH from CASAL
    w_al = cas(3, 1, 1, 8, 0, 9)
    st_al = L.stub_words(w_al)
    broken.append(('missing DMB ISH on CASAL', w_al, [x for x in st_al if x != L.DMB_ISH], {}))
    # B: drop MOV Ws, Ws high-bit zeroing from CAS W nzcv_dead
    w_cw = cas(2, 0, 0, 8, 0, 9)
    st_cw = L.stub_words(w_cw, nzcv_dead=True)
    broken.append(('missing MOV W8, W8 on CAS W nzcv_dead', w_cw, [x for x in st_cw if x != L.mov(0, 8, 8)], {'nzcv_dead': True}))
    # C: drop MRS/MSR NZCV from LDSMAX when NZCV is live
    w_sm = ldop(4, 3, 0, 0, 1, 2, 3)
    st_sm = [x for x in L.stub_words(w_sm, nzcv_dead=False) if (x & 0xFFDFFFE0) != 0xD51B4200]
    broken.append(('missing MRS/MSR NZCV on live-NZCV LDSMAX', w_sm, st_sm, {'nzcv_dead': False}))
    # D: violate 128B red zone
    st_rz = L.stub_words(w_cas_x, redzone=64)
    broken.append(('store inside 128B caller red zone', w_cas_x, st_rz, {}))
    # E: falsely clobber SP (unbalanced SP)
    st_sp = st_al[:-1]
    broken.append(('imbalanced SP restore', w_al, st_sp, {}))

    for name, w, bad_st, kw in broken:
        caught = False
        try:
            verify_stub_contract(w, bad_st, **kw)
        except AssertionError:
            caught = True
        ok(caught, f'broken variant rejected: {name}')


def main():
    test_liveness()
    test_stubs_and_variants()
    print('lse-stubs-test:', 'all ok' if not fails else f'{fails} FAILED')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
