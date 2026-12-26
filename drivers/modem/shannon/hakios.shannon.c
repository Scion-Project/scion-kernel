// SPDX-License-Identifier: MIT-0
/*
 * The cellular modem of the Galaxy S9 (starlte, SM-G960F): the Samsung "Shannon" CP that is part of the Exynos 9810
 * itself (Samsung's driver calls it ss360ap). Only with boot-arg cp=N on this phone; with cp absent or 0 nothing
 * below runs: no register is read, no memory mapped, no call made to the secure world.
 *
 * WHAT THE CP IS, AS THE AP SEES IT (the phone's device tree and Samsung's kernel, read as data)
 *   its memory     146 MB of the phone's DRAM at 0xF0000000 (the device tree's reserved "modem_if"), outside XNU's
 *                  RAM. The CP sees it at 0x40000000. The image's own table (below) divides it:
 *                    0x0000000  the CP's code and data, 121 MB (BOOT at 0, MAIN at 0x10000, NV at 0x4900000)
 *                    0x7900000  VSS, the voice processor's, 7 MB
 *                    0x8000000  IPC, 5 MB: the memory both sides talk through
 *                    0x8500000  ZMC, 11 MB: downlink packets' buffers (not used here)
 *                    0x9000000  VPA, 2 MB
 *   its image      the phone's RADIO partition, read only, used exactly as it is. It starts with a table of
 *                  contents of 32-byte entries (name[12], offset in the partition, address for the CP, size, CRC-32,
 *                  number): TOC, BOOT, MAIN, VSS, NV, OFFSET. An entry goes to (its address - BOOT's address) in the
 *                  CP's memory. NV has no bytes in RADIO: it is the place of the phone's own non-volatile data
 *                  (Android's boot daemon copies /efs/nv_data.bin there). This driver never writes the EFS partition
 *                  and never mounts it. With cp_nv=2 (the owner's decision of 13 Nov 2026) it READS /nv_data.bin out
 *                  of EFS at boot through a read-only ext4 reader (hakios.ext4ro.h over hakios_ufs_read_partition,
 *                  which has no write path), keeps it in RAM for the run and gives it to the CP; only its size and a
 *                  CRC prefix are logged. With cp_nv=1 it takes a file "nv_data.bin" that the boot image's builder
 *                  put beside the kernel (hakios_image_file("fw", ...)); without either the place is filled with zeros.
 *   the secure     the image is checked and the CP's memory closed by Samsung's EL3 monitor, not by us:
 *   world          SMC 0x82000700 with x1 = the mode (2: open the memory for loading; 0, or'ed with the memory's
 *                  address when the image carries its memory table: check BOOT and MAIN and lock), x2 = BOOT's size,
 *                  x3 = MAIN's size, each between SMC 0x82001011 x1 = 0 and x1 = 1 (the hash engine's clock on and
 *                  off). Its answer is 0 or one of Samsung's error numbers (smc_error below). If it refuses, this
 *                  driver stops: nothing is patched, skipped or retried another way.
 *   the PMU        0x14060000. CP_CTRL_NS (0x30) and CP_CTRL_S (0x34) belong to the secure world and are read and
 *                  written through the same SMC (x1 = 3 read, with x2 = 0 or 1 for the low and high half, x3 = 0 for
 *                  _S and 1 for _NS; x1 = 4 write, x2 = the value). CP_STAT 0x38, CENTRAL_SEQ_CP_CONFIGURATION 0x280
 *                  and _STATUS 0x284 (bits 23:16: 0x80 while the CP is held in reset), RESET_SEQUENCER_STATUS 0x504
 *                  (bits 2:0: 0 before the CP has ever been powered, 5 when it has), the CP's power-down
 *                  configuration 0x1320-0x1338, CLEANY_BUS_CP 0x3920/0x3924.
 *   AP2CP_CFG      0x14820000 bit 0: EL3 prepares the CP's view of the memory at cold boot; writing 1 here lets the
 *                  CP's processor run.
 *   the mailbox    0x14170000. INTGR1 (0x1C) bit n raises interrupt n at the CP; INTSR0 (0x14) bits 31:16 are the
 *                  CP's interrupts to the AP, cleared through INTCR0 (0x0C) and masked by INTMR0 (0x10); 64 shared
 *                  words ISSRn at 0x80 + 4n. This phone's use: word 0 the AP's message, word 1 the CP's, word 2 the
 *                  AP's state (bit 0 wake lock, 4:1 state, 5 "PDA active", 13:6 the board's revision, 15:14 dual
 *                  SIM), word 3 the CP's state (4:1 state, 5 "LTE active"). Interrupt 0 each way says "word 0/1 has
 *                  a message"; the AP's 1 is "wake up". Read by polling here (the interrupts stay masked).
 *   a message      bit 7 valid; with bit 6 a command in bits 5:0 (1 INIT_START, 2 INIT_END, 8 PHONE_START,
 *                  0xD PIF_INIT_DONE, 7 CRASH_RESET, 9 CRASH_EXIT); without it bit 0 "there is data in the rings".
 *   the IPC        its first words are a magic number and an "access" word, then the old two queues' pointers; the
 *   memory         boot loader of the CP talks through the old "raw" queue (to the CP at 12288, 2084864 bytes;
 *                  from it at 2097152, 2097152 bytes; head and tail words at 24/28 and 32/36) with the magic "BOOT"
 *                  (0x424F4F54). The running CP talks through rings of buffers (Samsung's "SBD"): at 2048 a table
 *                  the AP writes (version, channels, per channel and direction the ring's length, buffer size and
 *                  where its arrays of offsets and sizes are), the rings' read and write counters after it, the
 *                  buffers from 64 KB up; magic 0xAA and access 1 once the link is up.
 *   a frame        Samsung's SIPC5: a byte 0xF8 (bit 2: padded), the channel, the length (16 bits, header included),
 *                  then the message. Channels: 215 the boot loader, 235 the phone's control messages ("FMT"),
 *                  245 the CP's file requests to the AP ("RFS").
 *
 * THE STAGES (cp=N)
 *   1  a look, nothing changed: the PMU's and the mailbox's registers, the two secure words (the SMC's read),
 *      the first words of the CP's memory as the boot loader left it, RADIO's table of contents.
 *   2  that, and the image loaded and checked: the CP's power domain started if it never was (CP_CTRL_NS bit 1,
 *      CP_CTRL_S bit 3), the memory opened (mode 2), BOOT, MAIN and VSS copied from RADIO and compared with the
 *      table's CRCs, the NV place filled (zeros, or the builder's file with cp_nv=1), then the secure world's
 *      check (mode 0). Its answer is logged. The CP is not started.
 *   3  that, and the CP started: the mailbox cleared, the AP's state word set, AP2CP_CFG written, the CP's state
 *      waited for, the boot loader's two questions (0x900D, answer 0xA00D; 0x9F00, answer 0xAF00), then the
 *      running CP's INIT_START, the ring table written, PIF_INIT_DONE, and its PHONE_START: "THE CP IS UP".
 *      It is watched for cp_wait seconds (20) and then put back in reset.
 *   4  that, and the link, ONLY with the phone's own NV data loaded (cp_nv=1): the one command this driver ever
 *      sends that changes anything, "phone state: low power mode" (Samsung IPC's power group 0x01, number 0x07,
 *      "execute", the two bytes 01 00: what Android sends for airplane mode), is put in the ring first, then
 *      INIT_END is said (and said again on every PHONE_START until the CP stops repeating it: it looks at the one
 *      message word about every 100 ms, and anything written there sooner replaces INIT_END). The running
 *      CP otherwise goes to its NORMAL state by itself, receiver on, looking for a network (seen on 12 Nov 2026 with
 *      zeros for NV; never again: with zeros or without cp_nv=1 this stage is refused and the run stays at stage
 *      3). The CP is stopped at once if its next "phone state" is not low power, if none comes in 5 s, or if a
 *      registration state other than "none" is ever reported. Everything the CP sends is logged (the channel, the
 *      message's group, number and type, its length; the phone state, the SIM status bytes, the registration state;
 *      a file request's kind, name, offset and length), one harmless question is asked (the modem's software
 *      version) and its answer logged. The CP's file requests are NOT answered and nothing it wants stored is
 *      kept. After cp_wait seconds (25) the CP is put back in reset.
 *
 *   5  that, and, ONLY when the phone's owner has asked for it, the radio: with the CP confirmed in low power mode
 *      and the SIM's status "ready" (0x82 or 0x83; a locked SIM ends the run, no PIN is ever sent), "phone state:
 *      normal" is asked for (the bytes 02 02: what Android sends when airplane mode is switched off). The phone
 *      then registers on its network as it does under Android. Logged: the phone state, every registration state,
 *      the serving network's operator code, the signal words. Two minutes after it has registered (or 90 s after
 *      the request if it has not) low power mode is asked for again, confirmed, and the CP put back in reset.
 *      No call, message, network or band selection is ever asked for; a data session only in stage 6.
 *
 *   6  that, and, ONLY with an access point name given by the builder (cp_apn=NAME: the operator's published default
 *      one; none is built in), a data context: 5 s after the phone has registered the context is defined (Samsung
 *      IPC's packet group 0x0D, number 1, "set": enable, context 1, type 2, the name) and, if the CP's general
 *      response accepts that, activated (number 4, "set": enable, context 1, no user name or password). These are
 *      the layouts of the public numbering for older Samsung modems, NOT confirmed for this one: the CP's answer
 *      to each is the result of the stage, and a refusal ends it (no second form is tried). Logged: each result
 *      word, the packet group's notifications (the call status' bytes; of the address configuration its length,
 *      context and the first octet only), and how many packets the CP put on the data channels (their length and
 *      IP version; nothing is sent on them and none is passed on). 20 s later the context is deactivated, then
 *      low power mode, then reset, as in stage 5.
 *
 *   7  that, and three packets of our own through the context, made and checked in this file (no interface is
 *      made, nothing of the system's is carried): with the context's IPv4 address and first DNS server taken from
 *      the CP's address configuration (kept in memory for the run, never logged beyond one octet), one ICMP echo
 *      request (to cp_ping=A.B.C.D, or to that DNS server) and one DNS question for the A record of example.com go
 *      up, and whatever comes down is checked (lengths, header and data checksums, addresses, the echo's and the
 *      question's identifiers) and counted: answered, not ours, IPv6, malformed. The rings, as Samsung's kernel
 *      uses them on this phone (read as facts): a data packet has no frame header, its channel (10: context 1) is
 *      in the upper half of its ring slot's size word; up through the "data" ring; down either through the "high
 *      priority" ring or, for the "data" ring, into buffers of the 11 MB "ZMC" region behind the IPC memory: the
 *      AP writes each slot's 64-bit data offset (from the IPC memory's start) and moves the ring's read counter
 *      as its offer, the CP fills a buffer, sets the slot's size word and moves the write counter. Here slot k
 *      always has the same 4 KB cell k, the offsets are never read back for use, the CP's counter is checked
 *      against the ring's length and against what was offered, a length over 2048 is a malformed packet, and a
 *      packet is copied out before it is looked at.
 *
 * NEVER DONE HERE: no partition is written; EFS is not read; no request that sets an identity, a band, a power or
 * a calibration value, no test or factory mode, no PIN; the radio is on only in stage 5. An answer that could carry
 * an identity is logged as its length only.
 *
 * kern.hakios.cp.state reads where it got to (the stage reached, 100 + a stage that failed, 200 stopped);
 * kern.hakios.cp.go: 1 the state printed, 2 the CP stopped (reset asserted), 3 the version asked again.
 *
 * THE ARGUMENTS
 *   cp=N         the first N of the Galaxy S9's modem's six stages (1 a look, 2 its image loaded and checked, 3 started, 4 the link, 5 the network, 6 a data context, 7 three packets through it); 0 or none: left alone
 *   cp_sim=1     in low power mode, once the SIM is ready, one read of its administrative data file (EF_AD, 4 bytes: no identity) is asked, to see if the modem takes the public numbering's SIM read (seen twice on an SM-G960F: refused, result 0x8001)
 *   cp_ping=A.B.C.D  the address stage 7 sends its one echo request to (none: the context's first DNS server)
 *   cp_apn=NAME  the access point name stage 6 asks the data context for (the operator's published default; none: no stage 6)
 *   cp_nv=1      the phone's own NV data, a file nv_data.bin the image's builder put beside the kernel, is given to the modem (none: zeros, and no stage 4)
 *   cp_if=1      with cp=6 or 7 and cp_apn: the active data context becomes a network interface, pdp_ip0 (IPv4, point to point, the CP's address for it), and stays up: no deactivation, no return to low power, no two-minute limit; the modem runs until kern.hakios.cp.go=2. Off: the stages end as before
 *   cp_cid=N     the data context's number, 1 to 8 (1; on LTE 1 is the attach's default bearer, and on Play 260-06 its
 *                activation was refused with 0x8005, 25 Dec 2026)
 *   cp_iaa=2     the same profile, but set in low power mode just before normal mode (as Android's RIL): no second attach 10 s later
 *   cp_iaa=1     before the data context: the LTE initial attach profile (0x0D14, SET, 194 bytes: mode 1, profile 1,
 *                IPv4 (2), the access point name at byte 3, the roaming type 2 at byte 192: the layout of the S9's RIL,
 *                IpcProtocol41::IpcTxSetLteAttachProfile), then with cp_ps=1 a detach (01 00 00 -> 00 00 00) before
 *                the attach, as Android re-attaches when the attach APN changes; the CP's NV writes stay in RAM
 *   cp_ps=1      before the data context: the packet service attached (0x0D03, SET, 3 bytes 01 00 00), as the S9's
 *                RIL does (IpcProtocol41::IpcTxPsAttach); on LTE the CP was found detached (GET 0x0D03: 00 00, the
 *                RIL reads byte 0 == 1 as attached) and every activation refused with 0x8005
 *   cp_gq=1      before the data context: the CP asked (GET, no data) for its contexts (0x0D04) and its packet
 *                service state (0x0D03), as the S9's RIL asks (IpcTxGetPdpContext); the answers logged, raw
 *   cp_mds=1     before the data context: the mobile data setting (0x0D1D, SET, 2 bytes: data on 1, roaming 0), as
 *                the S9's RIL sends it (IpcProtocol41::IpcTxSetMobileDataSetting); the CP's NV writes stay in RAM
 *   cp_act=1     the activation request in libsamsung-ipc's layout (103 bytes, 0x13 at byte 2, 1 last); 0: 101 bytes, enable
 *                and cid only (accepted on eir 13 Nov, refused 0x8005 on Play 25 Dec)
 *   cp_if_kb=N   with cp_if=1: at most N KB through pdp_ip0 in a boot, both ways (2048 by default; the owner's mobile plan), then it drops
 *   cp_route=1   with cp_if=1: an IPv4 default route through pdp_ip0 (only when there is none yet: Wi-Fi's wins)
 *   cp_nv=2      the phone's own NV data read at boot from the EFS partition (/nv_data.bin, read-only, never mounted, never written), kept in RAM only; the CP's file requests for it (RFS NV read/write) are answered from that copy and its writes kept there for the run, never written back
 *   cp_rfs=1     with cp_nv=2: the CP's file opens (RFS command 0x11, e.g. CP_OMC_AUDIO_SLSI.bin) answered "not there" (handle -1,
 *                ENOENT) from RAM; nothing is read or opened. Off: they stay unanswered
 *   cp_vss=0     the image's VSS part (the voice processor's) is not copied
 *   cp_rev=N     the board's revision told to the modem (26, this phone's)
 *   cp_ds=N      the dual SIM field told to the modem (0)
 *   cp_wait=N    seconds the started modem is watched before it is put back in reset (20; 25 with the link)
 *   cp_delay=N   seconds after the boot before the modem's driver does anything (30), so that its lines are in the log
 *   cp_warm=1    go on with a CP that an earlier kernel of this power-on started (after a warm restart), reading and writing its memory as before 18 Nov. Off: such a CP is left alone and the modem needs a cold boot (one such run panicked: an SError)
 *
 * WHERE IT MAY RUN. The CP's memory is fixed by the boot chain at 0xF0000000. On a tree whose loader puts XNU itself
 * there this driver must not load anything: it checks that no page of the 146 MB is XNU's and that the kernel is not in
 * it, and does nothing if either fails. The 16.5 line's UEFI lands the payload there (devices/starlte/docs/modem-plan.md,
 * 1.5); its loader moves the payload to 0xD0000000 first and keeps the CP's memory out of XNU's RAM
 * (xnuloader/platforms/starlte.c: payload_home, keep_out), so the check passes there as it does on the ios-27 tree.
 * Built for the 16.5 kernel (xnu-8796) since 17 November 2026; not yet run on a phone under iOS 16.5.
 *
 * THE FILES (drivers/modem/shannon/; one thread, this file's, runs all of them)
 *   hakios.shannon.c          the boot-args, the stages in order, the CP's mailbox messages and the watch loop
 *   hakios.shannon_ctl.c      the registers, the secure monitor's calls, the looks, the power domain, the CP's reset
 *   hakios.shannon_load.c     RADIO's table of contents, the image copied and checked, the NV data put in place
 *   hakios.shannon_boot.c     the boot loader's handshake
 *   hakios.shannon_link.c     the rings: written, sent on, read and handed out by channel; the zero-copy ring
 *   hakios.shannon_fmt.c      control messages (channel 235)       hakios.shannon_rfs.c   file requests (channel 245)
 *   hakios.shannon_data.c     the data stage and its packets       hakios.shannon_pdp.c   pdp_ip0 (cp_if=1)
 *   hakios.shannon_sysctl.c   kern.hakios.cp
 *   hakios.shannon_internal.h what they share; hakios.shannon_hw.h, _sipc.h, _toc.h, _inet.h the codecs (host-tested)
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include "hakios.cell_info.h"
#include "hakios.shannon_internal.h"

uint32_t shannon_data_cid = 1;          /* cp_cid= */
uint32_t shannon_act_layout;            /* cp_act= */
uint32_t shannon_mds;                   /* cp_mds= */
uint32_t shannon_gq;                    /* cp_gq= */
uint32_t shannon_ps;                    /* cp_ps= */
uint32_t shannon_iaa;                   /* cp_iaa= */
uint32_t shannon_vdp;                   /* cp_vdp= */
uint32_t shannon_sms;                   /* cp_sms= (0: the group's bytes are not shown on the console) */

