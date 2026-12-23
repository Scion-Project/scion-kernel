#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's sound (drivers/audio/aoc) with its amplifiers' driver, on this machine: the files as they stand, built with
# tools/lga_sound_test.c under the address and undefined-behaviour sanitizers, against a made-up always-on core, two made-up
# amplifiers and a made-up iOS (tools/lga_sound_model.h), from lga_sound=N to what is heard, and through every failure on the way.
# Then the same with one mistake in each copy: every one has to fail, or the test would not have caught that mistake.
# usage: tools/lga-sound-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
FILES="hakios.lga_sound.c hakios.lga_sound_ctl.c hakios.lga_sound_play.c hakios.lga_sound_mic.c hakios.lga_amp.c"
SEARCH="-I drivers/soc/lga/aoc -I drivers/soc/lga/gpio -I drivers/soc/lga/spi -I drivers/soc/spi"
# the kernel's headers those files name: all of them tools/lga_sound_kernel.h
for h in kern/clock.h kern/sched_prim.h kern/startup.h kern/thread.h kern/thread_call.h machine/atomic.h machine/machine_routines.h \
    mach/mach_time.h mach/mach_types.h pexpert/pexpert.h sys/hakios.log.h sys/hakios.xnu.h hakios.lga_board.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_sound_kernel.h"' > "$tmp/kernel/$h"
