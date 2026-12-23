#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What stands between iOS's bluetoothd and a Broadcom controller that is not Apple's (drivers/bluetooth/bcm: hakios.bt_host.h,
# hakios.bt_host_rules.h, hakios.bt_scan_cmd.h, hakios.bcm_bt_host.c, hakios.bcm_bt_kctl.c, hakios.bcm_sco.h), on this machine:
# the files as they stand with a simulated controller and the order of bluetoothd's start (tools/bt_host_test.c), and on the
# kernel control with a small kernel (tools/bt_kctl_test.c), under the address and undefined-behaviour sanitizers. Then the same
# with one mistake in each copy: every one has to fail, or the tests would not have caught that mistake.
# usage: tools/bt-host-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
D=drivers/bluetooth/bcm
for h in kern/clock.h kern/locks.h libkern/libkern.h libkern/OSAtomic.h mach/mach_time.h pexpert/pexpert.h sys/fcntl.h \
    sys/hakios.log.h sys/hakios.xnu.h sys/kern_control.h sys/kpi_mbuf.h sys/proc.h sys/sys_domain.h sys/systm.h sys/ttycom.h \
    sys/kernel_types.h hakios.dev_strict.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "bt_kctl_kernel.h"' > "$tmp/kernel/$h"
done
build() {       # build <host|kctl> <copy of the tree> <output> <more>
	case $1 in
	host) set -- "$2" "$3" "$4" "$2/tools/bt_host_test.c" ;;
	kctl) set -- "$2" "$3" "$4" "$2/tools/bt_kctl_test.c" "$2/$D/hakios.bcm_bt_kctl.c" "$2/$D/hakios.bcm_bt_host.c" ;;
	esac
	in=$1 out=$2 more=$3
	shift 3
	cc -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers $more -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -I "$tmp/kernel" -I "$in/$D" -I "$in/tools" "$@" -o "$out"
}
for t in host kctl; do
	build $t . "$tmp/$t" ""
	"$tmp/$t"
done