struct shannon_state cp;

/* ---- the CP's messages ---- */

/* false when the CP said it crashed */
static bool
handle_msg(uint16_t v)
{
	if (!(v & SIPC_CTL_VALID)) {
		say("cp: the CP raised its message interrupt with %#x in its word (not a valid message)\n", v);
		return true;
	}
	if (v & SIPC_CTL_COMMAND) {
		switch (v & 0x3f) {
		case SIPC_CMD_INIT_START:
			say("cp: the CP says INIT_START (it runs its main program)\n");
			write_rings();
			send_msg(SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_PIF_INIT_DONE);
			say("cp: told the CP PIF_INIT_DONE\n");
			break;
		case SIPC_CMD_PHONE_START:
			cp.phone_starts++;
			if (!cp.up) {
				/* the link's words as Samsung's kernel sets them when the CP reports itself started */
				ipc_wr32(SIPC_MEM_ACCESS, 0);
				ipc_wr32(SIPC_MEM_MAGIC, 0);
				ipc_wr32(SIPC_MEM_RAW_TX_HEAD, 0);
				ipc_wr32(SIPC_MEM_RAW_TX_TAIL, 0);
				ipc_wr32(SIPC_MEM_RAW_RX_HEAD, 0);
				ipc_wr32(SIPC_MEM_RAW_RX_TAIL, 0);
				ipc_wr32(8, 0);
				ipc_wr32(12, 0);
				ipc_wr32(16, 0);
				ipc_wr32(20, 0);
				ipc_wr32(SIPC_MEM_MAGIC, SIPC_MAGIC_IPC);
				ipc_wr32(SIPC_MEM_ACCESS, 1);
				cp.up = true;
				set_state(3);
				say("cp: the CP says PHONE_START: THE CP IS UP (its state word %#x: state %u, active %u)\n",
				    rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE)), CP_STATE_STATUS(rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE))),
				    CP_STATE_ACTIVE(rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE))));
			} else if (cp.phone_starts < 5 || cp.phone_starts % 20 == 0) {
				say("cp: the CP says PHONE_START again (%u times now)\n", cp.phone_starts);
			}
			cp.phone_start_ms = now_ms();
			if (cp.link && !cp.link_acked) {
				/* it has not taken INIT_END yet (it looks at the message word about every 100 ms): told again, as
				 * Samsung's kernel does on every repeated PHONE_START */
				send_msg(SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_INIT_END);
			}
			if (!cp.link && cp.stage >= 4 && !cp.nv_loaded) {
				if (cp.phone_starts == 1) {
					say("cp: stage 4 REFUSED: the CP has no NV data of its own (zeros): INIT_END is not sent, its protocol "
					    "stack is not started, the run stays at stage 3 (a CP with blank NV goes to its normal state by "
					    "itself with a default identity and no calibration: never near a network)\n");
				}
			} else if (!cp.link && cp.stage >= 4) {
				static const uint8_t lpm[2] = { 0x01, 0x00 };

				cp.link = true;
				set_state(4);
				/* first, so that it is the first thing the CP finds when its stack starts: the radio off. It waits in
				 * the ring; then INIT_END */
				(void)fmt_send(0x01, 0x07, 0x01, lpm, sizeof(lpm));
				send_msg(SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_INIT_END);
				cp.init_end_ms = cp.lpm_sent_ms = now_ms();
				say("cp: \"LOW POWER MODE\" (the radio off) put in the ring for the CP, the first thing it will find; "
				    "then told the CP INIT_END\n");
			}
			break;
		case SIPC_CMD_CRASH_RESET:
		case SIPC_CMD_CRASH_EXIT:
			say("cp: THE CP SAYS IT CRASHED (%s)\n", (v & 0x3f) == SIPC_CMD_CRASH_RESET ? "CRASH_RESET" : "CRASH_EXIT");
			/* its reason, if it left text at the place Samsung's kernel reads one (the IPC memory's 2 KB at 2048 -
			 * the old layout - or 63488): printable text only */
			print_text("text at the IPC memory's 0x800:", cp.ipc + 0x800 + 4, 64);
			print_text("text at the IPC memory's 0xF800:", cp.ipc + 0xf800 + 4, 64);
			return false;
		default:
			say("cp: the CP sent command %#x (not one this driver knows)\n", v & 0x3f);
			break;
		}
	}
	if (cp.up && (v & SIPC_CTL_RAW || !(v & SIPC_CTL_COMMAND))) {
		rings_receive();
	}
	return true;
}

