// SPDX-License-Identifier: MIT-0
/*
 * What is asked of the Pixel 10's modem driver, whole, on the made-up phone of phone.c with the made-up modem of modem.c: every
 * step, every refusal, a crash, its files, the telephony, the GPS chip's firmware. Each run is a process of its own, as each is
 * a start of the kernel. After every run the same is looked at: that nothing was touched that is not the driver's, that the
 * phone's own files and fields are as they were, and that nothing of them is in the log.
 */
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "phone.h"
#include "hakios.cell_info.h"
#include "hakios.s5400_internal.h"

void view_now(struct cell_view *v);

static uint32_t *totals;                        /* shared with the runs: checks, failed */

/* n bytes of a secret, as text or as hexadecimal digits, somewhere in the log */
static bool
leaks(const uint8_t *secret, uint32_t n)
{
	char hex[32], word[32], back[32];

	for (uint32_t i = 0; i + 4 <= n; i++) {
		const uint8_t *p = secret + i;
		uint8_t any = p[0] | p[1] | p[2] | p[3];

		(snprintf)(hex, sizeof(hex), "%02x%02x%02x%02x", p[0], p[1], p[2], p[3]);
		(snprintf)(word, sizeof(word), "%02x %02x %02x", p[0], p[1], p[2]);
		(snprintf)(back, sizeof(back), "%x", le32(p));
		if (any != 0 && (memmem(logged, strlen(logged), p, 4) != NULL || strcasestr(logged, hex) != NULL || strcasestr(logged, word) != NULL ||
		    strcasestr(logged, back) != NULL)) {
			return true;
		}
	}
	return false;
}

static void
always(const char *name)
{
	char path[64];
	FILE *f;

	CHECK(wrongs == 0, name);
	CHECK(!leaks(tree_id[0], 15) && !leaks(tree_id[1], 15) && !leaks(tree_signature, 64), "a field of the phone's own in the log");
	CHECK(!leaks(file_nv[0] + 4096, 8) && !leaks(file_nv[1] + 4096, 8), "a file of the phone's own in the log");
	CHECK(!said("5550100") && !said("program.example"), "what a program says in the log");
	CHECK(program_has_node() == (strstr(set.args, "s5400=8") != NULL && strstr(set.args, "s5400_user=1") != NULL && !set.not_phone), "/dev/scion-modem, only when asked for");
	CHECK(!said("made-up-0") && !said("another-7") && !said("192.0.2") && !said("198.51"), "the card's number, or an address, in the log");
	for (uint32_t i = 0; i < 2 && !set.open_efs && s5400.files.nv[i] != NULL && !set.no_nv; i++) {
		CHECK(memcmp(s5400.files.nv[i], file_nv[i], sizeof(file_nv[i])) == 0, "the copy of the phone's own file changed");
	}
	(snprintf)(path, sizeof(path), "log-%s", name);
	f = fopen(path, "w");
	fputs(logged, f);
	fclose(f);
}

static bool
is_off(void)
{
	return !link_up && !level(LGA_GPIO_HSIOS, 6) && !level(LGA_GPIO_HSIOS, 2) && !level(LGA_GPIO_HSIOS, 7) && !level(LGA_GPIO_HSIOS, 5) &&
	       !level(LGA_GPIO_LSIOS, 38);
}

static bool
block_wiped(void)
{
	return !s5400_given(shared + 0x82c, S5400_HANDOVER_SIZE);
}

/* a run whose failed checks are in the totals. Not 1: a sanitizer that ends a run says 1, and that is in no total */
#define COUNTED 7

/* one run in a process of its own; `look` is what is asked of it at its end */
static void
run(struct setting s, void (*look)(bool ended))
{
	fflush(stdout);
	if (fork() == 0) {
		bool ended;

		set = s;
		phone_make();
		ended = phone_runs();
		look(ended);
		if (failed != 0 || getenv("S5400_LOG") != NULL) {
			printf("---- %s\n%s", s.name, logged);
		}
		always(s.name);
		totals[0] += checks;
		totals[1] += failed;
		fflush(stdout);
		_exit(failed != 0 ? COUNTED : 0);
	}
	int status;

	(void)wait(&status);
	if (!WIFEXITED(status) || (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != COUNTED)) {
		printf("%s: the run itself broke\n", s.name);
		totals[1]++;
	} else if (WEXITSTATUS(status) != 0) {
		printf("%s: failed\n", s.name);
	}
}