n=0
missed=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir -p "$tmp/m$n/$D" "$tmp/m$n/tools"
	cp $D/*.h $D/hakios.bcm_bt_kctl.c $D/hakios.bcm_bt_host.c "$tmp/m$n/$D/"
	cp tools/bt_host_*.[ch] tools/bt_kctl_*.[ch] "$tmp/m$n/tools/"
	python3 - "$tmp/m$n/$D/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("bt-host-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	caught=
	for t in host kctl; do
		# the codecs' mistakes in the codecs' test first; the kernel control's files are only in the other
		case $t$1 in host*.c | hosthakios.bcm_sco.h) continue ;; esac
		build $t "$tmp/m$n" "$tmp/m$n/$t" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
		timeout 60 "$tmp/m$n/$t" >/dev/null 2>&1 || { caught=$t; break; }
	done
	if [ -z "$caught" ]; then
		echo "bt-host-test: NOT CAUGHT: $4" >&2
		missed=$((missed + 1))
	else
		echo "bt-host-test: caught: $4"
	fi
	rm -rf "$tmp/m$n"
}
H=hakios.bt_host.h
R=hakios.bt_host_rules.h
S=hakios.bt_scan_cmd.h
G=hakios.bcm_bt_host.c
K=hakios.bcm_bt_kctl.c
mistake $S 'at = apple ? 5 : 3;' 'at = 3;' "Apple's two bytes after the PHYs read as a scan type"
mistake $S 'each = apple ? 7 : 5;' 'each = 5;' "Apple's scan-core window taken for the next PHY"
mistake $S 'if (s->on && s->duration != 0) {' 'if (false) {' 'a scan that ends by itself sent as one that does not'
mistake $S 'p[1] = s->filter_kind;' 'p[1] = 0;' 'the filter for duplicates lost'
mistake $S 'bt_scan_phy_write(p + 8, &s->phy[1]);' 'bt_scan_phy_write(p + 3, &s->phy[1]);' "the second PHY's scan in the place of the first's"
mistake $R 'return n == 6 && memcmp(p, k->addr, 6) == 0 ? BT_ST_OK : BT_ST_DISALLOWED;' 'return -1;' 'the address given to bluetoothd to change'
mistake $R 'baud == k->baud' 'baud != 1' 'another rate called done'
mistake $R 'case 0xFC4E:' 'case 0xFC4F:' "the patch's launch let through"
mistake $R 'n >= 1 && p[0] == 0 ? -1 : BT_ST_DISALLOWED' '-1' 'the sleep mode let through'
mistake $R 'memset(ret, 0, 8);
		*what = "Apple' 'return 4;
		*what = "Apple' 'statistics shorter than bluetoothd reads'
mistake $R 'ret[0] = err_report;' 'ret[0] = 0;' 'the damaged-packet setting not read back as written'
mistake $R 'n >= 1 && p[0] == 0x0D' 'n >= 1' "a set-up command of Apple's called done"
mistake $R 'op == BT_VSC_APPLE_FAMILY || op == 0xFDFD' 'op > 1 || op == 0xFDFD' 'a byte of an address for the log'
mistake $H 'h->family != BT_FAMILY_NONE ? h->family : ext' 'ext' "Apple's scan in another family than the controller's"
mistake $H '& 0x60) == 0x60 && h->le_ext_reports' '& 0x60) == 0x60' 'reports bluetoothd did not ask for'
mistake $H '(p[1] & 0x10) != 0;' '(p[1] & 0x01) != 0;' "another event's bit of the mask"
mistake $H 'h->family = BT_FAMILY_NONE;
	h->scanning' 'h->scanning' "a reset that is not noticed"
mistake $H 'bt_host_own_step(h, h->scan_on.op, h->scan_on.p, h->scan_on.n);' '' 'a scan not switched on again'
mistake $H 'bt_host_own_step(h, h->scan_on.op, off, h->scan_on.n);' '' 'scan parameters changed under a scan'
mistake $H 'h->own.did == BT_DID_RESCANNED && at == 0' 'false' 'going on when the scan would not stop'
mistake $H '} else if (h->own.result == BT_ST_OK) {' '} else if (false) {' 'a step that failed called done'
mistake $H 'if (h->own.sent || h->credits == 0) {' 'if (h->own.sent) {' 'a command without a credit'
mistake $H 'if (h->out.at != 0 && h->out.b[0] != 0x01) {' 'if (false) {' "a command into the client's data"
mistake $H 'if (h->event_n == 0 || (h->in.at != 0 && h->in.b[0] != 0x04)) {' 'if (h->event_n == 0) {' "an answer into the controller's data"
mistake $H 'if ((h->own.live || h->held_n != 0) && h->held_n < BT_HOST_HELD) {' 'if (false) {' "a client's command between two steps"
mistake $H 'h->late = h->own.sent ? h->own.step[h->own.at].op : 0;' '' 'a late reply given to bluetoothd'
mistake $H 'if (now_ms - h->own.since < BT_HOST_WAIT_MS) {' 'if (true) {' 'a wait without an end'
mistake $H 'out[at + 1] = (uint8_t)(s->as >> 8);' '' "a reply under another command's opcode"
mistake $H 'status == BT_ST_UNKNOWN_ADV_SET && s->sent' 's->sent' 'any refusal of an address called done'
mistake $H 'h->addr[k].has = false;
				return 0;' 'return 0;' 'an address given to the set each time'
mistake $H 'if (h->addr[i].has && h->addr[i].set == p[0]) {' 'if (false) {' 'an old address kept beside the new one'
mistake $H 'status = status_event ? e[3] :' 'status = status_event ? 0 :' 'a refusal by Command Status not seen'
mistake $H 'return i == 4 ? 5u + (bt_scan_le16(b + 3) & 0x3FFFu) : 0;' 'return i == 3 ? 4u + b[3] : 0;' "ISO data's length read as a voice packet's"
mistake $H 'if (status == BT_ST_UNKNOWN_COMMAND) {' 'if (status != BT_ST_OK) {' 'a reply made up for a command the controller knows'
mistake $H 'h->held_n = h->event_n = 0;' '' "the last client's answers given to the next"
mistake $H '&& h->known[i].has && n == 0' '&& n == 0' 'a value nobody read'
mistake $G 'strcmp(arg, "2") == 0 : bt_port->whole_layer' 'strcmp(arg, "0") != 0 : bt_port->whole_layer' "the Galaxy S9 with more than it had"
mistake $G 'if (!bt_command(BT_HCI_RESET, NULL, 0, NULL, NULL, 1000, false)) {' 'if (false) {' "the controller tied to a family by the kernel's own reads"
mistake $G 'if (lck_mtx_try_lock(&sending)) {' 'lck_mtx_lock(&sending); {' 'the pump waiting for a client that waits for the pump'
mistake $G 'memcpy(host.setup.addr, addr, sizeof(host.setup.addr));' '' 'the address not known to the layer'
mistake $G 'ok = ok && send_own(CLIENT_WRITE_MS);
	lck_mtx_unlock(&sending);' 'lck_mtx_unlock(&sending);
	ok = ok && (lck_mtx_lock(&state), send_own(CLIENT_WRITE_MS));' 'a lock held while bytes are sent'
mistake $G 'bt_host_tick(&host, (uint32_t)(ns / NSEC_PER_MSEC));' '' 'no clock for a step without a reply'
mistake $K 'bt_layer_client();' '' "the last client's half command before the next one's"
mistake $K 'if (bt_layer_on() && kctl_rx_len + BT_LAYER_OUT_MAX <= sizeof(kctl_rx)) {' 'if (false) {' "the layer's own answers not given"
mistake hakios.bcm_sco.h 'p[0] = BCM_SCO_TRANSPORT;' 'p[1] = BCM_SCO_TRANSPORT;' "the pins' rate changed instead of the way"
mistake hakios.bcm_sco.h 'memcmp(ret, p, sizeof(p)) != 0' 'false' 'a change nobody made called made'
echo "bt-host-test: $n mistakes, $missed not caught"
[ $missed = 0 ]