/* the mailbox looked at once: false when the CP crashed */
static bool
poll_once(void)
{
	static uint32_t last_state = 0xffffffffu;
	uint32_t pending = rd(cp.mbox, MBOX_INTSR0) & 0xffff0000u;
	uint32_t state = rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE));
	bool alive = true;

	if (pending != 0) {
		uint16_t msg = (uint16_t)rd(cp.mbox, MBOX_ISSR(WORD_CP_MSG));

		cp.busy_ms = now_ms();

		wr(cp.mbox, MBOX_INTCR0, pending);
		if (pending & (1u << (16 + IRQ_CP_MSG))) {
			alive = handle_msg(msg);
		}
		if (pending & ~(1u << (16 + IRQ_CP_MSG))) {
			say("cp: the CP raised interrupts %#x (2 state, 3 active, 5-7 clock requests, 8 wake lock, 9 radio mode); "
			    "its state word %#x, words 5-7 %#x %#x %#x\n", pending >> 16, state, rd(cp.mbox, MBOX_ISSR(5)),
			    rd(cp.mbox, MBOX_ISSR(6)), rd(cp.mbox, MBOX_ISSR(7)));
		}
	}
	if (state != last_state) {
		say("cp: the CP's state word is now %#x (state %u, active %u)\n", state, CP_STATE_STATUS(state),
		    CP_STATE_ACTIVE(state));
		last_state = state;
	}
	if (cp.up) {
		rings_receive();
	}
	return alive;
}

