#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's USB-C driver on this machine, under the address and undefined-behaviour sanitizers:
#   tools/lga_usbc_gate_test.c  the list of writes, asked about every register and value, and the bus that keeps to it
#   tools/lga_usbc_test.c       the driver as it stands on a made-up phone (tools/lga_usbc_phone.h) with a cable that is
#                               put in, pulled, turned and shaken, and a computer, a charger or a stick at its other end
# Then the same two against copies with one mistake in each: every one has to fail one of them, or neither would have
# caught that mistake. The port's own rules have a test of their own, tools/typec-port-test.sh.
# usage: tools/lga-usbc-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# the kernel's headers the driver and the bus include: one, tools/lga_usbc_kernel.h, under each of their names
for h in kern/clock kern/locks kern/sched_prim kern/startup kern/thread machine/atomic machine/machine_routines mach/kern_return \
    mach/mach_time mach/mach_types pexpert/pexpert sys/hakios.log sys/hakios.xnu; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_usbc_kernel.h"' > "$tmp/kernel/$h.h"
done
T=drivers/usb/typec
U=drivers/usb/lga
S=drivers/soc
include="-I $tmp/kernel -I tools -I $T/core -I $T/tcpci -I $T/max77779 -I $T/tusb2e11 -I $U -I $S/spmi -I $S/lga/spmi -I $S/lga/gpio
    -I $S/lga/i2c -I $S/lga/cpm -I drivers/power/max77779 -I drivers/core"
