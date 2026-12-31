#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The phone's side above the modem (userland/src/phone) on this machine, under the address and undefined-behaviour
# sanitizers: tools/phone/sms_test.c, what a text looks like on the air; tools/phone/service_test.c, the daemon's inside, between
# made-up programs and a made-up back end; tools/phone/loop_test.c, its sockets; tools/phone/sit_test.c, the conversation with the Pixel 10's modem, against a made-up
# one (tools/phone/modem.c); tools/phone/call_number_test.c, what the Galaxy S9's telephonyd dials. No radio, no network, no card.
# Then the same tests against copies with one mistake in each: every one has to be caught.
# On Linux and macOS (the checks of a pull request run it on the Mac).
# usage: tools/phone-test.sh [quick]    quick: without the mistakes. ONLY='text' in the environment: only the mistakes with it in their name
set -e
cd "$(dirname "$0")/.."
src=userland/src/phone
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <number|sms|sit|service|loop> <sources> <output> [more flags]
	case $1 in
	sms) files="tools/phone/sms_test.c $2/sms_pdu.c" ;;
	sit) files="tools/phone/sit_test.c tools/phone/sit_calls_test.c tools/phone/sit_host.c tools/phone/modem.c $2/sit_client.c $2/sit_calls.c $2/sit_start.c $2/sit_heard.c $2/sit_config.c" ;;
	loop) files="tools/phone/loop_test.c $2/phone_loop.c $2/phone_service.c $2/phone_texts.c $2/sms_pdu.c" ;;
	number) files="tools/phone/call_number_test.c" ;;
	service) files="tools/phone/service_test.c $2/phone_service.c $2/phone_texts.c $2/phone_store.c $2/sms_pdu.c" ;;
	esac
	# shellcheck disable=SC2086
	cc -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $4 -I "$2" -I tools/phone $files -o "$3"
}
# macOS has no timeout(1), and a command that is not there fails like a mistake that is caught: so perl, which both have, and the right
# code goes through it first and has to pass
limited() { perl -e 'alarm shift; exec @ARGV or exit 127' 120 "$@"; }
for t in number sms service loop sit; do
	build $t "$src" "$tmp/$t"
	mkdir "$tmp/$t.d"
	limited "$tmp/$t" "$tmp/$t.d"
done
[ "$1" != quick ] || exit 0
missed=0