static uint32_t cp_pre;        /* cp_pre (S-Boot pre-stage) */

static bool
start(void)
{
	uint64_t until;
	uint32_t state = 0;

	/* the mailbox as Samsung's kernel has it before the CP runs: every word 0, then the AP's state */
	wr(cp.mbox, MBOX_INTMR0, 0xffff0000u);          /* its interrupts to the AP: looked at here, never delivered */
	wr(cp.mbox, MBOX_INTCR0, 0xffff0000u);
	wr(cp.mbox, MBOX_INTCR1, 0xffffu);
	for (uint32_t i = 0; i < MBOX_WORDS; i++) {
		wr(cp.mbox, MBOX_ISSR(i), 0);
	}
	wr(cp.mbox, MBOX_ISSR(WORD_AP_STATE), AP_STATE_REV(cp.rev) | AP_STATE_DS(cp.ds) | AP_STATE_PDA_ACTIVE);
	say("cp: the mailbox cleared; the AP's state word %#x (revision %u, dual SIM field %u, PDA active)\n",
	    rd(cp.mbox, MBOX_ISSR(WORD_AP_STATE)), cp.rev, cp.ds);

	say("cp: the IPC memory before the start: magic %#x access %#x\n", ipc_rd32(SIPC_MEM_MAGIC), ipc_rd32(SIPC_MEM_ACCESS));

	say("cp: AP2CP_CFG was %#x: writing 1, the CP's processor may run\n", rd(cp.cfg, 0));
	cp.started = true;
	wr(cp.cfg, 0, 1);
	say("cp: AP2CP_CFG is %#x\n", rd(cp.cfg, 0));

	until = now_ms() + 3000;
	do {
		state = rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE));
		if (CP_STATE_STATUS(state) != 0) {
			break;
		}
		IOSleep(5);
	} while (now_ms() < until);
	if (CP_STATE_STATUS(state) == 0) {
		say("cp: the CP did not report a state in 3 s (its word %#x)\n", state);
		look_pmu("with the CP silent");
		look_mbox("with the CP silent");
		return false;
	}
	say("cp: THE CP'S BOOT LOADER RUNS: its state word %#x (state %u) %llu ms after the start\n", state,
	    CP_STATE_STATUS(state), now_ms() - (until - 3000));

	/* Android's order: only now, with the boot loader running, the old queues' pointers are zeroed and the magic
	 * "BOOT" written (the boot loader clears the memory's first words itself when it starts: a magic written before
	 * the start was gone, and the first question was never taken) */
	say("cp: the IPC memory with the boot loader running: magic %#x access %#x, queue words %#x %#x %#x %#x\n",
	    ipc_rd32(SIPC_MEM_MAGIC), ipc_rd32(SIPC_MEM_ACCESS), ipc_rd32(SIPC_MEM_RAW_TX_HEAD), ipc_rd32(SIPC_MEM_RAW_TX_TAIL),
	    ipc_rd32(SIPC_MEM_RAW_RX_HEAD), ipc_rd32(SIPC_MEM_RAW_RX_TAIL));
	for (uint32_t off = 8; off <= SIPC_MEM_RAW_RX_TAIL; off += 4) {
		ipc_wr32(off, 0);
	}
	ipc_wr32(SIPC_MEM_MAGIC, SIPC_MAGIC_BOOT);
	__builtin_arm_dsb(0xf);
	if (ipc_rd32(SIPC_MEM_MAGIC) != SIPC_MAGIC_BOOT) {
		say("cp: the IPC memory's magic reads back %#x, not \"BOOT\"\n", ipc_rd32(SIPC_MEM_MAGIC));
		return false;
	}
	/* and the AP's "boot confirm": its own state field 1 in its state word. The boot loader takes no question
	 * before it (seen: without it the first question lay in the queue untouched for 5 s) */
	wr(cp.mbox, MBOX_ISSR(WORD_AP_STATE), rd(cp.mbox, MBOX_ISSR(WORD_AP_STATE)) | AP_STATE_STATUS(1));
	say("cp: the magic \"BOOT\" written, the AP's state word now %#x (its state field 1: boot confirmed)\n",
	    rd(cp.mbox, MBOX_ISSR(WORD_AP_STATE)));
	if (!boot_ask(0x0000900d, 0x0000a00d) || !boot_ask(0x00009f00, 0x0000af00)) {
		return false;
	}
	say("cp: the boot loader's handshake is complete; waiting for the CP's main program\n");

	until = now_ms() + 15000;
	while (!cp.up && now_ms() < until) {
		if (!poll_once()) {
			return false;
		}
		IOSleep(1);
	}
	if (!cp.up) {
		say("cp: the CP's main program did not report itself in 15 s\n");
		look_pmu("with no PHONE_START");
		look_mbox("with no PHONE_START");
		return false;
	}
	return true;
}

