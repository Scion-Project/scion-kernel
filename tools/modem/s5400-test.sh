#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's modem driver, whole, on this machine (drivers/modem/s5400: its seven files as they stand, and /dev/scion-modem): built with a made-up
# phone (tools/modem/s5400/phone.c: pads, power, the PCIe port, storage with real file systems) and a made-up modem
# (tools/modem/s5400/modem.c: its ROM, boot loader and main image as docs/pixel10-modem.md describes them) under the address and
# undefined-behaviour sanitizers, and run from every s5400=N to a modem that is served, through every refusal and a crash
# (tools/modem/s5400/driver.c), with a program that has the telephone too (tools/modem/s5400/program.c). Then the same with one mistake in each copy: every one has to fail, or the test would not have
# caught that mistake. Every byte of the "phone's own" is made up. It proves the driver's order, bounds and refusals; whether a
# real modem answers like this one, only a phone can say.
# usage: tools/modem/s5400-test.sh [right]
set -e
cd "$(dirname "$0")/../.."
top=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
command -v mkfs.ext4 >/dev/null || PATH=$PATH:/sbin:/usr/sbin
(cd "$tmp" && python3 "$top/tools/modem/s5400/phone.py" "$top/tools/modem/f2fsro.xz.b64" && mkfs.ext4 -q -F -b 4096 -O ^has_journal -d tree modem.img 4M)
for h in kern/clock.h kern/kalloc.h kern/startup.h kern/thread.h kern/thread_call.h libkern/zlib.h mach/vm_param.h machine/machine_routines.h \
    net/kpi_interface.h kern/locks.h miscfs/devfs/devfs.h sys/conf.h sys/filio.h sys/param.h sys/proc.h sys/select.h sys/uio.h sys/vnode.h pexpert/pexpert.h sys/errno.h sys/hakios.log.h sys/hakios.physmap.h sys/hakios.xnu.h sys/systm.h hakios.lga_board.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "kernel.h"' > "$tmp/kernel/$h"
