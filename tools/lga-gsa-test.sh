#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's security processor, as this kernel talks to it (drivers/soc/lga/gsa/hakios.gsa_msg.h the messages,
# hakios.gsa_call.h one command and its answer, hakios.gsa_aoc.h the always-on core's firmware, over cpm/hakios.mba_q.h; what drivers/soc/lga/gsa/hakios.lga_gsa.c is made
# of) on this machine: tools/lga_gsa_test.c built against them under the address and undefined-behaviour sanitizers and
# run against a model of it that writes down every message. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each -- a command that must never be sent let
# through, another key slot, a key left in the buffer -- and every one has to fail.
# usage: tools/lga-gsa-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I drivers/soc/lga/cpm \
	    tools/lga_gsa_test.c -o "$2"
}
build drivers/soc/lga/gsa "$tmp/lga_gsa_test"
"$tmp/lga_gsa_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/lga/gsa/hakios.gsa_*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-gsa-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" -w
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gsa-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-gsa-test: caught: $4"
}
M=hakios.gsa_msg.h
C=hakios.gsa_call.h
ALLOW='m[GSA_W_CMD] != GSA_CMD_KEY_WRAP && m[GSA_W_CMD] != GSA_CMD_SLOT_SET) {'
for other in 34 72 74 75 130 150; do
	mistake $M "$ALLOW" "m[GSA_W_CMD] != ${other}u && $ALLOW" "command $other let through"
