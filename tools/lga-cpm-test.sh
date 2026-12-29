#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's power-management processor, as this kernel talks to it (drivers/soc/lga/cpm/hakios.cpm_msg.h the messages,
# hakios.mba_q.h the mailbox block, hakios.cpm_call.h one request and its response, hakios.cpm_ops.h power, resets and
# clocks, hakios.cpm_pmic.h what the PMIC says of a supply or a pad, hakios.cpm_bt_pad.h Bluetooth's two lines on it,
# hakios.cpm_rail_on.h the few supplies ever turned on, hakios.cpm_cam.h the cameras' pads, supply and clocks,
# hakios.cpm_thermal.h temperatures, hakios.cpm_thermal_set.h and _stock.h a zone's stock settings,
# hakios.cpm_speed.h the speed tables; what drivers/soc/lga/cpm/hakios.lga_cpm.c is made of) on
# this machine: tools/lga_cpm_test.c built against them under the address and undefined-behaviour sanitizers and run against a model of the CPM that answers at once, late,
# never, wrongly, or by starting over. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-cpm-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_cpm_test.c -o "$2"
}
build drivers/soc/lga/cpm "$tmp/lga_cpm_test"
"$tmp/lga_cpm_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/lga/cpm/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-cpm-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-cpm-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-cpm-test: caught: $4"
}
mistake hakios.cpm_msg.h '((uint32_t)(token & 0xf) << 20)' '((uint32_t)(token & 0xf) << 24)' 'the token in the wrong bits'
mistake hakios.cpm_msg.h 'seq >= CPM_SEQ_FIRST && seq < CPM_SEQ_LAST' 'seq >= CPM_SEQ_FIRST && seq < 15' 'sequence numbers past 13'
mistake hakios.cpm_msg.h 'if (CPM_HDR_TOKEN(msg[0]) != CPM_HDR_TOKEN(req[0])) {' 'if (0) {' 'a response taken whatever its token'
mistake hakios.cpm_msg.h 'if (CPM_HDR_SRC(msg[0]) != CPM_HDR_DST(req[0])) {' 'if (0) {' 'a response taken from any service'
mistake hakios.cpm_msg.h '((uint32_t)(id) << 16) | ((uint32_t)(op) << 24)' '((uint32_t)(op) << 16) | ((uint32_t)(id) << 24)' 'a reset and its operation swapped'
mistake hakios.mba_q.h 'q->next = (q->next + 1) % q->slots;
	q->wr32(q->ctx, MBA_TRIGGER, 1);' 'q->wr32(q->ctx, MBA_TRIGGER, 1);' 'every request into the same slot'
mistake hakios.mba_q.h 'q->wr32(q->ctx, MBA_STATUS, MBA_STATUS_ACK);' '(void)q;' 'the acknowledge never cleared'
mistake hakios.cpm_call.h 'mba_q_restart(&c->req);                 /* the start-over' '(void)c;                                /* the start-over' 'the start-over message not in slot 0'
mistake hakios.cpm_call.h '	mba_q_restart(&c->resp);
	c->seq = CPM_SEQ_FIRST;' '	c->seq = CPM_SEQ_FIRST;' 'the response slots not counted from 0 after a start'
