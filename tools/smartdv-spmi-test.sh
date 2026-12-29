#!/bin/sh
# SPDX-License-Identifier: MIT-0
# SmartDV's SPMI master as this kernel drives it (drivers/soc/spmi/hakios.smartdv_spmi.h, and the write in hakios.smartdv_spmi_write.h; what the Pixel 10's SPMI
# driver, drivers/soc/lga/spmi/hakios.lga_spmi.c, is made of) on this machine: tools/smartdv_spmi_test.c built against it
# under the address and undefined-behaviour sanitizers and run against a model of the block. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/smartdv-spmi-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/smartdv_spmi_test.c -o "$2"
}
build drivers/soc/spmi "$tmp/smartdv_spmi_test"
"$tmp/smartdv_spmi_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/spmi/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("smartdv-spmi-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "smartdv-spmi-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "smartdv-spmi-test: caught: $4"
}
mistake hakios.smartdv_spmi_regs.h '#define SDV_SPMI_OP_EXT_READ            3u' '#define SDV_SPMI_OP_EXT_READ            2u' 'an extended write sent for a read'
mistake hakios.smartdv_spmi_regs.h '#define SDV_SPMI_OP_EXT_READ_LONG       5u' '#define SDV_SPMI_OP_EXT_READ_LONG       4u' 'a long extended write sent for a read'
mistake hakios.smartdv_spmi.h 'if (c->master_id > 3 || c->version > 3 || c->ssc_delay > 3 || c->prescaler > 0xff) {' 'if (c->master_id > 3 || c->version > 3 || c->ssc_delay > 3) {' 'a prescaler that reaches the latency'\''s bits'
mistake hakios.smartdv_spmi.h 'if (c->master_id > 3 || c->version > 3 ||' 'if (c->version > 3 ||' 'a master id the field does not hold'
mistake hakios.smartdv_spmi_regs.h '(((x) & 0xffu) << 14)' '(((x) & 0xffu) << 13)' 'the prescaler a bit too low'
mistake hakios.smartdv_spmi_regs.h '(((x) & 0xffu) << 6)' '(((x) & 0xffu) << 5)' 'the retry limit in the version'\''s bits'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_IRQ_ENABLE, 0);
' '' 'interrupts left unmasked'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_CONTROL, s->control);
}' '}' 'the settings never written'
mistake hakios.smartdv_spmi.h '	if (device > 15) {' '	if (device > 16) {' 'device 16 taken for device 0'
mistake hakios.smartdv_spmi.h 'if (n == 0 || n > (is_long ? SDV_SPMI_MAX_BYTES_LONG : SDV_SPMI_MAX_BYTES)) {' 'if (n == 0 || n > SDV_SPMI_MAX_BYTES) {' 'nine bytes in a long read'
mistake hakios.smartdv_spmi.h 'if ((uint32_t)addr + n - 1 > (is_long ? 0xffffu : 0xffu)) {' 'if ((uint32_t)addr + n - 1 > 0xffffu) {' 'a short read across 0xff'
mistake hakios.smartdv_spmi.h '		s->wr32(s->ctx, SDV_SPMI_REQ_DATA0 + 4 * i, 0);' '		s->wr32(s->ctx, SDV_SPMI_REQ_DATA0 + 4 * i, i ? 0 : s->rd32(s->ctx, SDV_SPMI_REQ_DATA0));' 'an old answer left in the data registers'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_REQ_RD_STATUS, 0);
' '' 'the read status not cleared'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, s->rd32(s->ctx, SDV_SPMI_IRQ_STATUS));
' '' 'an old command'\''s end taken for this one'\''s'
mistake hakios.smartdv_spmi.h 's->wr32(s->ctx, SDV_SPMI_CONTROL, s->control | SDV_SPMI_MASTER_EN);' 's->wr32(s->ctx, SDV_SPMI_CONTROL, s->control);' 'a command given with the master disabled'
mistake hakios.smartdv_spmi_regs.h '((((n) - 1u) & 0xfu) << 11)' '(((n) & 0xfu) << 11)' 'one byte more than asked for'
mistake hakios.smartdv_spmi_regs.h '(((x) & 0xfu) << 7)' '(((x) & 0xfu) << 8)' 'the device'\''s address a bit off'
mistake hakios.smartdv_spmi.h 'if ((status & SDV_SPMI_IRQ_DONE) || waited >= SDV_SPMI_TIMEOUT_US) {' 'if ((status & SDV_SPMI_IRQ_DONE) || waited >= SDV_SPMI_TIMEOUT_US / 2) {' 'a slow command given up on at half the time'
mistake hakios.smartdv_spmi.h 'if ((status & SDV_SPMI_IRQ_DONE) || waited >= SDV_SPMI_TIMEOUT_US) {' 'if ((status & SDV_SPMI_IRQ_DONE) || waited >= SDV_SPMI_TIMEOUT_US * 3u) {' 'a dead bus waited on three times as long'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, status);
' '' 'the command'\''s end left standing in the status'
mistake hakios.smartdv_spmi.h '	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, status);
	s->wr32(s->ctx, SDV_SPMI_CONTROL, s->control);' '	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, status);' 'the master left enabled'
mistake hakios.smartdv_spmi.h '	if (!(status & SDV_SPMI_IRQ_DONE)) {
		return "the SPMI command did not end";
	}
' '' 'a command that never ended counted as read'
mistake hakios.smartdv_spmi.h '	if (why != NULL) {
		return why;
	}
	for (size_t i = 0; i < n; i++) {' '	(void)why;
	for (size_t i = 0; i < n; i++) {' 'a failed read'\''s rubbish handed on'
mistake hakios.smartdv_spmi.h '	if (status & SDV_SPMI_IRQ_NACK) {' '	if (0) {' 'a refusal not told from a lost command'
mistake hakios.smartdv_spmi.h '	if (status & SDV_SPMI_IRQ_ERRORS) {' '	if (status & SDV_SPMI_IRQ_ABORT) {' 'a parity error in the command passed over'
mistake hakios.smartdv_spmi.h 'buf[i] = (uint8_t)(word >> (8 * (i % 4)));' 'buf[i] = (uint8_t)(word >> (8 * (3 - i % 4)));' 'the bytes of a word the wrong way round'
mistake hakios.smartdv_spmi.h 'word = s->rd32(s->ctx, SDV_SPMI_REQ_DATA0 + (uint32_t)i);' 'word = s->rd32(s->ctx, SDV_SPMI_REQ_DATA0);' 'every word taken from the first'
W=hakios.smartdv_spmi_write.h
mistake $W '#define SDV_SPMI_OP_EXT_WRITE   2u' '#define SDV_SPMI_OP_EXT_WRITE   0u' 'the short write command sent, which holds one byte'
mistake $W '<< (8 * j)' '<< (8 * (3 - j))' 'a written word the wrong way round'
mistake $W 'j < 4 && 4 * i + j < n' 'j < 4 && j < n' 'bytes past the caller'\''s sent'
mistake $W ' || addr + n - 1 > 0xffu' '' 'a write past the last register'
mistake $W 'n > SDV_SPMI_MAX_BYTES' 'n > SDV_SPMI_MAX_BYTES + 1' 'a write longer than the command'\''s count'
mistake $W '	if (device > 15) {' '	if (device > 16) {' 'a write to device 16 sent to device 0'
mistake $W 'SDV_SPMI_OP_EXT_WRITE, device, addr, n)' 'SDV_SPMI_OP_EXT_WRITE, device, addr, SDV_SPMI_MAX_BYTES)' 'sixteen bytes written for one'
echo "smartdv-spmi-test: $n mistakes, all caught"
