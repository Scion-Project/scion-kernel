#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the Pixel 10's modem driver decides before it touches the hardware, on this machine: its frames, its packet rings, its
# files and the service that gives them, what it is started with, the telephony and the GPS chip's hand-over, when the link is
# up. The parts of tools/modem/s5400/ are built against the driver's own headers (drivers/modem/sipc, drivers/modem/s5400: plain
# C) under the address and undefined-behaviour sanitizers and run; the modem's side is played there, every byte made up.
# Then each part again with one mistake in a header: every one has to fail, or the test would not have caught it.
# The driver itself with a whole modem on the other side: tools/modem/s5400-test.sh.
# usage: tools/modem/s5400-codec-test.sh
set -e
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <part> <directory with the headers> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter $4 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$2" \
	    "tools/modem/s5400/$1.c" -o "$3"
}
mkdir "$tmp/right"
cp drivers/modem/sipc/*.h drivers/modem/s5400/*.h "$tmp/right/"
ASAN_OPTIONS=detect_leaks=0
export ASAN_OPTIONS
for part in queues files start talk user; do
	build $part "$tmp/right" "$tmp/$part"
	"$tmp/$part"
done

n=0
mistake() {     # mistake <part> <header> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m"
	cp "$tmp"/right/*.h "$tmp/m/"
	python3 - "$tmp/m/$2" "$3" "$4" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("s5400-codec-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$1" "$tmp/m" "$tmp/m/test" -w
	if timeout 60 "$tmp/m/test" >/dev/null 2>&1; then
		echo "s5400-codec-test: NOT CAUGHT: $5" >&2
		exit 1
	fi
	rm -rf "$tmp/m"
	echo "s5400-codec-test: caught: $5"
}

# the frames
mistake queues hakios.sit.h '#define SIT_PAD(n)              (((n) + 7u) & ~7u)' '#define SIT_PAD(n)              (((n) + 3u) & ~3u)' 'frames padded to four bytes'
mistake queues hakios.sit.h 'sit_put16(scratch + 6, SIT_HEAD + part);' 'sit_put16(scratch + 6, part);' 'a frame that does not count its head'
mistake queues hakios.sit.h 'scratch[4] = (uint8_t)(frames - 1 - i);' 'scratch[4] = (uint8_t)(frames - i);' 'one frame too many announced'
mistake queues hakios.sit.h 'SIT_PAD(length) > have) {' 'length > have + 0x10000) {' 'a length past what is there believed'
mistake queues hakios.sit.h 'length < SIT_HEAD ||' '' 'a frame shorter than its head'
mistake queues hakios.sit.h 'if (h->length > j->most - j->length) {' 'if (h->length > j->most) {' 'a message put together past its place'
mistake queues hakios.sit.h '>= q->size - sipc_q_used(q, head, tail)) {' '>= q->size) {' 'half of a message written when there is no room for all of it'
mistake queues hakios.sit.h 'j->skip = kind == SIT_MORE;' 'j->skip = false;' 'the rest of a dropped message taken for a new one'

# the packets
mistake queues hakios.pktproc.h 'if (*length > r->stride || ' 'if (' 'a packet longer than its buffer passed on'
mistake queues hakios.pktproc.h '((words[1] >> 16) & PKT_DOWN_BAD) != 0' 'false' 'a packet with a wrong checksum passed on'
mistake queues hakios.pktproc.h '	uint32_t words[4];

	if (r->stopped || rear >= r->count) {' '	uint32_t words[4];

	if (r->stopped) {' 'a ring followed past its end'
mistake queues hakios.pktproc.h 'n + PKT_UP_EXTRA > r->stride' 'n > r->stride' "the modem's own room at a packet's end forgotten"
mistake queues hakios.pktproc.h 'if (next == rear || n == 0' 'if (n == 0' 'packets written over ones the modem has not read'
mistake queues hakios.pktproc.h 'pkt_queue_words(l, r, r->count - 1);' 'pkt_queue_words(l, r, 0);' 'the modem given no buffers'

# the files: nothing the modem writes may reach the phone's own
mistake files hakios.modem_store.h 'memcpy(s->now + at, data, n);' 'memcpy(s->now + at, data, n); if (s->base != NULL) { memcpy((uint8_t *)(uintptr_t)s->base + at, data, n); }' "a write that goes to the phone's own file too"
mistake files hakios.modem_store.h '.now = now, .size' '.now = base != NULL ? (uint8_t *)(uintptr_t)base : now, .size' "the phone's own file served instead of a copy"
mistake files hakios.modem_store.h 'if (s->locked || ' 'if (' 'a lock the store does not keep'
mistake files hakios.s5400_rfs.h 'f->store.locked = true;         /* once for each time it asks */' ';' 'the protected file left open for more writes'
mistake files hakios.s5400_rfs.h 'f->store.locked = i == 1;' 'f->store.locked = false;' 'the protected file open from the start'
mistake files hakios.s5400_rfs.h 'length - 12 < f->piece' 'false' 'a piece read past the message that has it'
mistake files hakios.s5400_rfs.h 'if (at > f->store.most || count > f->store.most - at) {' 'if (at > f->store.most) {' 'a write longer than its place'
mistake files hakios.s5400_rfs.h 'name[0] == '"'/'"' ||' '' 'a file with a path of its own'
mistake files hakios.s5400_rfs.h 'if (length > n - S5400_RFS_HEAD || length < 4) {' 'if (length < 4) {' "a body longer than the message"
mistake files hakios.s5400_rfs.h 'return s5400_rfs_status(out, transaction, RFS_NO_BACKUP, id);' 'return s5400_rfs_status(out, transaction, RFS_GOOD, id);' 'a copy on the disk promised that nobody made'