mistake hakios.cpm_call.h 'c->token = (uint8_t)((c->token + 1) % CPM_TOKENS);' '(void)c;' 'the same token for every request'
mistake hakios.cpm_ops.h 'running ? CPM_CLK_PREPARE : CPM_CLK_UNPREPARE, CPM_CLK_GATE, polls' 'running ? CPM_CLK_PREPARE : CPM_CLK_UNPREPARE, 0, polls' 'a clock switched without saying which of its gates'
mistake hakios.cpm_ops.h 'CPM_LPCM_SET_LEVEL, lpcm, level' 'CPM_LPCM_SET_LEVEL, level, lpcm' 'a block and its level swapped'
mistake hakios.cpm_ops.h 'CPM_LPCM_SET_PD, group, id, on ? 1 : 0' 'CPM_LPCM_SET_PD, id, group, on ? 1 : 0' 'a power domain and its subsystem swapped'
mistake hakios.cpm_ops.h 'if (r[1] != (on ? CPM_LPB_PWRUP_STARTED : CPM_LPB_PWRDN_STARTED)) {' 'if (0) {' 'a failed power switch waited for'
mistake hakios.cpm_ops.h 'return "the CPM started switching the subsystem and never reported the end";' 'return NULL;' 'a power-up whose end never came counted as done'
mistake hakios.cpm_ops.h 'CPM_HDR_DST(msg[0]) == CPM_AP_POWER && msg[1] == subsystem' 'CPM_HDR_DST(msg[0]) == CPM_AP_POWER' 'the end of another subsystem taken for this one'
mistake hakios.cpm_pmic.h '(uint32_t)target << 24 | (uint32_t)cmd << 16 | nr' '(uint32_t)cmd << 24 | (uint32_t)target << 16 | nr' 'the command where the PMIC'"'"'s target is'
mistake hakios.cpm_pmic.h '#define CPM_PMIC_PAD_VALUE      3' '#define CPM_PMIC_PAD_VALUE      2' 'a pad of the PMIC turned round where its level was asked'
mistake hakios.cpm_pmic.h '(54 + (n))' '(55 + (n))' 'the supplies counted from 1'
mistake hakios.cpm_pmic.h 'why = cpm_pmic_status(r[0] >> 24);' '(void)cpm_pmic_status;' 'a refused question answered with off'
mistake hakios.cpm_pmic.h '*why = rail < CPM_PMIC_RAILS ?' '*why = rail <= CPM_PMIC_RAILS ?' 'a supply there is not'
mistake hakios.cpm_pmic.h '{ direction == 1, value != 0 }' '{ direction == 0, value != 0 }' 'a pad held low taken for an input'
mistake hakios.cpm_bt_pad.h 'if (pad != CPM_BT_PAD_POWER && pad != CPM_BT_PAD_LE) {' 'if (pad > CPM_BT_PAD_LE) {' 'another pad of the PMIC set'
mistake hakios.cpm_bt_pad.h '#define CPM_BT_PAD_POWER        38' '#define CPM_BT_PAD_POWER        19' "the pad's own number, not the wire's"
mistake hakios.cpm_bt_pad.h '#define CPM_PMIC_PAD_SET_VALUE  4' '#define CPM_PMIC_PAD_SET_VALUE  2' 'its direction set'
mistake hakios.cpm_bt_pad.h '| pad, high, 0 }' '| pad, high | 1, 0 }' 'the power switch never off'
mistake hakios.cpm_bt_pad.h 'return why != NULL ? why : cpm_pmic_status(r[0] >> 24);' 'return why;' 'a refusal taken for done'
T=hakios.cpm_rail_on.h
mistake hakios.cpm_pmic.h '((1850 - 800) / 10)' '((1800 - 800) / 10)' 'the two counts of the supplies not told apart'
mistake $T 'CPM_PMIC_LDO_M(19), (3300' 'CPM_PMIC_LDO_M(20), (3300' "another supply turned on for the USB repeater"
mistake $T 'CPM_PMIC_LDO_S(5), (3300' 'CPM_PMIC_LDO_S(10), (3300' 'another supply turned on for the sensors'
mistake $T 'LDO_M(19), (3300 - 1200) / 10' 'LDO_M(19), (3300 - 1190) / 10' 'another voltage taken for 3.3 V'
mistake $T '(1200 - 400) / 5' '(1200 - 400) / 10' 'another voltage taken for 1.2 V'
mistake $T '(1800 - 1200) / 10' '(1810 - 1200) / 10' 'another voltage taken for 1.8 V'
mistake $T '{ CPM_PMIC_LDO_M(19), (3300 - 1200) / 10 }, { CPM_PMIC_LDO_M(11), (1200 - 400) / 5 }' '{ CPM_PMIC_LDO_M(11), (1200 - 400) / 5 }, { CPM_PMIC_LDO_M(19), (3300 - 1200) / 10 }' "the repeater's reset let go before its 3.3 V"
mistake $T '{ CPM_PMIC_LDO_S(7), (1800 - 1200) / 10 }, { CPM_PMIC_LDO_S(5), (3300 - 1200) / 10 }' '{ CPM_PMIC_LDO_S(5), (3300 - 1200) / 10 }, { CPM_PMIC_LDO_S(7), (1800 - 1200) / 10 }' "the sensors' 3.3 V before their 1.8 V"
mistake $T '		if (on[i]) {
			continue;
		}