done
cp userland/src/hakios.audio.h "$tmp/kernel/sys/"
printf '#define _IOW(g, n, t) 0\n#define _IOR(g, n, t) 0\n' > "$tmp/kernel/sys/ioccom.h"
mkdir "$tmp/right"
cp drivers/audio/aoc/*.[ch] drivers/audio/codec/cs35l43/*.[ch] drivers/audio/hakios.sound_feed.h drivers/audio/hakios.mic_level.h \
    drivers/audio/hakios.mic_select.h "$tmp/right/"
build() {       # build <directory of the files> <output> <more>
	list=
	for f in $FILES; do list="$list $1/$f"; done
	# (this machine's 64-bit numbers are longs, the kernel's are long longs: tools/ios27/ksyntax.py checks the texts)
	cc -O1 -g -Wall -Wextra -Werror -Wno-format $3 -fsanitize=address,undefined -fno-sanitize-recover=all -D_GNU_SOURCE -DKERNEL -pthread \
	    -I "$1" -I "$tmp/kernel" $SEARCH -I tools tools/lga_sound_test.c $list -o "$2"
}
build "$tmp/right" "$tmp/test" ""
"$tmp/test"

n=0
: > "$tmp/caught"
one_mistake() { # one_mistake <its number> <as below>
	m=$tmp/m$1
	cp -r "$tmp/right" "$m"
	python3 - "$m/$2" "$3" "$4" <<'PY' || return 1
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-sound-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$m" "$m/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function -Wno-type-limits" || return 1
	if SOUND_FIRST=1 timeout 100 "$m/test" >/dev/null 2>&1; then
		echo "lga-sound-test: NOT CAUGHT: $5" >&2
		return 1
	fi
	echo "lga-sound-test: caught: $5"
	echo "$5" >> "$tmp/caught"
	rm -rf "$m"
}
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>; four at a time
	n=$((n + 1))
	one_mistake "$n" "$@" &
	if [ $((n % 4)) -eq 0 ]; then wait; fi
}
C=hakios.aoc_sound_cmd.h
S=hakios.lga_sound.c
L=hakios.lga_sound_ctl.c
P=hakios.lga_sound_play.c
M=hakios.lga_sound_mic.c
A=hakios.lga_amp.c
mistake $C '	c->bytes[2] = (uint8_t)c->n;
' '	c->bytes[2] = (uint8_t)(c->n - 8);
' 'the length without its header'
mistake $C 'aoc_sound_u8(c, v >> (8 * i));' 'aoc_sound_u8(c, v >> (24 - 8 * i));' 'numbers most significant byte first'
mistake $C '#define AOC_SOUND_ENTRY         1u' '#define AOC_SOUND_ENTRY         0u' 'the entry point that reaches nothing'
mistake $C '#define AOC_SOUND_VOLUME        1000u' '#define AOC_SOUND_VOLUME        100u' 'another volume than Android'\''s'
mistake $C '#define AOC_SOUND_MIC_GAIN_DB   22u' '#define AOC_SOUND_MIC_GAIN_DB   30u' 'another level than Android'\''s for the microphones'
mistake $C '		c->answer = 103;
' '' 'the format'\''s answer waited for under its own number'
mistake $C '		c->answer = 118;
' '' 'the recording'\''s buffer the same'
mistake $C '		aoc_sound_u8(c, mics);
' '		aoc_sound_u8(c, 1);
' 'one microphone of two in the mask'
mistake $C 'first | (uint32_t)second << 8 |' 'second | (uint32_t)first << 8 |' 'the channels the other way round'
mistake $C '	if (n == 4) {' '	if (n == 3) {' 'four bytes not taken for an error'
mistake $C '	*status = (int16_t)(a[6] | a[7] << 8);' '	*status = a[6] | a[7] << 8;' 'a refusal without its sign'
mistake $C '(c->answer != 0 && (a[4] | a[5] << 8) != c->answer) ||' '' 'an answer with any number taken'
mistake $C 'on ? 203 : 204, on ?' 'on ? 204 : 203, on ?' 'the microphones'\'' power the other way round'
mistake $L '	c->bytes[1] = s->counter;
' '' 'commands without their counter'
mistake $L 's->counter == 0xff ? 1 : s->counter + 1' '1' 'always the same counter'
mistake $L '		case AOC_ANSWER_REFUSED:
			s->silent = 0;' '		case AOC_ANSWER_REFUSED:
			return NULL;' 'a refusal taken for a yes'
mistake $L '	return "no answer from the always-on core";' '	return NULL;' 'no answer taken for a yes'
mistake $L '	if (++s->silent == SILENT_MOST) {' '	if (++s->silent == 1) {' 'one command without an answer taken for a crash'
mistake $L '		hakios_lga_aoc_unresponsive(s->port, "the sound'\''s commands are not answered");
' '' 'a core that no longer answers not reported'
mistake $L '	return os_atomic_load(&services[control].online, acquire) != 0 && ' '	return ' 'the control not looked at'
mistake $P '		hakios_guard_process(period, AOC_SOUND_PERIOD);
' '' 'samples that go round the guard'
mistake $P '	hakios_guard_configure(true, 0);
' '	hakios_guard_configure(true, 96);
' 'gain before the guard'
mistake $P '	hakios_guard_attenuation(0);' '	hakios_guard_attenuation(96);' 'the guard told that the amplifiers are quiet'
mistake $P 'level.to_size < 2 * PERIOD_BYTES' 'level.to_size < PERIOD_BYTES' 'a ring of one period taken'
mistake $P ' && played.waiting + PERIOD_BYTES <= played.size' '' 'a small ring overfilled'
mistake $P '#define AHEAD_BYTES     (5 * PERIOD_BYTES)' '#define AHEAD_BYTES     (1 * PERIOD_BYTES)' 'fed one period ahead'
mistake $P '	} else if (now - moved_ms >= STUCK_MS) {' '	} else if (now - moved_ms >= 1000 * STUCK_MS) {' 'a core that takes nothing not noticed'
mistake $P '(why = hakios_lga_sound_play_feed(silence)) != NULL' 'false' 'the source on with an empty ring'
mistake $P 'which == AOC_PLAY_SINK || which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE;' 'which == AOC_PLAY_SINK || which == AOC_PLAY_TIE;' 'the source left on'
mistake $P 'which == AOC_PLAY_SINK || which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE;' 'which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE;' 'the port left awake'
mistake $P '		owed[which] = which == AOC_PLAY_SINK || which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE;
		why = tell(which, true);
' '		why = tell(which, true);
		owed[which] = why == NULL && (which == AOC_PLAY_SINK || which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE);
' 'a command without an answer not taken back'
mistake $P '	for (unsigned which = AOC_PLAY_ALL; which-- > 0; ) {' '	for (unsigned which = 0; which < AOC_PLAY_ALL; which++) {' 'taken back in the order it was done'
mistake $P '		if (which == AOC_PLAY_BUFFER && why != NULL &&' '		if (why != NULL &&' 'every refusal shrugged off'
mistake $P 'which == AOC_PLAY_BUFFER && why != NULL &&' 'false &&' 'a refused buffer the end of it'
mistake $P '#define DRAIN_MS        100u' '#define DRAIN_MS        0u' 'the end of one playback at the start of the next'
mistake $P '	if (why != NULL) {
		hakios_lga_sound_play_down();
	}
' '' 'a playback that failed half way left so'
mistake $P '		if (owed[which] && hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
			(void)tell(which, false);
		}
		owed[which] = false;' '		if (owed[which] && hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
			(void)tell(which, false);
		}' 'taken back again and again'
mistake $S '	if (!lga_board_is_phone()) {' '	if (false) {' 'started on another phone'
mistake $S '	if (step > LGA_SOUND_SERVE) {' '	if (step > 100) {' 'a step that is not one'
mistake $S 'trial(step >= LGA_SOUND_AMPS, ' 'trial(true, ' 'the amplifiers on at step 3'
mistake $S 'step >= LGA_SOUND_AMPS && tone_wanted == 1' 'step >= LGA_SOUND_AMPS' 'the tone without its argument'
mistake $S 'tone_wanted == 1' 'tone_wanted != 0' 'the tone for any number'
mistake $S '#define TONE_VOLUME     (-192)' '#define TONE_VOLUME     (-96)' 'the tone at the cap'
mistake $S 'tone ? TONE_VOLUME : CS35L43_MUTE' 'TONE_VOLUME' 'not muted at step 4'
mistake $S '		tone_at += left != 0;
' '' 'a tone without an end'
mistake $S 'edge < FADE_FRAMES ? edge : FADE_FRAMES' 'FADE_FRAMES' 'a tone that starts at once'
mistake $S '	if (amps) {
		hakios_lga_amps_off();
	}
	s = hakios_lga_sound_play_state();
	hakios_lga_sound_play_down();
' '	s = hakios_lga_sound_play_state();
	hakios_lga_sound_play_down();
	if (amps) {
		hakios_lga_amps_off();
	}
' 'a trial that takes the clock away first'
mistake $S '	hakios_lga_amps_off();
	hakios_lga_sound_play_down();
	now_.playing = false;' '	hakios_lga_sound_play_down();
	hakios_lga_amps_off();
	now_.playing = false;' 'iOS'\''s sound stopped the wrong way round'
mistake $S '			why = hakios_lga_amps_check();
		}
		delay_for_interval' '		}
		delay_for_interval' 'the amplifiers not looked at during a trial'
mistake $S '		now_.checked_ms = now;
		why = hakios_lga_amps_check();
' '		now_.checked_ms = now;
' 'nor while iOS plays'
mistake $S '	below = below > BELOW_MOST ? BELOW_MOST : below;
' '' 'an argument that wraps round to loud'
mistake $S 'CS35L43_VOLUME_MAX - (int)below' 'CS35L43_VOLUME_MAX' 'iOS at the cap'
mistake $S '#define BELOW_USUAL     96u' '#define BELOW_USUAL     0u' 'the cap when nothing is said'
mistake $S '	sound_turn_down(frames, 2 * n, ios_below);
' '' 'iOS'\''s volume not heeded'
mistake $S '	play_silence(frames + 2 * n, count - n);
' '' 'what was there before played again when iOS is late'
mistake $S '		if (!now_.muted && last != 0' '		if (last != 0' 'on while iOS mutes'
mistake $S '	if (now_.muted || since > QUIET_MS) {' '	if (since > QUIET_MS) {' 'not off when iOS mutes'
mistake $S '	if (now_.muted || since > QUIET_MS) {' '	if (now_.muted) {' 'never off again'
mistake $S '	if (peak > SILENT_PEAK) {' '	if (true) {' 'on for silence'
mistake $S '		catch_up(BACKLOG_KEEP);         /* a ring that is full takes nothing, and so would not say that iOS plays */
' '' 'deaf to iOS after a pause'
mistake $S '		why = "the always-on core is gone";
' '' 'a crash not noticed'
mistake $S '	while (now_.failures < FAILURES_MOST) {' '	for (;;) {' 'tried for ever'
mistake $S '	hakios_audio_set_sink("nothing (the Pixel 10'\''s speakers failed)", NULL);
' '' 'iOS left with speakers that failed'
mistake $S '	if (hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
		now_.failures++;
	}