static void
print_state(void)
{
	say("cp: state %u; frames from the CP by ring:", cp.state);
	for (uint32_t i = 0; i < NRINGS; i++) {
		say(" %s %u", ring_cfgs[i].name, cp.frames[i]);
	}
	say("; control messages %u, file requests %u (%u answered: %u NV writes kept in RAM, %u NV reads; %u frames of other "
	    "data dropped unread), PHONE_START %u times, last phone state %d\n", cp.fmt_messages, cp.rfs_requests,
	    cp.rfs_answered, cp.nv_writes_kept, cp.nv_reads_answered, cp.dropped[3], cp.phone_starts, cp.phone_state);
	if (cp.mbox != 0) {
		look_mbox("now");
		look_pmu("now");
	}
}

static void
cp_thread(__unused void *arg, __unused wait_result_t result)
{
	uint64_t until, asked = 0, kick = 0;
	const char *why = NULL, *why5 = NULL;
	bool alive = true;

	thread_set_thread_name(current_thread(), "hakios.shannon");
	/* not at once: the boot's own flood of lines would push these out of the log before the USB console has it */
	IOSleep(cp.delay_s * 1000);
	say("cp: stage %u asked for (1 a look, 2 load and check, 3 start, 4 the link, 5 the network)%s\n", cp.stage,
	    cp.nv_file == 2 ? ", with EFS's nv_data.bin (RAM copy)" : cp.nv_file ? ", with the builder's nv_data.bin" :
	    ", no non-volatile data (zeros)");

	if (!memory_is_free()) {
		set_state(101);
		return;
	}
	cp.pmu = ml_io_map(CP_PMU_PA, CP_PMU_BYTES);
	cp.mbox = ml_io_map(CP_MBOX_PA, 0x1000);
	cp.cfg = ml_io_map(CP_CFG_PA, 0x1000);
	cp.gicd = ml_io_map(CP_GICD_PA + 0x1000, 0x1000);       /* the page of the "set pending" words */
	cp.mem = hakios_physmap_wc(CP_MEM_PA, CP_MEM_BYTES);
	if (cp.pmu == 0 || cp.mbox == 0 || cp.cfg == 0 || cp.mem == 0) {
		say("cp: a mapping failed (PMU %d, mailbox %d, AP2CP_CFG %d, the CP's memory %d)\n", cp.pmu != 0, cp.mbox != 0,
		    cp.cfg != 0, cp.mem != 0);
		set_state(101);
		return;
	}
	cp.ipc = (uint8_t *)cp.mem + CP_IPC_OFFSET;

	look_pmu("as found");
	look_mbox("as found");
	/*
	 * A cold boot (S-Boot) leaves the CP's power domain never started (RESET_SEQUENCER_STATUS 0). Started already means
	 * an earlier kernel of this power-on ran the CP and the SoC was not reset since: the XNU fork's warm restart
	 * (sweetwarm=). That kernel's image check had the secure world take the CP's memory: after a warm restart on the
	 * phone (18 Nov) the memory read as zeros where a cold boot finds the loader's image, and this run panicked with
	 * an SError (delivered at an interrupt unmask, so the access is not named) while it loaded the CP. Until the way
	 * back (Samsung's daemon's mode 2 "re-init" after a reset assert and release, not run here) is tried on purpose with
	 * cp_warm=1, the CP is left alone: no memory read, no secure call.
	 */
	{
		uint32_t seq = rd(cp.pmu, PMU_RESET_SEQ_STAT) & 7, warm = 0;

		/* cp_pre (S-Boot pre-stage): 1 = the image was loaded and accepted before the UEFI; 2.. = it failed there */
		(void)PE_parse_boot_argn("cp_pre", &cp_pre, sizeof(cp_pre));
		if (cp_pre >= 2) {
			say("cp: cp_pre=%u: the S-Boot pre-stage did not get the image accepted (its log is in the pmsg ring): "
			    "the CP is left alone\n", cp_pre);
			set_state(102);
			return;
		}
		if (cp_pre == 1) {
			say("cp: cp_pre=1: the S-Boot pre-stage loaded the image and the secure world ACCEPTED it before the UEFI "
			    "(RESET_SEQUENCER_STATUS %u); the CP's memory is the secure world's now and is not read\n", seq);
		}
		if (cp_pre != 1 && seq != 0 && (!PE_parse_boot_argn("cp_warm", &warm, sizeof(warm)) || warm == 0)) {
			say("cp: the CP's power domain was started by an earlier kernel without a reset of the SoC "
			    "(RESET_SEQUENCER_STATUS %u: a warm restart): its memory is the secure world's since that run's check, "
			    "and touching it ended a run in an SError; the CP is left alone (a cold boot brings the modem; "
			    "cp_warm=1 goes on anyway)\n", seq);
			set_state(101);
			return;
		}
	}
	if (cp_pre != 1) {
		look_mem();
	}
	if (!read_toc()) {
		set_state(101);
		return;
	}
	set_state(1);
	if (cp.stage < 2) {
		say("cp: stage 1 done: looked, nothing changed\n");
		return;
	}

	if (!(cp_pre == 1 ? load_pre_checked() : load_and_check())) {
		set_state(102);
		look_pmu("after the failed load");
		return;
	}
	set_state(2);
	look_pmu("after the check");
	if (cp.stage < 3) {
		say("cp: stage 2 done: the image is loaded and accepted, the CP is not started\n");
		return;
	}

	if (!start()) {
		set_state(103);
		cp_stop("the start did not complete");
		return;
	}

	/* watching: everything the CP says, until the time is up or we are told to stop */
	until = now_ms() + (uint64_t)cp.wait_s * 1000;
	while (alive) {
		int go = cp_go;

		alive = poll_once();
		if (cp.stop && (!cp.normal_asked || cp.back_asked)) {
			why = "it was not in low power mode, or reported a registration state";
			break;
		}
		if (cp.link && !cp.link_acked && now_ms() - cp.init_end_ms > 150 && now_ms() - cp.phone_start_ms > 350) {
			cp.link_acked = true;
			cp.lpm_sent_ms = now_ms();
			say("cp: the CP has stopped repeating PHONE_START %llu ms after INIT_END: it took it, the link is up\n",
			    now_ms() - cp.init_end_ms);
		}
		if (cp.link && !cp.link_acked && now_ms() - cp.init_end_ms > 4000) {
			say("cp: the CP still repeats PHONE_START 4 s after INIT_END: it is stopped now\n");
			why = "it did not take INIT_END";
			break;
		}
		if (cp.link_acked && now_ms() >= kick && ipc_rd16(cp.ul[1].rp) != ipc_rd16(cp.ul[1].wp)) {
			/* what we sent is still in the ring: the CP is told again that there is data (it may not have been
			 * listening yet when it was first told) */
			send_msg(SIPC_CTL_VALID | SIPC_CTL_RAW);
			kick = now_ms() + 200;
		}
		if (cp.link_acked && cp.phone_state != 1 && !cp.normal_asked && now_ms() - cp.lpm_sent_ms > 5000) {
			say("cp: no \"low power mode\" from the CP 5 s after it was asked (its last phone state: %d): it is stopped now\n",
			    cp.phone_state);
			why = "it did not confirm low power mode";
			break;
		}
		if (cp.stage >= 5 && cp.link_acked && cp.phone_state == 1 && !cp.normal_asked && cp.version_answered) {
			/* stage 5, step 1: the SIM's status, read in low power mode */
			uint64_t waited = now_ms() - cp.lpm_sent_ms;

			if ((cp.sim_status == 0x82 || cp.sim_status == 0x83) && now_ms() - cp.sim_ms > 2000) {
				say("cp: STAGE 5: the SIM is ready (status %#x) and the CP is in low power mode: asking for NORMAL mode "
				    "(the radio on; the phone will register on its network)\n", cp.sim_status);
				attach_profile_early();         /* cp_iaa=2 */
				cp.normal_asked = true;
				cp.normal_ms = now_ms();
				until = cp.normal_ms + 100000;          /* 100 s to register, at most */
				ask_phone_state(2);
			} else if (cp.sim_status >= 1 && cp.sim_status <= 8 && now_ms() - cp.sim_ms > 3000) {
				say("cp: STAGE 5: the SIM is locked (status %#x: it wants a PIN or PUK). NO attempt is made. Staying in low "
				    "power mode and stopping\n", cp.sim_status);
				why5 = "the SIM is locked";
				break;
			} else if (waited > 20000) {
				say("cp: STAGE 5: no SIM ready 20 s after the link came up (its last status %#x; 0x80 no card, 0x81 card "
				    "error, 0 initialising): normal mode is NOT asked for\n", cp.sim_status);
				why5 = "no SIM ready";
				break;
			}
		}
		if (cp.normal_asked && !cp.back_asked) {
			/* stage 5, steps 2 and 3: registered for two minutes, or not in time, then low power again */
			const char *back = NULL;

			if (cp.registered_ms != 0 && now_ms() - cp.registered_ms > 120000 && !cp.if_on) {
				back = "registered for two minutes";
			} else if (cp.registered_ms == 0 && now_ms() - cp.normal_ms > 90000) {
				back = "NOT registered 90 s after normal mode was asked for";
				why5 = "not registered in time";
			} else if (cp.registered_ms != 0 && cp.reg_state != 2 && cp.reg_state != 6 &&
			    now_ms() - cp.registered_ms > 5000 && (!cp.if_on || now_ms() - cp.lost_ms > 600000)) {
				/* (cp_if=1, the everyday mode: the CP looks for its network again by itself; given 10 minutes) */
				back = "the registration was lost";
				why5 = "registration lost";
			} else if (cp.stop || go == 2) {
				back = "asked to stop";
			}
			if (back == NULL && cp.stage >= 6 && cp.apn[0] != 0 && cp.registered_ms != 0) {
				back = data_stage();
			}
			if (back != NULL) {
				say("cp: STAGE 5: %s (last registration state %d, %u changes, %u signal reports): asking for LOW POWER MODE\n",
				    back, cp.reg_state, cp.reg_changes, cp.signals);
				cp.back_asked = true;
				cp.back_ms = now_ms();
				cp.phone_state = -1;
				cp.stop = false;
				until = cp.back_ms + 12000;
				ask_phone_state(1);
			} else {
				until = now_ms() + 30000;       /* the stage's own clocks decide */
			}
		}
		if (cp.back_asked && cp.phone_state == 1 && now_ms() - cp.back_ms > 1500) {
			say("cp: STAGE 5: the CP is in low power mode again %llu ms after it was asked\n", now_ms() - cp.back_ms);
			break;
		}
		if (go != 0) {
			cp_go = 0;
			if (go == 1) {
				print_state();
			} else if (go == 2 && !cp.normal_asked) {
				break;                          /* (in normal mode: low power is asked for first, above) */
			} else if (go == 3 && cp.link) {
				ask_version();
			}
		}
		if (cp.link_acked && cp.phone_state == 1 && asked == 0) {
			asked = now_ms() + 2000;        /* only once it has said it is in low power mode */
		}
		if (asked > 1 && now_ms() >= asked) {
			asked = 1;
			ask_version();
		}
		if (cp.sim_probe != 0 && !cp.sim_asked && cp.version_answered && cp.phone_state == 1 && !cp.normal_asked &&
		    cp.sim_status == 0x83 && now_ms() - cp.sim_ms > 2000) {
			/* (only once the SIM says "all its files are ready", 0x83: asked 2 s after "ready", 0x82, the read was
			 * refused with result 0x8001)
			 * Samsung IPC's SIM group (0x05), number 5 "get": the command (0xB0: read), the file (0x6FAD, low byte
			 * first), three parameters (offset 0, 0, 4 bytes): the public numbering's layout for older modems */
			static const uint8_t read_ad[6] = { 0xb0, 0xad, 0x6f, 0x00, 0x00, 0x04 };

			cp.sim_asked = true;
			say("cp: one SIM file read asked (EF_AD, 4 bytes, no identity in it)\n");
			(void)fmt_send(0x05, 0x05, 0x02, read_ad, sizeof(read_ad));
		}
		if (cp.version_answered && !cp.bands_asked && cp.phone_state == 1) {
			cp.bands_asked = true;
			ask_bands();
		}
		fmt_queue_drain();              /* the USB console's "cp" message, if one waits */
		if (now_ms() >= until) {
			break;
		}
		if (cp.if_on && cp.data_step == 3 && pdp.ifp != NULL && cp.normal_asked && !cp.back_asked) {
			/* the everyday steady state (cp_if=1, the context up): every 1 ms while anything moves, every 10 ms after
			 * 0.3 s of quiet, every 50 ms after 5 s (the mailbox is polled: its interrupts stay masked) */
			uint64_t quiet;

			if (pdp.head != pdp.tail) {
				cp.busy_ms = now_ms();
			}
			quiet = now_ms() - cp.busy_ms;
			IOSleep(quiet > 5000 ? 50 : quiet > 300 ? 10 : 1);
		} else {
			IOSleep(1);
		}
	}
	if (cp.normal_asked) {
		say("cp: STAGE 5 SUMMARY: normal mode asked; registered: %s; last registration state %d; %u changes of it; %u "
		    "signal reports; low power again: %s; NV writes the CP asked for and that were dropped: %u\n",
		    cp.registered_ms != 0 ? "YES" : "no", cp.reg_state, cp.reg_changes, cp.signals,
		    cp.back_asked && cp.phone_state == 1 ? "confirmed" : "NOT confirmed", cp.writes_dropped);
	}
	if (cp.data_step != 0) {
		say("cp: STAGE 6 SUMMARY: the data stage got to step %u (1 defined, 2 activation asked, 3 active, 4 deactivation "
		    "asked, 5 over); %u status notes, %u address configurations, %u packets of %u bytes from the CP on the data "
		    "channels\n", cp.data_step, cp.data_notes, cp.data_configs, cp.data_packets,
		    cp.data_bytes);
	}
	if (cp.stage >= 7 && cp.data_step != 0) {
		say("cp: STAGE 7 SUMMARY: up %u packets of %u bytes; down %u packets of %u bytes: echo %s (%llu ms), DNS %s (%llu ms, "
		    "response code %u, %u answers), not ours %u, IPv6 %u, MALFORMED %u; the zero-copy ring's next slot to offer %u, to "
		    "take %u\n", cp.data_up, cp.data_up_bytes, cp.data_packets, cp.data_bytes, cp.ping_ms != 0 ? "ANSWERED" :
		    "not answered", cp.ping_ms, cp.dns_ms != 0 ? "ANSWERED" : "not answered", cp.dns_ms, cp.dns_rcode,
		    cp.dns_answers, cp.data_other, cp.data_v6, cp.data_bad, cp.zc_alloc, cp.zc_pre);
	}
	bzero(cp.ip4, sizeof(cp.ip4));
	bzero(cp.dns4, sizeof(cp.dns4));
	cp.have4 = false;
	print_state();
	cp_stop(!alive ? "it crashed" : why != NULL ? why : why5 != NULL ? why5 : "the watch is over, or asked to");
	set_state(alive && why == NULL ? 200 : 104);
}