' '' 'the voltage of a supply that is on held against it'
mistake $T 'why = on[i] ? NULL : cpm_rail_switch_on' 'why = cpm_rail_switch_on' 'a supply that is on written to'
mistake $T 'if (why == NULL && step != list[i].step) {' 'if (0) {' 'a supply turned on at whatever it stands at'
mistake $T '		}
	}
	for (unsigned i = 0; why == NULL && i < CPM_RAILS_A_USER; i++) {
		why = on[i] ? NULL :' '		}
		why = why != NULL || on[i] ? why :' 'the first turned on before the second is looked at'
mistake $T '#define CPM_PMIC_RAIL_SWITCH    2' '#define CPM_PMIC_RAIL_SWITCH    4' 'a voltage set'
mistake $T '| rail, 1, 0 };' '| rail, 0, 0 };' 'turned off'
mistake $T '		why = cpm_pmic_status(r[0] >> 24);' '		(void)r;' 'a refusal taken for done'
mistake $T 'return why != NULL || on ? why :' 'return true ? why :' 'a supply that stays off taken for on'
mistake hakios.cpm_cam.h 'pad == CPM_CAM_PAD_BUCK;' 'pad == 10 || pad == CPM_CAM_PAD_BUCK;' "a pad that is not the cameras'"
mistake hakios.cpm_cam.h 'why = cpm_cam_set(c, CPM_PMIC_PAD, CPM_CAM_PAD_DIRECTION, pad, 1, polls);' 'why = NULL;' 'the level of an input set'
mistake hakios.cpm_cam.h 'if (why == NULL && (!is.output || is.high != high)) {' 'if (0) {' 'a pad that did not move not noticed'
mistake hakios.cpm_cam.h 'selector != CPM_PMIC_LDO1S_STEP' 'selector == 0' "another supply set, its number three off"
mistake hakios.cpm_cam.h '#define CPM_CAM_IO_SELECTOR     65' '#define CPM_CAM_IO_SELECTOR     75' 'the interface supply at 1.95 V'
mistake hakios.cpm_cam.h 'return "the cameras'"'"' interface supply is on at another voltage: left alone";' ';' 'its voltage changed while it is on'
mistake hakios.cpm_cam.h 'why = "the cameras'"'"' interface supply did not take 1.85 V: not switched on";' '' 'switched on at a voltage it did not take'
mistake hakios.cpm_cam.h '#define CPM_CAM_MCLK_HZ         24576000u' '#define CPM_CAM_MCLK_HZ         24000000u' "the sensors' clock at the usual rate, not this phone's"
mistake hakios.cpm_cam.h 'case 6: id = 0x2c; break;' 'case 6: id = 0x2b; break;' "the telephoto's clock the one before it"
T=hakios.cpm_thermal.h
S=hakios.cpm_thermal_set.h
mistake $T '#define CPM_SVC_THERMAL                 0x15' '#define CPM_SVC_THERMAL                 0x16' 'temperatures asked of another service'
mistake $T '#define CPM_THERMAL_NTC_READ            9' '#define CPM_THERMAL_NTC_READ            16' "a thermistor's average read"
mistake $T '(uint32_t)which << 16 | (uint32_t)what << 8 | cmd' '(uint32_t)which << 8 | (uint32_t)what << 16 | cmd' 'the zone where the parameter is'
mistake $T 'switch ((int8_t)(word >> 24)) {' 'switch ((int8_t)(word >> 8)) {' 'the status looked for in another byte'
mistake hakios.cpm_call.h 'c->caps += (msg[1] & 0xff) == CPM_THERMAL_NOTICE_CPU;' 'c->caps++;' 'every notice taken for one about the CPU'
mistake hakios.cpm_call.h '		if (cpm_thermal_notice(c, msg)) {
			continue;
		}' '' 'notices kept in the place of the end of a power-up'