/* ---- nothing with power ---- */

static void
untouched(void)
{
	CHECK(drives == 0 && powers == 0 && link_ups == 0 && seen.starts == 0, "a line, a power or the link touched");
}

static void
looks(bool ended)
{
	CHECK(ended && reads_of_storage == 0, "step 1 reads no storage");
	untouched();
	CHECK(said("HSIO_S") && said("PHONE_ACTIVE"), "step 1 says what it sees");
}

static void
does_nothing(bool ended)
{
	CHECK(ended && reads_of_storage == 0, "it ends, without the storage");
	untouched();
}

static void
reads(bool ended)
{
	CHECK(ended && reads_of_storage != 0 && said("is over at step 2: nothing"), "step 2 reads and is over");
	CHECK(said("right.bin") && said("platform 5"), "the row and the board");
	untouched();
}

static void
no_leave(bool ended)
{
	CHECK(ended && said("not without s5400_power=1"), "it says why it stops");
	untouched();
}

static void
refused(bool ended)
{
	CHECK(ended && !said("is over at step 2: nothing") && said("is over at step"), "it says that something is missing");
	untouched();
}

/* ---- the start ---- */

static void
has_rom(bool ended)
{
	CHECK(ended && seen.starts == 1 && link_ups == 1 && seen.downloads == 0 && is_off(), "power, its ROM's link, and off");
	CHECK(said("the link is up") && le32(bootinfo + 0x10) == 0, "no code given to it");
	CHECK(seen.block_right && block_wiped(), "the block handed over unchanged, and wiped");
	CHECK(s5400_ring(S5400_BELL_MESSAGE) != NULL, "no doorbell without a link");
}

static void
has_boot(bool ended)
{
	CHECK(ended && seen.starts == 1 && link_ups == 2 && seen.downloads == 0 && is_off(), "its boot loader runs, the link twice, and off");
	CHECK(said("its boot stage is 3fff") && said("its boot stage is ffff"), "both pieces");
}

static void
has_all(bool ended)
{
	CHECK(ended && seen.starts == 1 && seen.downloads == 1 && seen.image_right && seen.onlines == 1 && is_off(), "online, and off");
	CHECK(said("READY FOR MESSAGES") && block_wiped(), "it says so");
}

static void
stops(bool ended)
{
	CHECK(ended && seen.onlines == 0 && (seen.starts == 0 || is_off()) && block_wiped(), "it gives up, and nothing has power");
	CHECK(times_said("THE MODEM IS GONE") == 4, "after four tries");
}

/* ---- kept ---- */

static void
serves(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(!ended && seen.onlines == 1 && seen.block_right && link_up, "it stays online");
	CHECK(seen.nv_read_right && seen.nv_written && seen.protected_refused && seen.protected_written, "its NV files read and written");
	CHECK(seen.other_file && seen.stranger_refused, "a file of its own, and none of Android's");
	CHECK(seen.radio_off_asked && !seen.radio_on_asked && !seen.radio_on, "the radio off");
	CHECK(seen.oem > 5 && seen.gps_loads == 0, "what nobody here knows is taken from its queue; the GPS chip left alone");
	CHECK(v.phone == 1, "and not taken for telephony");
	CHECK(said("for nobody here"), "counted once a minute");
}

static void
comes_back(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(ended && seen.onlines == 4 && seen.starts == 4 && is_off() && block_wiped(), "three times again, then off");
	CHECK(memcmp(seen.nv_start[0], "written by it", 13) == 0 && memcmp(seen.nv_start[1], "written by it", 13) == 0,
	    "after a crash it has the files as it left them");
	CHECK(seen.image_right && link_ups == link_downs, "the whole image again");
	CHECK(v.state >= 100 && !v.data && !interface_up, "user space is told");
}