/* loader_return(): the CP in reset before the phone is handed back, if this run started it */
void hakios_shannon_quiesce(void);
void
hakios_shannon_quiesce(void)
{
	if (cp.started) {
		cp_go = 2;
		for (uint32_t i = 0; i < 500 && cp.started; i++) {
			IOSleep(10);
		}
	}
}

void hakios_shannon_init(void);
void
hakios_shannon_init(void)
{
	thread_t thread;
	uint32_t n = 0;

	if (!PE_parse_boot_argn("cp", &n, sizeof(n)) || n == 0) {
		return;
	}
	cp.stage = n > 7 ? 7 : n;
	cp.rev = 26;
	cp.wait_s = cp.stage >= 4 ? 25 : 20;
	cp.delay_s = 30;
	cp.phone_state = cp.sim_status = cp.reg_state = -1;
	cp.tech = cp.bars = -1;
	PE_parse_boot_argn("cp_rfs", &cp.rfs_open, sizeof(cp.rfs_open));
	cp.vss_on = 1;
	PE_parse_boot_argn("cp_nv", &cp.nv_file, sizeof(cp.nv_file));
	PE_parse_boot_argn("cp_if", &cp.if_on, sizeof(cp.if_on));
	PE_parse_boot_argn("cp_route", &cp.route_on, sizeof(cp.route_on));
	cp.if_kb = 2048;
	PE_parse_boot_argn("cp_if_kb", &cp.if_kb, sizeof(cp.if_kb));
	if (!PE_parse_boot_argn("cp_cid", &shannon_data_cid, sizeof(shannon_data_cid)) || shannon_data_cid < 1 ||
	    shannon_data_cid > 8) {
		shannon_data_cid = 1;
	}
	pdp.context = DATA_CID;
	PE_parse_boot_argn("cp_act", &shannon_act_layout, sizeof(shannon_act_layout));
	PE_parse_boot_argn("cp_mds", &shannon_mds, sizeof(shannon_mds));
	PE_parse_boot_argn("cp_gq", &shannon_gq, sizeof(shannon_gq));
	PE_parse_boot_argn("cp_ps", &shannon_ps, sizeof(shannon_ps));
	PE_parse_boot_argn("cp_iaa", &shannon_iaa, sizeof(shannon_iaa));
	PE_parse_boot_argn("cp_vdp", &shannon_vdp, sizeof(shannon_vdp));
	PE_parse_boot_argn("cp_sms", &shannon_sms, sizeof(shannon_sms));
	pdp.budget_kb = cp.if_kb;
	hakios_cell_info_from(cell_view);
	PE_parse_boot_argn("cp_vss", &cp.vss_on, sizeof(cp.vss_on));
	PE_parse_boot_argn("cp_rev", &cp.rev, sizeof(cp.rev));
	PE_parse_boot_argn("cp_ds", &cp.ds, sizeof(cp.ds));
	PE_parse_boot_argn("cp_wait", &cp.wait_s, sizeof(cp.wait_s));
	PE_parse_boot_argn("cp_delay", &cp.delay_s, sizeof(cp.delay_s));
	PE_parse_boot_argn("cp_sim", &cp.sim_probe, sizeof(cp.sim_probe));
	if (PE_parse_boot_argn("cp_apn", cp.apn, sizeof(cp.apn))) {
		cp.apn[sizeof(cp.apn) - 1] = 0;
		if (!shannon_apn_valid(cp.apn)) {
			cp.apn[0] = 0;                  /* not a name: no stage 6 */
		}
	}
	cp.data_result = -1;
	{
		char text[20] = "";
		bool given = PE_parse_boot_argn("cp_ping", text, sizeof(text));

		/* A.B.C.D, four numbers of at most 255 */
		cp.ping_given = shannon_ipv4_parse(text, sizeof(text), given, cp.ping4) && shannon_ipv4_host(cp.ping4);
	}
	cp.dns_id = (uint16_t)(mach_absolute_time() >> 4);
	cp.dns_port = (uint16_t)(0xc000u | (mach_absolute_time() & 0x3fffu));
	if (cp.delay_s > 600) {
		cp.delay_s = 600;
	}
	if (cp.wait_s > 600) {
		cp.wait_s = 600;
	}
	if (kernel_thread_start(cp_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		say("cp: no thread\n");
	}
}