mistake hakios.cpm_call.h '|| CPM_HDR_DST(msg[0]) != CPM_AP_THERMAL) {' ') {' 'the end of a power-up taken for a notice'
mistake hakios.cpm_call.h '		if (cpm_thermal_notice(c, msg)) {
			continue;               /*' '		if (0) {
			continue;               /*' 'a caller kept waiting for as long as there are notices'
mistake $T 'why == cpm_thermal_is_off || why == cpm_thermal_not_ready ||' 'why == cpm_thermal_is_off ||' 'an idle GPU taken for a broken sensor'
mistake $T 'why = cpm_thermal_status(r[0]);' '(void)cpm_thermal_status;' 'a refusal taken for a temperature'
mistake $T '*value = (uint16_t)r[1];' '*value = (uint16_t)(r[1] >> 16);' 'the other half of the word'
mistake $T 'zone < CPM_THERMAL_ZONES ?' 'zone <= CPM_THERMAL_ZONES ?' 'a zone there is not'
mistake $T 'ntc < CPM_THERMAL_NTCS ?' 'ntc <= CPM_THERMAL_NTCS ?' 'a thermistor there is not'
mistake $S 'return why != NULL ? why : cpm_thermal_status(r[0]);' 'return why;' 'refused settings taken for taken'
mistake $S 'for (unsigned i = 0; why == NULL && i <' 'for (unsigned i = 0; i <' 'going on after a refusal'
mistake $S '#define CPM_THERMAL_NTC_ENABLE          8' '#define CPM_THERMAL_NTC_ENABLE          7' "the sensors' own switch"
mistake $S '#define CPM_THERMAL_SET_TRIP_TEMP       3' '#define CPM_THERMAL_SET_TRIP_TEMP       2' 'a made-up temperature set'
mistake $S 'CPM_THERMAL_EARLY_K_P = 4,' 'CPM_THERMAL_EARLY_K_P = 3,' 'the gain in the wrong parameter'
mistake $S '(uint32_t)v[6] << 16 | (uint32_t)v[7] << 24, polls);' '(uint32_t)v[7] << 16 | (uint32_t)v[6] << 24, polls);' 'two trips swapped'
mistake $S 'CPM_THERMAL_SET_TRIP_HYST, zone, s->hyst_c' 'CPM_THERMAL_SET_TRIP_HYST, zone, s->trip_c' 'the trips as their hysteresis'
mistake hakios.cpm_thermal_stock.h '{ 20, 80, 85, 95, 97, 107, 102, 115 }' '{ 20, 80, 85, 95, 97, 107, 102, 120 }' 'the last trip of the big core raised'
mistake hakios.cpm_thermal_stock.h '{ "BIG", 5, PI_ALL,' '{ "BIG", 5, PI_ALL | 0x04,' 'a table asked for that nobody gave'
V=hakios.cpm_speed.h
mistake $V '(uint32_t)step << 24 | (uint32_t)domain << 16' '(uint32_t)domain << 24 | (uint32_t)step << 16' 'the domain where the step is'
mistake $V '(uint16_t)(word & 0x3fff)' '(uint16_t)(word & 0x7fff)' 'the usable bit taken for speed'
mistake $V '(word >> 14 & 1) != 0' '(word >> 30 & 1) != 0' 'a speed that is fused off taken for usable'
mistake $V 'i + 1 < t->steps' 'i < t->steps' 'a step past the end of the table'
mistake $V 't->step[i] = cpm_speed_step_of(r[1]);' 't->step[i] = cpm_speed_step_of(r[2]);' 'every speed in its neighbour'"'"'s place'
mistake $V 'domains = r[0] & 0xff;' 'domains = r[1] & 0xff;' 'the count looked for in another word'
mistake $V 't[i].steps == 0 || t[i].steps > CPM_SPEED_STEPS' 't[i].steps == 0 || t[i].steps > CPM_SPEED_STEPS + 1' 'more steps than there is room for'
mistake $V 'domains == 0 || domains > CPM_SPEED_DOMAINS' 'domains > CPM_SPEED_DOMAINS' 'no clock domain at all believed'
mistake $V '		t[i].found = false;' '		(void)t;' 'a table of an earlier answer taken for one that is there'
echo "lga-cpm-test: $n mistakes, all caught"