done
mkdir "$tmp/right"
cp drivers/modem/s5400/* drivers/modem/sipc/*.h drivers/modem/sipc/hakios.cell_dev.c drivers/modem/hakios.ext4ro.h drivers/modem/hakios.f2fsro.h "$tmp/right/"
SEARCH="-I drivers/soc/lga/cpm -I drivers/soc/lga/gpio -I drivers/soc/lga/board -I drivers/soc/lga/pcie -I drivers/soc/pci -I drivers/storage/super"
export ASAN_OPTIONS=detect_leaks=0
compile() {     # compile <directory of the files> <object> <file> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -Wno-format -Wno-unused-function $4 -D_GNU_SOURCE -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -I "$tmp/kernel" -I "$1" $SEARCH -I tools/modem/s5400 -c "$3" -o "$2"
}
link() {        # link <objects> <output>
	cc -fsanitize=address,undefined "$1"/*.o -lz -o "$2"
}
mkdir "$tmp/objects"
for f in "$tmp"/right/*.c tools/modem/s5400/driver.c tools/modem/s5400/phone.c tools/modem/s5400/modem.c tools/modem/s5400/program.c; do
	compile "$tmp/right" "$tmp/objects/$(basename "$f" .c).o" "$f"
done
link "$tmp/objects" "$tmp/test"
(cd "$tmp" && ./test)
[ "$1" = right ] && exit 0

n=0
mistake() {     # mistake <file, a .c> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/right/$1" "$tmp/m$n/"
	cp -r "$tmp/objects" "$tmp/m$n/objects"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("s5400-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	compile "$tmp/right" "$tmp/m$n/objects/${1%.c}.o" "$tmp/m$n/$1" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-const-variable"
	link "$tmp/m$n/objects" "$tmp/m$n/test"
	if (cd "$tmp" && timeout 300 "$tmp/m$n/test" >/dev/null 2>&1); then
		echo "s5400-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "s5400-test: caught: $4"
	rm -rf "$tmp/m$n"
}
M=hakios.s5400.c
W=hakios.s5400_hw.c
F=hakios.s5400_files.c
S=hakios.s5400_start.c
L=hakios.s5400_link.c
R=hakios.s5400_radio.c
G=hakios.s5400_gnss.c
# its leave, and what must not happen without it
mistake $M '|| allowed != 1) {' '|| allowed == 7) {' 'the modem switched on with s5400_power=0'
mistake $M 'if (!lga_board_is_phone()) {' 'if (0) {' 'QEMU taken for the phone'
mistake $M '&& s5400.crashes < STARTS_MOST' '&& s5400.crashes < 40' 'started again without end'
mistake $M 's5400_radio_stop();
			s5400_off();' 's5400_radio_stop();' 'left with power after a crash'
mistake $R 'ril.may_radio = s5400.plan.radio && allowed == 1;' 'ril.may_radio = s5400.plan.radio;' 'the radio on without s5400_radio=1'
mistake $R 'ril.may_radio = s5400.plan.radio && allowed == 1;' 'ril.may_radio = allowed == 1;' 'the radio on at a step before the telephone'
mistake $R 'ril.want |= S5400_WANT_RADIO_OFF;' ';' 'the radio left as the modem has it'
# the phone's own
mistake $F '    s5400_given(o->id[0], o->id_length[0]) && s5400_given(o->id[1], o->id_length[1]);' '    true;' "a field of zeros taken for the phone's own"
mistake $F 'return there && signed_ ? NULL' 'return there ? NULL' 'started without the signature'
mistake $F 'return there && signed_ ? NULL' 'return signed_ ? NULL' "started without the phone's own fields"
mistake $F 'say("s5400: a board of' 'say("s5400: %s\n", (const char *)f->opaque.id[0]); say("s5400: a board of' "the phone's own field in the log"
mistake $F 'say("s5400: a board of' 'say("s5400: %02x%02x\n", f->opaque.signature[4], f->opaque.signature[5]); say("s5400: %02x%02x%02x%02x\n", f->opaque.signature[0], f->opaque.signature[1], f->opaque.signature[2], f->opaque.signature[3]); say("s5400: a board of' 'a part of the signature in the log'
mistake $F 'say("s5400: a board of' 'uint32_t sum = 0; for (uint32_t i = 0; i < 15; i++) { sum = sum * 31 + f->opaque.id[0][i]; } say("s5400: %u\n", sum); say("s5400: a board of' 'a sum over a field in the log'
mistake $S 'if (why != NULL) {
		return why;
	}
	boot_words();' 's5400.shared[S5400_HANDOVER + 0x42] ^= 1; if (why != NULL) {
		return why;
	}
	boot_words();' 'the block handed over with a byte changed'
mistake $S 'if (why != NULL) {
		return why;
	}
	boot_words();' 'if (why != NULL) {
		return why;
	}
	bzero(s5400.shared + S5400_HANDOVER, S5400_HANDOVER_SIZE); boot_words();' 'zeros handed over'
mistake $S 'bzero(s5400.shared + S5400_HANDOVER, S5400_HANDOVER_SIZE);' ';' "the phone's own fields left in the shared memory"
mistake $F 'if (error != 0 || size != place->size) {' 'if (0) {' 'started without an NV file'
mistake $F 'f->nv_size[i] = place->size;' 'f->nv_size[i] = place->size; extern int hakios_ufs_write_partition(const char *, uint64_t, const uint8_t *, uint64_t); (void)hakios_ufs_write_partition("efs", 0, f->nv[i], 4096);' "a write to the phone's EFS"
mistake $L '*size = rfs.file[which].store.size;
	return rfs.file[which].store.now;' '*size = s5400.files.nv_size[which];
	return s5400.files.nv[which];' 'after a crash it does not get what it had written'
# the start
mistake $F "== 'b' ? 'b' : 'a'" "== 'b' ? 'a' : 'b'" 'the image of the other half'
mistake $F 'e == Z_STREAM_END && z.avail_out == 0' 'e == Z_OK' 'the radio configuration not unpacked'
mistake $W "for (uint64_t pa = at & ~(uint64_t)PAGE_MASK;" "for (uint64_t pa = at + size;" "memory of XNU's given away"
mistake $W 'MSI_ENABLE);' '0);' 'its interrupts left off'
mistake $W 'cfg->wr32(cfg->ctx, at + 4, (uint32_t)S5400_BOOTINFO);' ';' 'its interrupts written nowhere in particular'
mistake $W 'ep.ident.vendor != S5400_PCI_VENDOR || ep.ident.device != S5400_PCI_DEVICE' 'ep.ident.vendor == 0' 'another chip taken for the modem'
mistake $W 'if (!lga_pcie_smmu_ok(' 'if (0 && !lga_pcie_smmu_ok(' 'let at memory though its addresses go elsewhere'
mistake $W 'if (!s5400.link) {
		return' 'if (0) {
		return' 'its doorbell rung with the link down'
mistake $S 's5400_link_up(1)) != NULL ||' 's5400_link_up(0)) != NULL ||' 'its ROM asked for full speed'
mistake $S 's5400_link_down();
	for (polls' 'for (polls' 'the link not put down for its boot loader'
mistake $S 'sipc_mem_wr32(s5400.shared, SIPC_MEM_MAGIC, S5400_MAGIC_BOOT);' ';' 'its ROM not told that this is a start'
mistake $S 'length != 4 || word != want' 'length != 4' 'a refusal not heard'
mistake $S 'at += count;' 'at += count - (at == 0);' 'a byte of the download twice'
mistake $S '(void)s5400_lines_do(s5400_lines_off, S5400_OFF_STEPS);' ';' '"off" that leaves it with power'
mistake $L 'if ((ours & ~its) != 0) {' 'if (0) {' 'used for what it cannot do'
mistake $L 'if (s5400.online && !s5400_line_is(S5400_CP_ACTIVE)) {' 'if (0) {' 'its line not looked at: a crash not seen'
mistake $L 'case SIPC_CMD_CRASH_EXIT:
		return "it has crashed";' 'case SIPC_CMD_CRASH_EXIT:
		return NULL;' 'a crash it says itself not heard'
# what is served
mistake $L 'count.unknown++;' 'if (h->channel == S5400_CH_OEM) { s5400_radio_heard(data, h->length); } count.unknown++;' "the maker's channel read as telephony"
mistake $L 'h->channel == s5400_radio_channel() && sit_joined' 'h->channel == S5400_CH_IPC && sit_joined' "the other half's SIM never heard"
mistake $L 'if (!s5400.link) {
		missed_bell |= 1;
		return;
	}' '' 'told while the link sleeps'
mistake $L 'missed_bell = 0;
			why = s5400_ring(S5400_BELL_MESSAGE);' 'missed_bell = 0;' 'a message kept back and forgotten'
mistake $R 'n != 0 && ril.context && channel ==' 'n != 0 && ril.context && channel !=' 'packets of another context taken'
mistake $R 'if (pdp.addressed && (!ril.context ||' 'if (0 && (!ril.context ||' 'an address that stays after the context'
mistake $R '&pdp.budget_kb, sizeof(pdp.budget_kb)' '&sim, 0' "the owner's budget not read"
mistake $G 'memcpy(s5400.shared + S5400_GNSS, s5400.files.gnss, s5400.files.gnss_size);' ';' 'the GPS chip started without its firmware'
mistake $G 'now - asked >= S5400_GNSS_ANSWER_MS' 'false' 'waited for without end'
# a program's
D=hakios.cell_dev.c
mistake $R 's5400.plan.radio && user == 1 &&' 'user == 1 &&' 'a device at a step before the telephone'
mistake $R 'user == 1 && hakios_cell' 'user != 7 && hakios_cell' 'a device nobody asked for'
mistake $R 'return s5400_user_may(m, n, ril.may_radio);' 'return true;' 'anything let through to the modem'
mistake $R 'return s5400_user_may(m, n, ril.may_radio);' 'return s5400_user_may(m, n, true);' 'the radio on without leave, for a program'
mistake $R '&& !ril.follows && PE_parse' '&& PE_parse' 'two data contexts asked for'
mistake $R '	if (ril.follows) {
		hakios_cell_dev_here(false);
	}' '' 'a program not told that the modem is gone'
mistake $R '(answer && s5400_ril_word(m + 6) >= S5400_RIL_THEIRS)' 'answer' "the driver's answers given to a program"
mistake $R 'hakios_cell_dev_here(true);' 'hakios_cell_dev_heard(m, length);' 'a start that is not said as one'
mistake $R 'hakios_cell_dev_next(question, sizeof(question))' 'hakios_cell_dev_next(question, 256)' 'a long question never sent'
mistake $D '(void)cdevsw_setkqueueok(major, &cell_dev_cdevsw, 0);' ';' 'a device poll() refuses'
mistake $D 'GID_WHEEL, 0600' 'GID_WHEEL, 0666' 'a device for everybody'
mistake $D 'selwakeup(&readers);' ';' 'a program that waits and is not woken'
mistake $D 'selrecord(p, &readers, wql);' ';' 'a wait nobody knows of'
mistake $D 'if (error == 0 && uio_resid(uio) <' 'if (false && uio_resid(uio) <' 'a message cut to the reader'
mistake $D '!talk.here ? ENOTCONN :' '' 'a question for a modem that is gone'
mistake $D 'n > (user_ssize_t)CELL_TALK_MOST' 'n > 2 * (user_ssize_t)CELL_TALK_MOST' 'a message past its place'
mistake $D 'command == FIONBIO ||' '' 'one that has to wait where it must not'
mistake $D 'return opened ? 0 : EBUSY;' 'return opened ? 0 : 0;' 'opened twice'
mistake $D '	bzero(m, CELL_TALK_MOST);
	kfree_data(m, CELL_TALK_MOST);
	return error;
}

static int
cell_dev_write' '	return error;
}

static int
cell_dev_write' 'memory never given back'
echo "s5400-test: all $n mistakes were caught"