static void
silent_radio(bool ended)
{
	CHECK(!ended && !seen.radio_on_asked && !seen.radio_on && !seen.context_asked && seen.gps_loads == 1, "step 8 without its leave is step 7");
}

static void
telephone(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(!ended && seen.radio_on && seen.channel == 0xf5 && !seen.context_asked && !seen.attach_asked, "the radio, and no data without a name for it");
	CHECK(v.stage == 8 && v.state == 8 && v.reg == 2 && v.tech == 14 && v.dbm == -97 && strcmp(v.oper, "00101") == 0 && v.sim == 0x82 && v.phone == 2 &&
	    !v.data && v.bars == -1, "what user space sees");
	CHECK(said("SIM ready") && said("at home") && said("g5400-test-1"), "and the log");
}

static void
other_sim(bool ended)
{
	CHECK(!ended && seen.channel == 0xf6 && seen.radio_on, "the second half's channel");
}

static void
data(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(!ended && seen.attach_asked && seen.context_asked && strcmp(seen.apn, "made.up.example") == 0, "the context asked for by its name");
	CHECK(interface_up && memcmp(interface_address, (const uint8_t[]){ 192, 0, 2, 7 }, 4) == 0 && v.data && v.address && v.dns4[3] == 1 && v.dns4b[3] == 2,
	    "its address on the interface");
	CHECK(v.budget == 64 * 1024, "the owner's budget");
	CHECK(seen.up_packets == 1 && seen.up_right, "a packet up");
	CHECK(came_count == 1 && came_length == 28 && came[27] == 72 && came[0] == 0x45, "and one down");
}

static void
another_address(bool ended)
{
	CHECK(!ended && interface_up && interface_address[3] == 8, "a context that ends takes its address with it");
}

static void
packet_wakes(bool ended)
{
	CHECK(!ended && link_ups > 3 && seen.up_packets == 1 && seen.up_right && came_count == 1, "a packet wakes the link, and is told of");
}

static void
no_card(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(!ended && v.sim == (set.card == 1 ? 0x80 : 1) && !seen.context_asked && !v.data, "no card, or one that wants its PIN: no data");
}

static void
gps(bool ended)
{
	CHECK(!ended && seen.gps_runs && seen.gps_loads == !set.gps_runs && said("THE GPS CHIP RUNS"), "the phone's own firmware in the GPS chip");
}

static void
gps_no(bool ended)
{
	CHECK(!ended && !seen.gps_runs && said("the GPS chip has no firmware") && seen.onlines == 1, "refused: said, and the modem goes on");
}

static void
sleeps(bool ended)
{
	CHECK(!ended && seen.onlines == 1 && link_ups > 10 && link_downs > 10 && seen.slept > 10, "the link goes and comes back");
	CHECK(seen.oem > 5 && seen.nv_written && !said("GONE"), "and nothing is lost");
}

static void
stays_up(bool ended)
{
	CHECK(!ended && link_ups == 2 && seen.onlines == 1, "without its leave the link stays");
}

/* ---- a program has the telephone ---- */

static void
programs(bool ended)
{
	struct cell_view v;

	view_now(&v);
	CHECK(!ended && program.marks[1] == 1 && program.marks[0] == (set.program_at < 3200) && program.refused && program.waits > 1000, "a program that waits, asks and is woken");
	CHECK(program.radio_error == 0 && seen.programs_radio == 1 && seen.radio_on && seen.others == 0, "the radio is on because it said so: the driver asks nothing itself");
	CHECK(seen.dialled == 1 && program.rings == 1, "a call dialled, and heard of");
	CHECK(v.stage == 8 && v.reg == 2 && v.tech == 14 && v.dbm == -97 && strcmp(v.oper, "00101") == 0 && v.sim == 0x82 && v.phone == 2, "the state, followed");
	CHECK(strcmp(seen.apn, "program.example") == 0 && !seen.attach_asked && interface_up && v.data && v.address && v.dns4[3] == 1, "its context is pdp_ip0's");
}