# what it is started with
mistake start hakios.s5400_plan.h '.power = step >= 3' '.power = step >= 2' 'power at a step that only reads'
mistake start hakios.s5400_plan.h '.radio = step >= 8' '.radio = step >= 7' 'the radio on a step early'
mistake start hakios.s5400_plan.h '	{ S5400_CP_PWR_ON, true, 10 },
	{ S5400_NRESET, true, 10 },' '	{ S5400_NRESET, true, 10 },
	{ S5400_CP_PWR_ON, true, 10 },' 'the reset let go before there is power'
mistake start hakios.s5400_image.h 'e = &image->toc[n == 1 ? 0 : n];' 'e = &image->toc[n];' 'the boot loader sent where the table belongs'
mistake start hakios.s5400_image.h '(uint64_t)e->offset + e->size > file' 'e->offset + e->size > file' "a part past the file's end"
mistake start hakios.s5400_image.h 'e->size == 0 || ' '' 'an empty part sent'
mistake start hakios.s5400_image.h 'head[2] = (uint8_t)(count + 8);' 'head[2] = (uint8_t)count;' "a piece's length without its head"

# the bytes that are the phone's own: through unchanged, or no start
mistake start hakios.s5400_board.h 'memcpy(block + 0x40 + S5400_ID_FIELD * i, o->id[i], o->id_length[i] < S5400_ID_FIELD ? o->id_length[i] : S5400_ID_FIELD);' 'memset(block + 0x40 + S5400_ID_FIELD * i, 0, S5400_ID_FIELD);' 'zeros sent instead of them'
mistake start hakios.s5400_board.h '			return "one of the phone'"'"'s own fields is missing";' '			continue;' 'a start without them'
mistake start hakios.s5400_board.h '	if (!s5400_given(o->signature, o->signature_length)) {' '	if (false) {' 'a start without the signature'
mistake start hakios.s5400_board.h 'return any != 0;' 'return bytes != NULL;' 'a field of zeros taken for one that is there'
mistake start hakios.s5400_board.h '	memcpy(block + 0x60, o->signature,' '	block[0x4e] ^= 1;
	memcpy(block + 0x60, o->signature,' 'a bit of them altered'

# the list of radio configurations
mistake start hakios.s5400_row.h 'fits != 0x3f' '(fits & 0x37) != 0x37' "another phone's radio configuration"
mistake start hakios.s5400_row.h 'file_length >= sizeof(row->file)' 'file_length > 200' 'a name longer than its place'
mistake start hakios.s5400_row.h 'if (right == 3 && table != 0) {' 'if (table != 0) {' "another product's table"

# telephony
mistake talk hakios.s5400_ril.h '(say[i].want == S5400_WANT_RADIO && !r->may_radio)' 'false' 'the radio on without leave'
mistake talk hakios.s5400_ril.h 'r->sim == S5400_SIM_READY && r->registered == 1 &&' 'r->sim == S5400_SIM_READY && s5400_ril_is_registered(r) &&' 'data asked for abroad'
mistake talk hakios.s5400_ril.h 'r->tries < S5400_RIL_TRIES &&' '' 'a context asked for without end'
mistake talk hakios.s5400_ril.h 's5400_ril_word(m + 6) == r->token' 'true' "another question's answer taken"
mistake talk hakios.s5400_ril.h 'at + 4 <= n)' 'true)' 'a level read past the message'
mistake talk hakios.s5400_ril.h '15 + 63 * i + 2 <= n;' 'true;' 'a card with more applications than the message has'
mistake talk hakios.s5400_ril.h 'r->registered = m[12] >= 10 ? (uint8_t)(m[12] - 10) : m[12];' 'r->registered = m[12];' 'a state this does not know'

# a program's: what it may ask, what waits, what is followed
U=hakios.s5400_user.h
T=hakios.cell_talk.h
mistake user $U '0x0200, 0x0201, ' '0x0200, 0x0201, 0x0203, ' 'a question about the card that is not on the list'
mistake user $U 'if (may[i] == what) {' 'if (may[i] >> 8 == what >> 8) {' 'a whole group of questions let through'
mistake user $U '(to == 2 && may_radio)' 'to == 2' 'the radio on without leave, asked by a program'
mistake user $U 'm[n - 1] == 0 && m[n - 2] == 0 &&' '' "an emergency call's radio"
mistake user $U 's5400_ril_word(m + 6) < S5400_RIL_THEIRS' 'false' "a program with the driver's numbers"
mistake user $U '(uint32_t)(m[4] | m[5] << 8) != n ||' '' 'a question longer than it is'
mistake user $U 'n < 12 || ' '' 'a question without a head'
mistake user $T 'r->bytes[(r->head + i) % r->size] = 0;' ';' 'what was read left in memory'
mistake user $T 'r->bytes[(at + 2 + i) % r->size] = m[i];' 'r->bytes[at % r->size + 2 + i] = m[i];' "past the ring's end"
mistake user $T 'n + 2 > r->size - r->used' 'n > r->size - r->used' 'a message over the one before it'
mistake user $T 'n > CELL_TALK_MOST) {
		t->lost++;' 'n > 2 * CELL_TALK_MOST) {
		t->lost++;' 'a message longer than its reader has room for'
mistake user $T '		cell_talk_mark(t);
		(void)cell_ring_put(&t->from, m, n);' '		(void)cell_ring_put(&t->from, m, n);' 'a gap nobody is told of'
mistake user $T 't->here = here;
	cell_ring_drop(&t->to, t->to.used);' 't->here = here;' 'questions for the last modem asked of the next'
mistake user $T '	if (t->open) {
		return false;' '	if (false) {
		return false;' 'two programs at once'
mistake user $T '	cell_ring_drop(&t->from, t->from.used);
	cell_ring_drop(&t->to, t->to.used);
	t->open = false;' '	t->open = false;' "one program's messages left for the next"
mistake user hakios.s5400_ril.h '(r->follows && (say[i].want' '(false && (say[i].want' 'two that ask at once'
mistake user hakios.s5400_ril.h '!r->follows || s5400_ril_word(m + 6) < S5400_RIL_THEIRS' '!r->follows' "a stray answer taken for a program's"
mistake user hakios.s5400_ril.h 'r->waiting = ours ? 0 : r->waiting;' 'r->waiting = 0;' "a program's answer taken for the driver's"
mistake user hakios.s5400_ril.h '.follows = r->follows, ' '' 'the program forgotten when the modem starts anew'

# the GPS chip, the link
mistake talk hakios.s5400_gnss.h 's5400_gnss_word(out + 10, g->image);' 's5400_gnss_word(out + 6, g->image);' "the image's size where its place belongs"
mistake talk hakios.s5400_gnss.h '#define S5400_GNSS_RUNS         0x60000001u' '#define S5400_GNSS_RUNS         0x60000000u' 'the image started in the wrong instruction set'
mistake talk hakios.s5400_gnss.h 'if (in[2] != 0) {
			*why' 'if (false) {
			*why' 'a failed copy taken for a good one'
mistake talk hakios.s5400_wake.h 'if (line || wants) {' 'if (line) {' 'the link taken from under a message'
mistake talk hakios.s5400_wake.h 'now - w->since < S5400_ASK_MS ? S5400_STAY : S5400_DEAF' 'S5400_STAY' 'a dead modem waited for for ever'
echo "s5400-codec-test: $n mistakes, all caught"