# build <a folder looked in first> <the driver's file> <the bus's file, or nothing: only the phone> <more of the compiler's options>
build() {
	flags="-O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $4 -fsanitize=address,undefined -fno-sanitize-recover=all"
	[ -z "$3" ] || cc $flags -I "$1" $include tools/lga_usbc_gate_test.c "$3" -o "$1/gate"
	cc $flags -I "$1" $include tools/lga_usbc_test.c "$2" -o "$1/phone"
}
mkdir "$tmp/right"
build "$tmp/right" $U/hakios.lga_usbc.c $S/lga/spmi/hakios.lga_spmi.c ""
"$tmp/right/gate"
# the sanitizer's note that it only half knows a thread made by hand is of no interest; anything it finds ends the test
"$tmp/right/phone" 2>"$tmp/right/err" || { cat "$tmp/right/err" >&2; exit 1; }

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	m="$tmp/m$n"
	mkdir "$m"
	cp $T/*/*.h $U/hakios.lga_usbc*.[ch] $S/lga/spmi/hakios.lga_spmi.c "$m/"
	python3 - "$m/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-usbc-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	case $1 in $G | $B) bus="$m/hakios.lga_spmi.c" ;; *) bus= ;; esac       # the only two the bus is made of
	build "$m" "$m/hakios.lga_usbc.c" "$bus" \
	    "-Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-unused-but-set-variable"
	if { [ -z "$bus" ] || timeout 60 "$m/gate" >/dev/null 2>&1; } && timeout 60 "$m/phone" >/dev/null 2>&1; then
		echo "lga-usbc-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-usbc-test: caught: $4"
	rm -rf "$m"
}
G=hakios.max77779_tcpc_gate.h
C=hakios.max77779_tcpc.h
R=hakios.tusb2e11.h
D=hakios.lga_usbc_run.h
K=hakios.lga_usbc.c
B=hakios.lga_spmi.c

# the list
mistake $G 'reg == MAX77779_USBSW_CTRL && b[0] == MAX77779_USBSW_JOINED' 'reg == MAX77779_USBSW_CTRL' 'the switch given any value'
mistake $G 'reg == TCPCI_ROLE_CONTROL && b[0] == TCPCI_ROLE_SINK' 'reg == TCPCI_ROLE_CONTROL && (b[0] & 0xf) == TCPCI_ROLE_SINK' 'a port that takes turns as a source'
mistake $G '(reg == TCPCI_ROLE_CONTROL &&' '((reg == TCPCI_ROLE_CONTROL || reg == TCPCI_POWER_CONTROL) &&' "the register of VCONN on the list"
mistake $G 'v != 0 && (v & ~MAX77779_TCPC_ALERTS) == 0' 'v != 0' "somebody else's alerts cleared"
mistake $G '(v == 0 || v == MAX77779_TCPC_ALERTS)' 'v <= MAX77779_TCPC_ALERTS + 1' 'other alerts let through'
mistake $G '	bool ok = false;' '	bool ok = n == 3;' 'three bytes let through unseen'
mistake $B '	const char *why = max77779_tcpc_gate(reg, bytes, n);' '	const char *why = NULL;' 'a bus that does not ask the list'
mistake $B '	if (mode < 3) {
		return "lga_spmi=3' '	if (mode < 2) {
		return "lga_spmi=3' "a write without lga_spmi=3"
mistake $B 'smartdv_spmi_write(&spmi, LGA_SPMI_TYPEC,' 'smartdv_spmi_write(&spmi, LGA_SPMI_CHARGER,' 'a write to the charger'

# the chips
mistake $C '(id->product & 0xffu) == MAX77779_TCPC_PRODUCT ?' 'id->product != 0 ?' 'another chip taken for this one'
mistake $C '	if (d->bc_status1 & (MAX77779_BC_RUNNING | MAX77779_BC_NO_CONTACT)) {' '	if (0) {' 'a charger detection believed while it runs'
mistake $C 'TYPEC_BC12_SDP, TYPEC_BC12_CDP, TYPEC_BC12_DCP };' 'TYPEC_BC12_SDP, TYPEC_BC12_DCP, TYPEC_BC12_CDP };' "a charger taken for a computer's charging port"
mistake $C 'now[0] == b[0] && (n < 2 || now[1] == b[1]) ? NULL :' 'n != 0 ? NULL :' 'a write that did not take called done'
mistake $C '	b[0] = (uint8_t)(*seen & MAX77779_TCPC_ALERTS);' '	b[0] = 0;' 'the alerts never cleared'
mistake $C "*still = tcpci_u16(b) == MAX77779_TCPC_ALERTS && b[2] == TCPCI_PS_VBUS;" '*still = true;' 'a chip that was reset not noticed'
mistake $C '	const char *why = max77779_tcpc_write_checked(io, TCPCI_POWER_STATUS_MASK, &power, 1);' '	const char *why = NULL;' "the power's changes left as the reset set them"
mistake $C '	if (d->cc_ctrl1 & MAX77779_CC_DRY_WATCH) {' '	if (0) {' 'a chip that waits for a dry connector not said'
mistake $R 'return !(s->global_config & TUSB2E11_PORT1_OFF);' 'return true;' 'a repeater that is switched off not said'

# what follows from a look
mistake $D '	if (off != NULL) {
		return' '	if (0) {
		return' 'a repeater without power not said'
mistake $D 'off != NULL ? "it has no power" : tusb2e11_look' 'false ? "it has no power" : tusb2e11_look' 'a chip without power asked over the bus'
mistake $D '	if (rail_why != NULL || rep_why != NULL) {
		return "the switch' '	if (0) {
		return "the switch' 'what was not read said to be right'
mistake $D 'u->step < LGA_USBC_POWER || u->port.state != TYPEC_ATTACHED || ' 'u->step < LGA_USBC_TELL || u->port.state != TYPEC_ATTACHED || ' 'the supplies turned on a step too early'
mistake $D 'u->step < LGA_USBC_POWER || u->port.state != TYPEC_ATTACHED || ' 'u->step < LGA_USBC_POWER || ' 'the supplies turned on with no cable in'
mistake $D ' || u->power_tries >= LGA_USBC_TRIES' '' 'a supply that does not come on tried for ever'
mistake $D '		if (why != NULL) {
			break;
		}
		u->powered++;' '		u->powered++;' 'a refused supply asked for again at once'
mistake $D '	return now >= u->ramped_at;' '	return true;' 'the repeater asked before its supplies are up'
mistake $D '	if (now < u->ramped_at) {' '	if (false) {' 'the repeater asked at the next turn, however soon it comes'
mistake $D '	{ 31, "LDO 19 (3.3 V)" },' '	{ 32, "LDO 19 (3.3 V)" },' 'another supply'
mistake $D '	{ 31, "LDO 19 (3.3 V)" },
	{ 23, "LDO 11 (1.2 V, its reset)" },' '	{ 23, "LDO 11 (1.2 V, its reset)" },
	{ 31, "LDO 19 (3.3 V)" },' 'the reset let go before the 3.3 V'
mistake $D 'u->step < LGA_USBC_JOIN ||' 'u->step < LGA_USBC_POWER ||' 'the switch closed a step too early'
mistake $D '(u->detail.bc_status1 & MAX77779_BC_RUNNING) ||' '' 'the switch closed under the charger detection'
mistake $D '(max77779_tcpc_bc12(&u->detail) == TYPEC_BC12_DCP && !u->no_host)' 'max77779_tcpc_bc12(&u->detail) == TYPEC_BC12_DCP' 'a computer taken for a charger left without data'
mistake $D '(max77779_tcpc_bc12(&u->detail) == TYPEC_BC12_DCP && !u->no_host)' 'false' "a charger's pins joined"
mistake $D 'u->detail.usbsw == MAX77779_USBSW_JOINED ||' '' 'a closed switch closed again'
mistake $D '	    u->join_tries >= LGA_USBC_TRIES || ' '	    ' 'a switch that does not close tried for ever'
mistake $D 'tcpci_blind_to_sources(&u->look) && u->port.state == TYPEC_UNATTACHED' 'tcpci_blind_to_sources(&u->look)' 'the lines changed under a plug'
mistake $D '	if (u->step < LGA_USBC_SINK) {' '	if (u->step < LGA_USBC_POWER) {' 'the lines changed a step too early'
mistake $D 'LGA_USBC_BLIND_MS, now)' '0, now)' 'the lines changed at the first look'
mistake $D '		if (!u->blind_said) {' '		if (true) {' 'a blind port said at every look'
mistake $D 'u->step < LGA_USBC_LISTEN ||' 'u->step < LGA_USBC_SINK ||' 'the interrupt taken a step too early'
mistake $D '	u->listen_off = true;' '' 'an interrupt given up taken again'
mistake $D '	return ++u->wakes <= LGA_USBC_WAKES_A_TURN;' '	return true;' 'a line that is stuck served for ever'
mistake $D '	if (now - u->wakes_at >= 10000) {' '	if (false) {' 'the interrupts of a day added up'
mistake $D 'u->offered = u->step >= LGA_USBC_TELL && ' 'u->offered = ' 'the battery told at step 1'
mistake $D '	if (u->step >= LGA_USBC_TELL && link' '	if (link' 'the link told at step 1'
mistake $D 'u->ops->link(link == TYPEC_LINK_THERE);' 'u->ops->link(true);' 'the link never told that the cable is out'
mistake $D '	if (u->failures >= 3) {
		u->offered = false;
	}' '' 'the battery told of a plug nobody sees any more'
mistake $D '	if (why == NULL && !(l.power_status & TCPCI_PS_VBUS_KNOWN)) {' '	if (0) {' 'VBUS not asked of the charger when the port does not watch it'
mistake $D '		why = tcpci_look_bad(&l);' '		why = NULL;' 'a bus that reads as all ones believed'
mistake $D '#define LGA_USBC_LISTENING_MS   2000u' '#define LGA_USBC_LISTENING_MS   4000u' 'the link left without a word for too long'
mistake $D '#define LGA_USBC_ATTACHED_MS    250u' '#define LGA_USBC_ATTACHED_MS    1000u' 'a cable looked at too rarely'
mistake $D '	if (u->failures++ % LGA_USBC_SAY_FAILURES == 0 || why != u->failure) {' '	if (++u->failures != 0) {' 'every failure said'
mistake $D 'if (wet != u->wet) {' 'if (wet != NULL) {' 'water said again and again'
mistake $D 'u->look.fault_status != before && ' '' 'a fault said at every look'
mistake $D '		idle = LGA_USBC_DETAIL_SOON_MS; ' '		idle = idle; ' "the end of the charger detection missed"

# the kernel's half
mistake $K '	gic_v3_spi_mask(intid);' '	(void)intid;' 'a level that comes again and again before the thread runs'
mistake $K '		gic_v3_spi_unmask(IRQ_INTID);' '' 'the line never let through again'
mistake $K '		(void)hakios_lga_gpio_irq_done(LGA_GPIO_CPM, IRQ_PAD);
		gic' '		gic' "the pad's own latch never cleared"
mistake $K '			(void)hakios_lga_gpio_no_irq(LGA_GPIO_CPM, IRQ_PAD);
			why' '			why' 'a pad left on with nobody behind it'
mistake $K '		gic_v3_spi_detach(IRQ_INTID);' '' 'a stuck line left attached'
mistake $K '	if (!usbc.listening || usbc.failures != 0) {' '	if (usbc.failures != 0) {' "the pad taken without the chip's interrupt"
mistake $K '	if (step == LGA_USBC_OFF) {' '	if (false) {' 'lga_usbc=0 that is not off'
mistake $K '#define STEP_DEFAULT            LGA_USBC_TELL' '#define STEP_DEFAULT            LGA_USBC_LOOK' 'nobody told of the cable by default'
mistake $K '	there = usbc.offered;' '	there = true;' 'a cable that is out offered to the battery'
mistake $K '		thread_terminate(current_thread());
		return;' '' 'a chip that is not there watched all the same'
mistake $K '	lck_mtx_unlock(&usbc_lock);
	return wait;' '	return wait;' 'the lock kept'
echo "lga-usbc-test: $n mistakes, all caught"