mistake() {     # mistake <sms|sit|service|loop> <file> <text as it is> <text with the mistake> <what it is>
	case $5 in *"$ONLY"*) ;; *) return 0 ;; esac
	rm -rf "$tmp/m"
	mkdir "$tmp/m"
	cp "$src"/*.[ch] "$tmp/m/"
	python3 - "$tmp/m/$2" "$3" "$4" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("phone-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$1" "$tmp/m" "$tmp/m/test" -w
	if limited "$tmp/m/test" "$tmp/m" >/dev/null 2>&1; then
		echo "phone-test: NOT CAUGHT: $5" >&2
		missed=1
	else
		echo "phone-test: caught: $5"
	fi
}

mistake sit phone.h 'strlen(number) <= 3' 'strlen(number) <= 2' 'an emergency number that is dialled'
mistake sit phone.h '"1122", ' '' 'a longer emergency number that is dialled'
mistake service phone_service.c '&& !s->warned' '&& false' 'nothing said of emergency calls before somebody needs one'
mistake service phone_texts.c '	if (phone_is_emergency(number)) {' '	if (false) {' 'a text to an emergency number'
mistake service phone_texts.c '		make_room(s);' '' 'parts without an end that shut out every text'
mistake service phone_texts.c 'n < sizeof(w->pdu) ? n : sizeof(w->pdu)' 'n' 'a message longer than its place'
mistake service phone_texts.c 'w->id < oldest->id' 'w->id > oldest->id' 'the newest part given up in place of the oldest'
mistake service phone_texts.c '!s->said_waiting &&' '' 'a window about waiting texts again and again'
mistake service phone_texts.c '|| !phones_anybody(s, PHONE_FOR_TEXTS)' '' 'a text nobody takes, and the user not told'
mistake sit phone.h 'number[n] == 0 && n >= 1 && n <= 20' 'n >= 1 && n <= 20' 'an order to the network (*21*...) dialled as a number'
mistake sit sit_wire.h 'length > n ||' 'false ||' 'a message believed when it says it is longer than it is'
mistake sit sit_wire.h '(a->n < 15u + 63u * a->m[14])' 'false' 'a list of the card that ends too early'
mistake sit sit_wire.h 'memset(q, 0, 983);' 'memset(q, 1, 983);' 'a context asked for with rubbish in it'
mistake sit sit_wire.h 'q[0xf8] = ip;' 'q[0xf7] = ip;' 'the attach without its kind of address abroad'
mistake sit sit_wire.h 'at += 11 + 6;' 'at += 11 + 5;' 'the context told to the IMS software one byte off'
mistake sit sit_wire.h 's->n < 13 + n' 's->n < 13' 'a caller'"'"'s number longer than its message'
mistake sit sit_wire.h 'n >= 2 && (sit_get16(p) & systems) != 0 && at + 4 <= n' '(sit_get16(p) & systems) != 0' 'a level read past the end'
mistake sit sit_wire.h 'q[16] = kept ? 0 : 0xd3;' 'q[16] = 0;' 'a text that was not kept, and no reason said'
mistake sit sit_client.c 'memset(c->question, 0, sizeof(c->question)); ' '' 'a PIN or a number left in memory'
mistake sit sit_client.c 'a != NULL && c->here && n <= SIT_QUESTION && sit_may_ask(what)' 'a != NULL && c->here' 'a question that is not on the list'
mistake sit sit_client.c 'if (on && !c->cfg.radio) {' 'if (false) {' 'the radio on though it is not wanted'
mistake sit sit_client.c 'n < 4 || n > 8 || strspn(digits, "0123456789") != n' 'n < 4 || n > 8' 'a try spent on a PIN that cannot be right'
mistake sit sit_client.c '!c->s.voice || sitc_live_lines(c) != 0 ||' '!c->s.voice ||' 'a second call dialled over the first'
mistake sit sit_client.c 'l->ending || sitc_live_lines(c) != 1' 'l->ending' 'a call answered when it is not sure which'
mistake sit sit_client.c 'if (!c->s.sms || c->text_busy) {' 'if (!c->s.sms) {' 'a second text over the first'
mistake sit sit_start.c 'c->data_tries < TRIES && c->now >= c->data_again &&' 'true &&' 'data asked for again and again without a pause'
mistake sit sit_start.c '(c->s.reg == PHONE_REG_ROAMING && c->cfg.abroad)' 'c->s.reg == PHONE_REG_ROAMING' 'data abroad, which costs money'
mistake sit sit_start.c 'c->look |= LOOK_DATA; ' ';' 'a context that is up and never seen'
mistake sit sit_start.c '	if (!one && c->s.data.up) {' '	if (false) {' 'data that ended and is still shown'
mistake sit sit_calls.c 'if (l->ending && l->tried >= 2) {' 'if (false) {' 'a call that cannot be ended and goes on listening'
mistake sit sit_calls.c 'l->astray = true;' 'l->astray = false;' 'a call nobody knows shown to the user'
mistake sit sit_calls.c '		(void)sitc_end_line(c, l);                   /*' '		/*' 'a hang-up forgotten because the call had no number yet'
mistake sit sit_calls.c 'if (c->muted && sitc_live_lines(c) == 0) {' 'if (false) {' 'the next call begun without the user'"'"'s voice'
mistake sit sit_calls.c 'if (at < n) { ' 'if (false) { ' 'half a number shown for a caller'
mistake sit sit_calls.c 'others ? PHONE_CALL_WAITING : PHONE_CALL_INCOMING;' 'PHONE_CALL_INCOMING;' 'a waiting call shown as one to be answered'
mistake sit sit_heard.c 'a.token == m.token && a.what == m.what' 'a.what == m.what' 'somebody else'"'"'s answer taken for ours'
mistake sit sit_heard.c 'kept = whole && c->host.text(' 'kept = c->host.text(' 'a text cut short, kept and acknowledged'
mistake sit sit_heard.c 'sit_put_text_ack(c->question, kept,' 'sit_put_text_ack(c->question, true,' 'a text acknowledged that was not kept'
mistake sit sit_heard.c 'text_done(c, PHONE_UNCERTAIN, 0, 0);
		} else if (error > 0)' 'sitc_text_out(c);
		} else if (error > 0)' 'a text sent twice because an answer was lost'
mistake sit sit_heard.c 'a.until != 0 && now >= a.until' 'false' 'a lost answer waited for for ever'
mistake sit sit_heard.c '		c->ims = (struct sit_ims_reg){ .registered = false };
		c->data_tries' '		c->data_tries' 'calls offered with the radio off'
mistake sit sit_heard.c 'sitc_line_ended(c, &c->lines[i], PHONE_END_LOST);' ';' 'a call that outlives the modem'
mistake sit sit_heard.c 'm->n >= 114 && i < 64' 'i < 64' 'a network'"'"'s name read past the end'
mistake sms sms_pdu.c '(153 * m + 2) / 5' '(153 * m + 3) / 5' 'a day off in some months'
mistake sms sms_pdu.c '? -zone : zone) * 900' '? zone : -zone) * 900' 'the time zone the wrong way round'
mistake sms sms_pdu.c 'if (bytes > n || bytes > 140) {' 'if (bytes > 140) {' 'a text longer than its message'
mistake sms sms_pdu.c 'at + 2 + length > n' 'at + length > n' 'a head longer than its text'
mistake sms sms_pdu.c '(head * 8 + 6) / 7' 'head * 8 / 7' 'the head'"'"'s last bits read as a letter'
mistake sms sms_pdu.c 'units <= 70 ? 70 : 67' 'units <= 70 ? 70 : 70' 'a part with no room for its head'
mistake sms sms_pdu.c 'part != 0 && part <= parts' 'part != 0' 'part 3 of 2'
mistake sms sms_pdu.c 'c < least[n] || ' '' 'a character written longer than it is'
mistake sms sms_pdu.c 'h[at] == 4 || h[at] == 5 ||' 'h[at] == 4 ||' 'a message for a program shown as a text'
mistake sit sit_config.c '*out || strcmp(v, "0") == 0' 'true' 'a switch with a word that is none'
mistake sit sit_config.c 'memset(c, 0, sizeof(*c));' 'memset(c, 1, sizeof(*c));' 'a radio on with an empty configuration'
mistake service phone_service.c '(is & s->may[client]) == 0' 'false' 'a program that is what it may not be'
mistake service phone_service.c 'memset(copy, 0, strlen(line)); ' '' 'a PIN left in memory by the daemon'
mistake service phone_service.c 'now - s->alone >= ALONE_MS' 'false' 'a call nobody shows any more that goes on'
mistake service phone_service.c 'c->state != PHONE_CALL_INCOMING &&' 'true ||' 'a call that rings, refused because a program crashed'
mistake service phone_service.c 'if (r == PHONE_EMERGENCY) {' 'if (false) {' 'an emergency number not dialled and nothing said'
mistake service phone_service.c 'p->pin_tries < s->was_tries' 'true' 'the PIN asked for again and again'
mistake service phone_texts.c 'if ((id = s->host.keep(s->host.arg, pdu, n)) == 0) {' 'if ((id = s->host.keep(s->host.arg, pdu, n)) == 0 && (id = 999) == 0) {' 'a text acknowledged that is not on the storage'
mistake service phone_texts.c 'if (s->taken[i] == look) {' 'if (false) {' 'a text shown twice'
mistake service phone_texts.c 'strcmp(in.from, first.from) != 0 ||' '' 'the parts of two people put together'
mistake service phone_texts.c 's->wall - oldest < PARTS_WAIT_S' 'true' 'a part whose others never come, and nobody told'
mistake service phone_texts.c 'done(s, t, "unknown", 0); ' 't->out = false; ' 'a text sent again because an answer was lost, by the daemon'
mistake service phone_texts.c 't->out = false;
		if (r == PHONE_UNCERTAIN) {' 'if (r == PHONE_UNCERTAIN) {' 'a long text that stops after its first part'
mistake service phone_texts.c ' && ends_alike(t->number, in->from)' '' 'a report about another person'"'"'s text'
mistake service phone_texts.c 's->sending[i].client = PHONE_CLIENTS; ' ';' 'a result told to a program that did not ask'
mistake service phone_store.c 'fd, bytes, n) == (ssize_t)n' 'fd, bytes, n - 1) == (ssize_t)n - 1' 'a text kept without its last byte'
mistake service phone_store.c '0600)) < 0' '0644)) < 0' 'texts every program can read'
mistake service phone_store.c 's->last = id > s->last ? id : s->last;' '(void)id;' 'a text written over another after a start'
mistake service phone_store.c 'given > s->last ? given : s->last;' 's->last;' 'an old number for a new text, which Messages then takes for the old one'
mistake service phone_store.c 'given == LOST ? s->last + LOST :' 'given == LOST ? s->last :' 'numbers from 1 again after the note of them was damaged'
mistake service phone_store.c '!s->ready || id == 0' 'id == 0' 'a text acknowledged that went into a folder that was refused'
mistake service phone_store.c 'open(name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW)' 'open(name, O_RDONLY | O_CLOEXEC)' 'a link followed out of the folder'
mistake service phone_store.c '(void)unlinkat(dirfd(d), UNFINISHED, 0);' ';' 'half a file left after a crash'
mistake loop phone_loop.c '	*end = 0;' '	*end = 0; if (used < 6) { break; }' 'a short line that waits for the next one'
mistake loop phone_loop.c 'n == 0 || (errno' '(errno' 'a line without an end'
mistake loop phone_loop.c 'c->out_n += n + 1;
	push(c);' 'c->out_n = n + 1;
	push(c);' 'words lost for a program that reads slowly'
mistake loop phone_loop.c 'room <= PHONE_OUT ?' 'true ?' 'memory without a limit for a program that never reads'
mistake loop phone_loop.c 'if (may == 0 || i' 'if (i' 'a program nobody knows let in'
mistake loop phone_loop.c 'if (l->here) {                  /*' 'if (false) {                    /*' 'a modem that started over and is taken for the old one'
mistake loop phone_loop.c '} else if (l->here) {' '} else {' 'words of a modem that is not there'
mistake loop phone_loop.c 'wipe(c->in + c->in_n - used, used);' ';' 'a number left in memory by the socket'
mistake loop phone_loop.c '(void)unlink(path);' ';' 'no second start after a crash'
mistake loop phone_loop.c 'wipe(c->out + c->out_n - at, at);' ';' 'what was told left in memory'
exit $missed
