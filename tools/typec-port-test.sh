#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A USB-C port's rules (drivers/usb/typec/core: attached or not, which way round, how much is offered) and the standard
# port controller's registers (drivers/usb/typec/tcpci) on this machine: tools/typec_port_test.c built against them under
# the address and undefined-behaviour sanitizers and run with a made-up cable, put in both ways round, pulled, turned,
# shaken and half dead. The headers are plain C. Then the same test against copies with one mistake in each: every one has
# to fail, or the test would not have caught that mistake.
# usage: tools/typec-port-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined -fno-sanitize-recover=all $1 tools/typec_port_test.c -o "$2"
}
build "-I drivers/usb/typec/core -I drivers/usb/typec/tcpci" "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/usb/typec/core/*.h drivers/usb/typec/tcpci/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("typec-port-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-I $tmp/m$n" "$tmp/m$n/test" "-Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-unused-but-set-variable"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "typec-port-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "typec-port-test: caught: $4"
	rm -rf "$tmp/m$n"
}
P=hakios.typec_port.h
O=hakios.typec_offer.h
T=hakios.tcpci.h
R=hakios.tcpci_regs.h
mistake $P 'is.kind == TYPEC_KIND_BARE ? p->t.bare_vbus_ms : p->t.cc_debounce_ms' 'p->t.cc_debounce_ms' 'a cable without a pull-up taken before its line can show'
mistake $P '	if (is.kind != p->plug.kind || is.side != p->plug.side) {
		p->since = now; ' '	if (is.kind != p->plug.kind) {
		p->since = now; ' 'the debounce going on over a change of side'
mistake $P '	if (still && s->vbus) {' '	if (still) {' 'attached with no VBUS'
mistake $P '		still = true;                           /*' '		still = still;                          /*' 'a bad contact keeping the link down for ever'
mistake $P '		if (typec_held(true, &p->open_seen, &p->open_at, p->t.pd_debounce_ms, now)) {' '		{' 'a short gap starting the wait again'
mistake $P 'is.side != TYPEC_SIDE_UNKNOWN && is.side != p->plug.side) {
		return typec_detach(p, now);' 'is.side != TYPEC_SIDE_UNKNOWN && is.side != p->plug.side) {
		p->plug.side = is.side;' 'a plug turned round taken for the same one'
mistake $P 'typec_held(!s->vbus, &p->low_seen, &p->low_at, p->t.pd_debounce_ms, now)' 'typec_held(!s->vbus, &p->low_seen, &p->low_at, 0, now)' 'a glitch of VBUS taken for the cable pulled'
mistake $P '		if (!source) {
			return typec_detach(p, now);
		}
		if (p->state' '		if (p->state' 'a pulled cable taken for a source that restarts'
mistake $P '		if (p->state == TYPEC_ATTACHED) {
			p->state = TYPEC_POWER_LOST;' '		if (p->state == TYPEC_ATTACHED) {
			return typec_detach(p, now);' 'a source that restarts taken for a pulled cable'
mistake $P '	if (typec_held(was_source && !source, ' '	if (typec_held(false, ' 'a quick re-plug under the held-up VBUS missed'
mistake $P '	if (typec_held(was_source && !source, ' '	if (typec_held(!source, ' 'a cable without a pull-up taken out again'
mistake $P '	if (is->rp < p->plug.rp) {' '	if (is->rp < p->plug.rp && 0) {' 'a lower current not believed'
mistake $P 'typec_held(is->rp > p->plug.rp, &p->more_seen, &p->more_at, p->t.pd_debounce_ms, now)' 'typec_held(is->rp > p->plug.rp, &p->more_seen, &p->more_at, 0, now)' 'a higher current believed at once'
mistake $P '	if (p->more_seen && p->more != is->rp) {' '	if (0) {' 'two short rises added up'
mistake $P '		if (!p->said_no_power && now - p->since >= p->t.power_lost_ms) {' '		if (now - p->since >= p->t.power_lost_ms) {' 'a dead source said at every look'
mistake $P 'now - p->since < p->t.power_lost_ms ? TYPEC_LINK_GONE : TYPEC_LINK_SAY_NOTHING' 'TYPEC_LINK_GONE' 'a wrong reading of VBUS holding the link down for ever'
mistake $P 'return p->ever_attached ? TYPEC_LINK_GONE : TYPEC_LINK_SAY_NOTHING;' 'return TYPEC_LINK_GONE;' 'the link taken down by a port that never saw a cable'
mistake $P '	case TYPEC_POWER_LOST:
		return' '	case TYPEC_POWER_LOST:
		return TYPEC_LINK_THERE;
		return' 'the link up on a cable with no power'
mistake $P 'p.rp = low == TYPEC_CC_RP_DEFAULT ? high : TYPEC_CC_RP_DEFAULT;' 'p.rp = high;' "a debug accessory's 3 A with 1.5 A read as 3 A"
mistake $P 's->cc1 > s->cc2 ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2;' 's->cc1 > s->cc2 ? TYPEC_SIDE_CC2 : TYPEC_SIDE_CC1;' "a debug accessory's side the wrong way"
mistake $P 'p.side = one ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2;' 'p.side = one ? TYPEC_SIDE_CC2 : TYPEC_SIDE_CC1;' 'the side the wrong way'
mistake $P 'return !s->vbus && (s->cc1 == TYPEC_CC_RD || s->cc2 == TYPEC_CC_RD);' 'return !s->vbus && (s->cc1 == TYPEC_CC_RD);' 'a device that wants power seen one way round only'
mistake $P 'soon = p->said_no_power ? idle : p->t.cc_debounce_ms / 4;' 'soon = idle;' 'a plug looked at too rarely while it settles'
mistake $P '	} else if (p->low_seen && p->state == TYPEC_ATTACHED) {
		soon = p->t.pd_debounce_ms;' '	} else if (p->low_seen && p->state == TYPEC_ATTACHED) {
		soon = idle;' 'a pull believed only at the next slow look'
mistake $P 'case TYPEC_CC_RP_1A5: return 1500;' 'case TYPEC_CC_RP_1A5: return 3000;' '1.5 A read as 3 A'
mistake $O 'if (charging_port && o.ma < 1500) {' 'if (charging_port) {' 'a 3 A charger read as 1.5 A'
mistake $O 'o.usb_type = TYPEC_USB_TYPE_CDP;' 'o.usb_type = TYPEC_USB_TYPE_DCP;' "a computer's charging port taken for a charger"
mistake $O '} else if (host || bc == TYPEC_BC12_SDP) {' '} else if (bc == TYPEC_BC12_SDP) {' 'a computer that talks not taken for one'
mistake $T 'TYPEC_CC_OPEN, TYPEC_CC_RP_DEFAULT, TYPEC_CC_RP_1A5, TYPEC_CC_RP_3A }' 'TYPEC_CC_OPEN, TYPEC_CC_RP_3A, TYPEC_CC_RP_1A5, TYPEC_CC_RP_DEFAULT }' 'the currents the wrong way round'
mistake $T 'TYPEC_CC_OPEN, TYPEC_CC_RA, TYPEC_CC_RD, TYPEC_CC_OPEN }' 'TYPEC_CC_OPEN, TYPEC_CC_RD, TYPEC_CC_RA, TYPEC_CC_OPEN }' "a cable's own chip taken for a device"
mistake $T 'return (l->cc_status & TCPCI_CC_AS_SINK) || (!(l->role_control & TCPCI_ROLE_DRP) && role_of_line == TCPCI_ROLE_RD);' 'return (l->cc_status & TCPCI_CC_AS_SINK);' 'a port told to be a sink read as a source'
mistake $T 'return (l->cc_status & TCPCI_CC_AS_SINK) || (!(l->role_control & TCPCI_ROLE_DRP) && role_of_line == TCPCI_ROLE_RD);' 'return (l->cc_status & TCPCI_CC_AS_SINK) || role_of_line == TCPCI_ROLE_RD;' "what a looking port starts with taken for what it shows"
mistake $T '.cc1 = looking ? TYPEC_CC_OPEN : tcpci_cc(' '.cc1 = tcpci_cc(' 'the lines of a port that is still looking believed'
mistake $T 'l->power_status & TCPCI_PS_VBUS_KNOWN ? (l->power_status & TCPCI_PS_VBUS) != 0 : vbus_else' '(l->power_status & TCPCI_PS_VBUS) != 0' 'VBUS "gone" because nobody looks for it'
mistake $T '	if (l->power_status & TCPCI_PS_NOT_READY) {' '	if (0) {' 'a chip that is still starting believed'
mistake $T '	return !(l->cc_status & TCPCI_CC_LOOKING) &&' '	return' 'a port that looks for a partner called blind'
mistake $T 'scale == 1 ? mv * 2 : scale == 2 ? mv * 4 : mv' 'mv' "VBUS's scale left out"
mistake $R '#define   TCPCI_CC2(v)                  (((v) >> 2) & 0x3u)' '#define   TCPCI_CC2(v)                  (((v) >> 4) & 0x3u)' "CC2's state from the wrong bits"
mistake $R '#define TCPCI_LOOK_FIRST                TCPCI_TCPC_CONTROL' '#define TCPCI_LOOK_FIRST                TCPCI_ROLE_CONTROL' 'a look that starts a register late'
echo "typec-port-test: $n mistakes, all caught"