static void
program_no_leave(bool ended)
{
	CHECK(!ended && program.radio_error == EPERM && !seen.radio_on && !seen.radio_on_asked && seen.radio_off_asked, "no radio for a program either");
}

static void
program_none(bool ended)
{
	CHECK(!ended && !seen.radio_on_asked && seen.others == 0 && seen.oem != 0, "with nobody there the radio stays as it is");
}

static void
program_crash(bool ended)
{
	CHECK(ended && seen.onlines == 4 && program.marks[1] == 4 && program.marks[0] == 5 && program.no_modem_said && !program.here, "told of every start and every end");
	CHECK(seen.programs_radio == 4 && !interface_up, "and it began anew each time");
}

static void
program_late(bool ended)
{
	CHECK(!ended && program.marks[1] == 1 && program.marks[0] == 0 && program.heard > 100 && program.rings == 1, "one that did not read begins anew");
	CHECK(said("were not read in time"), "and that is said");
}

static void
survives(__unused bool ended)
{
	CHECK(seen.onlines >= 1, "whatever it writes, the driver goes on or gives up");
}

int
main(void)
{
	static const uint8_t packet[28] = { 0x45, [27] = 27 };

	totals = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
#define RUN(called, line, look, ...) run((struct setting){ .name = called, .args = line, __VA_ARGS__ }, look)
	RUN("look", "s5400=1 s5400_power=1", looks);
	RUN("nothing", "s5400=0 s5400_power=1", does_nothing);
	RUN("no-step", "s5400=9 s5400_power=1", does_nothing);
	RUN("qemu", "s5400=8 s5400_power=1 s5400_radio=1", does_nothing, .not_phone = true);
	RUN("files", "s5400=2 s5400_power=1", reads);
	RUN("no-leave", "s5400=8 s5400_radio=1", no_leave);
	RUN("leave-0", "s5400=8 s5400_power=0 s5400_radio=1", no_leave);
#define ALL "s5400=8 s5400_power=1 s5400_radio=1"
	RUN("no-id", ALL, refused, .no_id = true);
	RUN("no-id2", ALL, refused, .no_id2 = true);
	RUN("zero-id", ALL, refused, .zero_id = true);
	RUN("no-signature", ALL, refused, .no_signature = true);
	RUN("no-hwid", ALL, refused, .no_hwid = true);
	RUN("bad-row", ALL, refused, .bad_row = true);
	RUN("open-efs", ALL, refused, .open_efs = true);
	RUN("no-nv", ALL, refused, .no_nv = true);
	RUN("no-storage", ALL, refused, .no_storage = true);
	RUN("memory-used", ALL, refused, .memory_used = true);
	RUN("no-vendor", ALL, refused, .no_vendor = true);
	RUN("no-kepler", ALL, refused, .no_kepler = true);
	RUN("rom", "s5400=3 s5400_power=1", has_rom);
	RUN("boot", "s5400=4 s5400_power=1", has_boot);
	RUN("load", "s5400=5 s5400_power=1", has_all);
	RUN("load-hwid", "s5400=5 s5400_power=1 s5400_hwid=0x0005030600010002010a00070000abcd", has_all, .no_hwid = true);
	RUN("load-no-vendor", "s5400=5 s5400_power=1", has_all, .no_vendor = true);
	RUN("no-msi", "s5400=6 s5400_power=1", stops, .no_msi = true);
	RUN("other-chip", "s5400=6 s5400_power=1", stops, .other_chip = true);
	RUN("smmu", "s5400=6 s5400_power=1", stops, .smmu = true);
	RUN("bell-dead", "s5400=6 s5400_power=1", stops, .bell_dead = true);
	RUN("deaf-rom", "s5400=6 s5400_power=1", stops, .deaf_rom = true);
	RUN("no-wake", "s5400=6 s5400_power=1", stops, .no_wake = true);
	RUN("refuses", "s5400=6 s5400_power=1", stops, .refuses = true);
	RUN("never-ready", "s5400=6 s5400_power=1", stops, .never_ready = true);
	RUN("no-capability", "s5400=6 s5400_power=1", stops, .no_capability = true);
	RUN("serve", "s5400=6 s5400_power=1 s5400_radio=1", serves);
	RUN("serve-other", "s5400=6 s5400_power=1 s5400_radio=1", serves, .other_owner = true);
	RUN("crash-line", ALL " s5400_apn=made.up.example", comes_back, .crash_at = 3000, .crash_every = 1000);
	RUN("crash-word", "s5400=6 s5400_power=1", comes_back, .crash_at = 3000, .crash_by = 1);
	RUN("silent", "s5400=8 s5400_power=1 s5400_apn=made.up.example", silent_radio, .ms = 30000);
	RUN("telephone", ALL, telephone, .ms = 30000);
	RUN("telephone-other", ALL, telephone, .ms = 30000, .other_owner = true);
	RUN("other-sim", ALL " s5400_sim=2", other_sim, .ms = 30000);
	stack_sends(packet, sizeof(packet));
	RUN("data", ALL " s5400_apn=made.up.example s5400_kb=64", data, .ms = 30000);
	RUN("context-ends", ALL " s5400_apn=made.up.example", another_address, .ms = 30000, .context_ends = true);
	RUN("packet-asleep", ALL " s5400_apn=made.up.example s5400_sleep=1", packet_wakes, .ms = 30000, .sleeps = true, .packet_asleep = true);
	RUN("no-card", ALL " s5400_apn=made.up.example", no_card, .ms = 30000, .card = 1);
	RUN("locked", ALL " s5400_apn=made.up.example", no_card, .ms = 30000, .card = 2);
	RUN("gps", "s5400=7 s5400_power=1", gps, .ms = 30000);
	RUN("gps-already", "s5400=7 s5400_power=1", gps, .ms = 30000, .gps_runs = true);
	RUN("gps-refuses", "s5400=7 s5400_power=1", gps_no, .ms = 30000, .gps_refuses = true);
	RUN("gps-silent", "s5400=7 s5400_power=1", gps_no, .ms = 30000, .gps_silent = true);
	RUN("sleep", "s5400=7 s5400_power=1 s5400_sleep=1", sleeps, .sleeps = true);
	RUN("no-sleep", "s5400=6 s5400_power=1", stays_up, .sleeps = true);
	RUN("program", ALL " s5400_user=1 s5400_apn=made.up.example", programs, .ms = 30000, .program_at = 10000);
	RUN("program-early", ALL " s5400_user=1", programs, .ms = 30000, .program_at = 3010);
	RUN("program-other", ALL " s5400_user=1 s5400_apn=made.up.example", programs, .ms = 30000, .program_at = 10000, .other_owner = true);
	RUN("program-no-leave", "s5400=8 s5400_power=1 s5400_user=1", program_no_leave, .ms = 30000, .program_at = 10000);
	RUN("program-none", ALL " s5400_user=1", program_none, .ms = 30000);
	RUN("program-crash", ALL " s5400_user=1", program_crash, .crash_at = 3000, .crash_every = 1000, .program_at = 3010);
	RUN("program-late", ALL " s5400_user=1", program_late, .ms = 60000, .program_at = 5000, .program_sleeps = 40000, .program_ends = 55000, .chatters = true);
	RUN("program-7", "s5400=7 s5400_power=1 s5400_user=1", program_none, .ms = 30000, .program_at = 10000);
	RUN("wild-program", ALL " s5400_user=1", survives, .wild = true, .ms = 60000, .program_at = 3010);
	RUN("wild", ALL " s5400_apn=made.up.example", survives, .wild = true, .ms = 60000);
	RUN("wild-rings", ALL " s5400_apn=made.up.example", survives, .wild_rings = true, .ms = 60000);
	/* whoever owns the phone, the log is the same: nothing of him is in it, not even as a sum */
	totals[1] += (uint32_t)(system("cmp -s log-serve log-serve-other && cmp -s log-telephone log-telephone-other && cmp -s log-program log-program-other") != 0) &&
	    printf("the log is another one on another's phone\n") > 0;
	printf("s5400 driver: %u checks, %u failed\n", totals[0], totals[1]);
	return totals[1] != 0;
}