' '	now_.failures += 3;
' 'a crash of the core the end of the sound'
mistake $S '		if (why != NULL) {
			hakios_lga_sound_play_down();
		}
' '' 'the playback left up without amplifiers'
mistake $M '(mics & 1u) == 0 || at_step < LGA_SOUND_SILENCE' 'at_step < LGA_SOUND_SILENCE' 'microphones nobody asked for'
mistake $M '(mics & 1u) == 0 || at_step < LGA_SOUND_SILENCE' '(mics & 1u) == 0' 'microphones at step 1'
mistake $M 'which == AOC_LISTEN_POWER_1 || which == AOC_LISTEN_POWER_2 || which == AOC_LISTEN_INPUT;' 'which == AOC_LISTEN_POWER_1 || which == AOC_LISTEN_INPUT;' 'one microphone left with its power'
mistake $M 'which == AOC_LISTEN_POWER_1 || which == AOC_LISTEN_POWER_2 || which == AOC_LISTEN_INPUT;' 'which == AOC_LISTEN_POWER_1 || which == AOC_LISTEN_POWER_2;' 'the recording not stopped'
mistake $M '	if (why != NULL) {
		listen_down();
		return why;
	}
' '	if (why != NULL) {
		return why;
	}
' 'a recording that failed half way left so'
mistake $M '	for (unsigned which = AOC_LISTEN_ALL; which-- > 0; ) {' '	for (unsigned which = 0; which < AOC_LISTEN_ALL; which++) {' 'the power off before the recording has stopped'
mistake $M 'hakios_mic_select_mic(select, c) == HAKIOS_MIC_TOP' 'c' 'iOS'\''s pick not heeded'
mistake $M '			while (why == NULL && hakios_audio_input_wanted()) {' '			while (why == NULL) {' 'listening on when nobody does'
mistake $M '		if (!hakios_audio_input_wanted()) {' '		if (false) {' 'listening before anybody does'
mistake $M '			failed = online();      /* a core that crashed: again once it is back */
' '' 'a refusal asked for again and again'
mistake $M 'failed = online();' 'failed = true;' 'no recording after a crash'
mistake $M 'hakios_lga_sound_ms() - heard_ms >= DEAF_MS' 'false' 'a recording that gives nothing not noticed'
mistake $M '	listen_down();
	say_levels();
	return why;