done
mistake $M "if (m[GSA_W_CMD] != GSA_CMD_KEY_MAKE && $ALLOW" 'if (m[GSA_W_CMD] < 70 || m[GSA_W_CMD] > 73) {' 'every command from 70 to 73 let through'
mistake $M "if (m[GSA_W_CMD] != GSA_CMD_KEY_MAKE && $ALLOW" 'if (0) {' 'every command let through'
mistake $M '#define GSA_CMD_KEY_WRAP        71u' '#define GSA_CMD_KEY_WRAP        72u' 'a secret derived instead of a key wrapped'
mistake $M '#define GSA_SLOT                14u' '#define GSA_SLOT                0u' "Android's first slot"
mistake $M '#define GSA_SLOT                14u' '#define GSA_SLOT                15u' "the self-test's slot"
mistake $M 'if (m[GSA_W_OPTION] != GSA_SLOT) {' 'if (m[GSA_W_OPTION] > GSA_SLOT) {' 'any slot up to ours'
mistake $M 'if (m[GSA_W_OPTION] != GSA_SLOT) {' 'if (length != 0 && m[GSA_W_OPTION] != GSA_SLOT) {' 'any slot emptied'
mistake $M 'if (m[GSA_W_ARGC] != GSA_ARGS) {' 'if (0) {' 'the number of arguments not looked at'
mistake $M 'if (((uint64_t)m[GSA_W_ADDR_HI] << 32 | m[GSA_W_ADDR_LO]) != buffer) {' 'if (m[GSA_W_ADDR_LO] != (uint32_t)buffer) {' "an address that is right in its low half"
mistake $M 'buffer % GSA_BUFFER != 0 || ' '' 'a buffer that is not aligned'
mistake $M ' || (buffer >> GSA_ADDRESS_BITS) != 0' '' 'a buffer the security processor cannot reach'
mistake $M 'if (m[i] != 0) {' 'if (0) {' 'the words after the arguments not looked at'
mistake $M 'return length > GSA_BUFFER || m[GSA_W_SIZE] != length ?' 'return m[GSA_W_SIZE] != length ?' 'a key longer than the buffer into the slot'
mistake $M 'return length != 0 ? "data for a key not made yet" : NULL;' 'return NULL;' 'data sent with a key to make'
mistake $M 'm[GSA_W_ADDR_HI] = (uint32_t)(buffer >> 32);' 'm[GSA_W_ADDR_HI] = 0;' 'the high half of the address lost'
mistake $M 'm[GSA_W_SIZE] = command == GSA_CMD_SLOT_SET ? length : GSA_BUFFER;' 'm[GSA_W_SIZE] = length;' "the answer's room not said"
mistake $M 'if (a[GSA_A_CMD] != (command | GSA_ANSWER)) {' 'if (0) {' 'an answer to something else taken'
mistake $M 'if (a[GSA_A_ERROR] != 0) {' 'if (a[GSA_A_ERROR] == 128) {' 'errors not seen'
mistake $M 'default: return "the security processor: an error without a name";' 'default: return NULL;' 'an unknown error taken for none'
mistake $M 'if (a[GSA_A_ARGC] != 1) {' 'if (0) {' 'an answer of two values taken'
mistake $M 'if (a[GSA_A_LENGTH] == 0 || a[GSA_A_LENGTH] > GSA_BUFFER) {' 'if (a[GSA_A_LENGTH] == 0) {' 'more bytes than the buffer has'
mistake $M 'if (cr0 & 1) {' 'if (cr0 & 2) {' 'an SMMU that translates not seen'
mistake $M 'return gbpa & (1u << 20) ?' 'return gbpa & (1u << 21) ?' 'an SMMU that stops everything not seen'
mistake $C 'if (why != NULL) {
		return why;                     /* never sent */' 'if (why != NULL && polls == 0) {
		return why;' 'a message sent whatever is said of it'
mistake $C 'if (c->box.rd32(c->box.ctx, MBA_OUTSTANDING) != 0) {' 'if (0) {' 'a waiting message written over'
mistake $C '	gsa_drain(c);
	c->started = false;' '	c->started = false;' 'an old answer taken for the new one'
mistake $C '	mba_q_open(&c->box);
	gsa_drain(c);' '	mba_q_open(&c->box);' 'an old answer left at the start'
mistake $C '	c->started = false;
	if (!mba_q_send(&c->box, m)) {' '	if (!mba_q_send(&c->box, m)) {' 'asked again after silence'
mistake $C '	gsa_wipe(c);
	return why;' '	return why;' 'the key left in the buffer'
mistake $C '	if (why != NULL && c->started) {
		(void)gsa_slot_clear(c, polls);
	}' '' 'the old key left in the slot when the new one is refused'
mistake $C '		if (any == 0) {' '		if (0) {' 'a buffer never written taken for a key'
mistake $C 'if (why == NULL && length > out_size) {' 'if (why == NULL && length > out_size + 4096) {' 'more copied than there is room for'
mistake $C '		c->sync(c->ctx, c->buffer, GSA_BUFFER, true);
' '' 'the answer read from the caches'
mistake $C 'memset(c->buffer, 0, GSA_BUFFER);
	if (in_length != 0) {
		memcpy(c->buffer, in, in_length);
	}
	c->sync(c->ctx, c->buffer, GSA_BUFFER, false);' 'memset(c->buffer, 0, GSA_BUFFER);
	if (in_length != 0) {
		memcpy(c->buffer, in, in_length);
	}' 'the key left in the caches'
mistake $C 'if (length == 0) {
		return "no key";' 'if (0) {
		return "no key";' 'no key taken for an erase'
A=hakios.gsa_aoc.h
mistake $A 'if (a->header_size != GSA_AOC_HEADER && a->header_size != GSA_AOC_HEADER_PQ) {' 'if (0) {' "a header of any length"
mistake $A 'a->header_at % 0x1000 != 0 || ' '' 'a crooked header'
mistake $A 'a->room > GSA_AOC_MEMORY_SIZE || ' '' "memory that is not the always-on core's"
mistake $A 'a->header_at > a->room ||' '' 'a header far behind the memory'
mistake $A 'a->header_size > a->room - a->header_at || ' '' 'a header half outside'
mistake $A 'a->body_size == 0 || ' '' 'an empty image'
mistake $A ' || a->body_size > a->header_at' '' 'a body over its header'
mistake $A '#define GSA_CMD_AOC_LOAD        90u' '#define GSA_CMD_AOC_LOAD        91u' 'another command than 90'
mistake $A 'm[4] = (uint32_t)GSA_AOC_MEMORY;' 'm[4] = (uint32_t)header;' 'the body looked for at the header'
mistake $A 'm[6] = a->body_size;' 'm[6] = a->header_size;' "the body's length wrong"
mistake $A 'm[1] = pq ? 6 : 4;' 'm[1] = 4;' 'the two lengths not counted'
mistake $A 'if (answer[GSA_A_CMD] != (command | GSA_ANSWER)) {' 'if (command == 0) {' 'an answer to something else taken for the image'
mistake $A 'return gsa_error_name(answer[GSA_A_ERROR]);' 'return NULL;' 'an image refused and started all the same'
mistake $C 'gsa_exchange(c, gsa_aoc_error(image), m' 'gsa_exchange(c, NULL, m' 'an image never looked at'
mistake $C 'gsa_exchange(c, gsa_message_error(m, c->buffer_pa), m' 'gsa_exchange(c, NULL, m' "the keys' gate left open"
echo "lga-gsa-test: $n mistakes, all caught"