' '	say_levels();
	return why;
' 'the trial'\''s microphones left on'
mistake $A '	for (unsigned step = 0; why == NULL && step < 4; step++) {
		for (unsigned i = 0; why == NULL && i < NSIDES; i++) {
' '	for (unsigned i = 0; why == NULL && i < NSIDES; i++) {
		for (unsigned step = 0; why == NULL && step < 4; step++) {
' 'one amplifier open before the other is known to be well'
mistake $A '	if (why != NULL && mode == 0) {
		hakios_lga_amps_off();
	}
' '' 'amplifiers left as they are after a failure'
mistake $A '	return mode != 0 ? taken : hold();' '	return hold();' 'two drivers for the same amplifiers'
mistake $A '	if (why == NULL) {
		why = reset_low();
	}
	if (why == NULL) {
		why = hakios_lga_gpio_input' '	if (why == NULL) {
		why = hakios_lga_gpio_input' 'the reset as the boot loader left it'
mistake $A '	if (why == NULL && (!pad.driven || pad.out_level || pad.level)) {' '	why = NULL;
	if (false) {' 'a reset nobody can reach taken for done'
mistake $A 'pad.out_level || pad.level)' 'pad.out_level)' 'a reset that something else holds up taken for low'
mistake $A '		why = hakios_lga_gpio_input(RESET_BANK, RESET_PAD);
' '' 'the reset read at a pad that lets nothing in'
mistake $S '		why = hakios_lga_amps_hold();   /*' '		/*' 'the port run with the amplifiers as they were left'
mistake $S 'now > last ? now - last : 0;' '(uint32_t)(now - last) > INT32_MAX ? 0 : (uint32_t)(now - last);' 'a sound of weeks ago taken for one of now'
mistake $S '#define IDLE_MS         100u' '#define IDLE_MS         5u' 'two hundred looks a second while nothing plays'
mistake $S '		os_atomic_store(&sounded_ms, hakios_lga_sound_ms(), release);
		thread_wakeup((event_t)&sounded_ms);
' '		os_atomic_store(&sounded_ms, hakios_lga_sound_ms(), release);
' 'iOS'\''s sound waited for'
mistake $S '		thread_wakeup((event_t)&sounded_ms);    /*' '		/*' 'a sound between the look and the wait slept over'
mistake $A '	/* whatever the chips said: nothing plays with the reset low */
	if ((why = reset_low()) != NULL) {' '	if ((why = NULL) != NULL) {' 'the reset left high'
mistake $A '		why = cs35l43_check(&amp);
		if (why == NULL) {
			why = cs35l43_held(&amp);
		}
' '		why = cs35l43_check(&amp);
' 'limits that are gone not noticed while it plays'
wait
if [ "$(wc -l < "$tmp/caught")" -ne "$n" ]; then
	echo "lga-sound-test: not every mistake was caught" >&2
	exit 1
fi
echo "lga-sound-test: PASS: $n mistakes, all caught"
