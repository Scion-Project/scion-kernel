/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's USB-C driver (drivers/usb/lga/hakios.lga_usbc.c, as it stands, with everything it includes) on a made-up
 * phone (tools/lga_usbc_world.h, lga_usbc_phone.h): tools/lga-usbc-test.sh, under the sanitizers. Every scenario is a
 * process of its own, for a driver starts once in a kernel's life.
 */
#include "lga_usbc_world.h"

static void
start(int usbc, int spmi, int gpio)
{
	args.usbc = usbc;
	args.spmi = spmi;
	args.gpio = gpio;
	ph.no_host = hakios_lga_usbc_no_host;
	test_starts();
}

/* the computer has the phone back within ms; how long it took, ~0u: not */
static uint32_t
session_within(uint32_t ms)
{
	uint32_t from = ph.ms, sessions = ph.sessions;
	while (ph.ms - from < ms) {
		run(5);
		if (ph.sessions > sessions) {
			return ph.ms - from;
		}
	}
	return ~0u;
}

static void
nothing_written(void)
{
	CHECK(ph.writes == 0 && ph.wrong == 0, "nothing written");
}

/* the first run on a phone: `fastboot boot` with the computer on the cable, the default step */
static void
warm_boot(void)
{
	struct typec_offer o;

	phone_plug(FAR_COMPUTER, false, 1);
	start(-1, 2, 0);
	run(3000);
	CHECK(ph.configured && ph.sessions == 1 && ph.link_stops == 0 && ph.link_restarts == 0, "the console comes up and is never disturbed");
	CHECK(said("a cable in: a source, side CC1, 500 mA offered") == 1, "the plug, its side and its current");
	CHECK(said("data: open all the way") == 2, "the way of the data, at the start and with the plug");
	CHECK(said("vendor b6a product 79 revision 2; lga_usbc=2") == 1, "the chip");
	run(120000);
	CHECK(ph.sessions == 1 && ph.link_stops == 0, "nor in the two minutes after");
	CHECK(hakios_typec_offer(&o) && o.usb_type == 1 && o.ma == 500 && o.mv == 5000, "a computer, 500 mA, 5 V");
	CHECK(ph.reads < 120 * 12, "a few reads a second");
	nothing_written();
	hakios_lga_usbc_console("");
	run(1000);
	CHECK(said("plugged in: a source, side CC1") == 2 && said("data: open all the way") == 3, "the console's look");
	hakios_lga_usbc_console("unplug 500");
	CHECK(said("never opens the switch") == 1 && ph.reg[0x93] == 9, "no pretended unplug");
}

/*
 * shortest: the shortest gap this driver has to see. One between two looks passes it by; then the computer's own bus
 * reset, which the USB link takes at any time (hakios.dwc3_event.c), is what brings the session back, and is not shown here.
 */
static void
replugs(int step, uint32_t shortest)
{
	struct typec_offer o;

	phone_plug(FAR_COMPUTER, false, 2);
	start(step, 3, 2);
	run(4000);
	CHECK(ph.configured, "up");
	/* out for all kinds of times, back either way round */
	for (unsigned i = 0; i < 60; i++) {
		static const uint32_t out[] = { 0, 150, 600, 1000, 2500, 5000, 20000, 333 };
		uint32_t gone = shortest + out[i % 8] + i * 7;

		phone_plug(FAR_NOTHING, false, 0);
		run(gone);
		phone_plug(FAR_COMPUTER, (i & 3) == 1 || (i & 3) == 2, 1 + i % 3);
		CHECK(session_within(2600) != ~0u, "the computer has the phone back within seconds");
		CHECK(ph.quiet_restarts == 0, "without the link having to guess");
		run(200);
		CHECK(hakios_typec_offer(&o) && o.ma == (i % 3 == 0 ? 500 : i % 3 == 1 ? 1500 : 3000), "the current of the new plug");
		run(i * 11);
	}
	CHECK(ph.sessions == 61, "each once");
	phone_plug(FAR_NOTHING, false, 0);
	run(2500);
	CHECK(ph.link_stopped && !hakios_typec_offer(&o), "out: the link down, nothing on the port");
	run(600000);
	CHECK(ph.link_stopped && ph.link_restarts == 60, "and it stays down for as long as nothing comes");
	CHECK(ph.wrong == 0 && phone_writes_to(0x93) == 0 && phone_writes_to(0x1a) == 0, "the switch and the lines left alone: both were right");
}

static void replugs_told(void) { replugs(2, 300); nothing_written(); CHECK(ph.handled == 0, "no interrupt"); }
static void
replugs_listening(void)
{
	replugs(6, 60);
	CHECK(ph.handled > 100 && ph.pad_dones == ph.handled && !ph.masked, "each interrupt served, the line let through again");
	unsigned reads = ph.reads;
	run(600000);
	CHECK(ph.reads - reads < 600 * 3 / 2 + 200, "and hardly a look at rest");
	for (unsigned i = 0; i < 200; i++) {
		phone_plug((i & 1) ? FAR_NOTHING : FAR_COMPUTER, false, 1);
		run(3000);
	}
	CHECK(ph.attached && ph.pad_on, "a day of plugs is no storm");
}

/* so fast that VBUS never seems to go, and a plug turned round between two looks */
static void
fast_replug(void)
{
	phone_plug(FAR_COMPUTER, false, 1);
	ph.vbus_holds = 5000;
	start(2, 2, 0);
	run(4000);
	phone_plug(FAR_NOTHING, false, 0);
	run(700);
	CHECK(ph.link_stopped, "the line alone says it is out");
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(2000) != ~0u, "back");
	run(1000);
	phone_plug(FAR_COMPUTER, true, 1);              /* at once, the other way round */
	CHECK(session_within(2000) != ~0u && said("side CC2, turned round") >= 1, "turned round: out and in");
	nothing_written();
}

static void
glitch(void)
{
	phone_plug(FAR_COMPUTER, false, 1);
	ph.vbus_holds = 0;
	start(6, 3, 2);                                 /* the interrupt sees every one of them */
	run(4000);
	for (unsigned i = 0; i < 40; i++) {
		phone_plug(FAR_NOTHING, false, 0);
		run(1 + i % 14);
		phone_plug(FAR_COMPUTER, false, 1);
		run(700);
	}
	CHECK(ph.link_stops == 0 && ph.sessions == 1, "gaps of 1 to 14 ms are not the cable pulled");
	CHECK(ph.wrong == 0, "nothing wrong written");
}

/* a cold boot as the other port to this phone's bigger brother found one: the switch open */
static void
cold(int step, int spmi)
{
	ph.reg[0x93] = 0;
	phone_plug(FAR_COMPUTER, true, 1);
	start(step, spmi, 0);
	run(12000);
}

static void
cold_told(void)
{
	cold(2, 3);
	CHECK(!ph.configured && said("the switch at the connector is open: no data") >= 1, "no data, and the log says why");
	CHECK(said("switch 0 (not on USB)") >= 1, "with the switch's value");
	nothing_written();
}

static void
cold_joined(void)
{
	struct typec_offer o;

	cold(4, 3);
	CHECK(ph.configured && ph.sessions == 1, "the switch closed: data");
	CHECK(ph.writes == 1 && phone_writes_to(0x93) == 1 && ph.wrong == 0, "by one write, after the charger detection");
	CHECK(said("D+ and D- joined to the connector (the switch was 0): done") == 1, "said");
	run(60000);
	phone_plug(FAR_NOTHING, false, 0);
	run(3000);
	ph.reg[0x93] = 0;                               /* opened by the chip itself at the unplug */
	phone_plug(FAR_COMPUTER, false, 1);
	for (unsigned i = 0; i < 50; i++) {
		run(10);
		CHECK(!hakios_typec_offer(&o) || o.usb_type != 2, "nothing believed of a charger detection that is still running");
	}
	CHECK(session_within(4000) != ~0u && ph.writes == 2, "and again for the next plug");
}

/* with the interrupt the port is hardly looked at, and nothing tells that the charger detection is through */
static void
cold_listening(void)
{
	ph.reg[0x93] = 0;
	start(6, 3, 2);
	run(5000);
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(2000) != ~0u && phone_writes_to(0x93) == 1, "looked at soon again after a plug");
}

static void
cold_one_key(void)
{
	cold(4, 2);
	CHECK(!ph.configured && said("lga_spmi=3 is not on the command line") == 3, "without lga_spmi=3: three tries, no write");
	nothing_written();
}

static void
stuck_switch(void)
{
	ph.frozen_switch = true;
	cold(4, 3);
	run(60000);
	CHECK(ph.writes == 3 && said("did not keep what was written") == 3, "a switch that does not close: three tries and no more");
}

static void
charger(void)
{
	struct typec_offer o;

	ph.reg[0x93] = 0;
	phone_plug(FAR_CHARGER, false, 3);
	start(4, 3, 0);
	run(4000);
	CHECK(hakios_typec_offer(&o) && o.usb_type == 2 && o.ma == 3000, "a charger, 3 A");
	nothing_written();
	/* the detection may be wrong: a computer it takes for a charger */
	phone_plug(FAR_NOTHING, false, 0);
	run(3000);
	ph.bc_wrong = true;
	phone_plug(FAR_COMPUTER, false, 1);
	run(4000);
	CHECK(!ph.configured && ph.writes == 0, "taken for a charger: the switch left");
	run(6000);
	CHECK(ph.configured && ph.writes == 1, "until the link finds nobody");
	CHECK(hakios_typec_offer(&o) && o.usb_type == 1, "and a computer that talks is one");
}

static void
other_partners(void)
{
	struct typec_offer o;

	phone_plug(FAR_CHARGING_PORT, true, 1);
	start(4, 3, 0);
	run(4000);
	CHECK(ph.configured && hakios_typec_offer(&o) && o.usb_type == 3 && o.ma == 1500, "a computer's charging port: 1.5 A");
	phone_plug(FAR_DEBUG, false, 3);
	run(3000);
	phone_plug(FAR_NOTHING, false, 0);
	run(2000);
	phone_plug(FAR_DEBUG, false, 3);
	CHECK(session_within(3000) != ~0u && said("a debug accessory") >= 1, "a debug accessory: said, and carried like a computer");
	phone_plug(FAR_NOTHING, false, 0);
	run(2000);
	ph.no_rp = true;
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(3000) != ~0u && said("VBUS with no source on a CC line") >= 1, "a cable without its pull-up works too");
	nothing_written();
}

static void
stick(void)
{
	ph.reg[0x1a] = 0x05;                            /* left as a source */
	phone_plug(FAR_STICK, false, 0);
	start(5, 3, 0);
	run(20000);
	CHECK(said("wants power from the phone: none is given") == 1, "a stick seen");
	CHECK(ph.writes == 0 && !ph.vbus, "and given nothing; the lines not changed under it");
}

/* a chip in its reset state: open lines. A computer that sees no sink gives no VBUS */
static void
blind_told(void)
{
	ph.reg[0x1a] = 0x0f;
	phone_plug(FAR_COMPUTER, false, 1);
	start(4, 3, 0);
	run(20000);
	CHECK(!ph.vbus && said("the port shows no sink on both CC lines") == 1, "nothing comes, and the log says why, once");
	nothing_written();
}

static void
blind_sink(void)
{
	ph.reg[0x1a] = 0x0f;
	start(5, 3, 2);
	run(2500);
	CHECK(!ph.attached, "no interrupt at this step");
	nothing_written();
	run(1500);
	CHECK(ph.writes == 1 && phone_writes_to(0x1a) == 1 && ph.reg[0x1a] == 0x0a, "after two seconds of it, a sink");
	phone_plug(FAR_COMPUTER, true, 1);
	CHECK(session_within(3000) != ~0u && ph.writes == 1 && ph.wrong == 0, "which a computer sees");
	run(100000);
	CHECK(ph.writes == 1, "once is enough");
}

/* one line alone shows the sink, as Android leaves it with a cable in: not changed under the cable, put right after it */
static void
half_blind(void)
{
	ph.reg[0x1a] = 0x0e;
	phone_plug(FAR_COMPUTER, false, 1);
	start(5, 3, 0);
	run(20000);
	CHECK(ph.configured && ph.writes == 0, "a plug that works is left alone");
	phone_plug(FAR_NOTHING, false, 0);
	run(6000);
	CHECK(ph.writes == 1 && ph.reg[0x1a] == 0x0a && ph.wrong == 0, "the other line once it is out");
	phone_plug(FAR_COMPUTER, true, 1);
	CHECK(session_within(3000) != ~0u, "so that the plug may come back turned round");
}

/* the chip looks for a partner by itself (DRP), as Android leaves it with nothing plugged in */
static void
looking(void)
{
	ph.reg[0x1a] = 0x4a;
	start(6, 3, 2);
	run(10000);
	CHECK(phone_writes_to(0x1a) == 0, "a port that looks by itself is left to it");
	phone_plug(FAR_COMPUTER, true, 2);
	CHECK(session_within(3000) != ~0u, "in");
	phone_plug(FAR_NOTHING, false, 0);
	run(2500);
	CHECK(ph.link_stopped, "out");
	phone_plug(FAR_COMPUTER, false, 2);
	CHECK(session_within(3000) != ~0u, "and in");
	CHECK(ph.wrong == 0, "nothing wrong written");
}

static void
vbus_not_watched(void)
{
	ph.reg[0x1e] = 0;                               /* the chip's own detection of VBUS off */
	phone_plug(FAR_COMPUTER, false, 1);
	start(2, 2, 0);
	run(4000);
	CHECK(ph.configured && said("a cable in") == 1, "the charger's word is taken");
	phone_plug(FAR_NOTHING, false, 0);
	run(1000);
	CHECK(ph.link_stopped, "for the end of it too");
	nothing_written();
}

static void
hard_reset(void)
{
	struct typec_offer o;

	phone_plug(FAR_COMPUTER, false, 3);
	start(2, 2, 0);
	run(4000);
	ph.far_power = false;
	run(1000);
	CHECK(ph.link_stopped && said("its power gone") == 1 && said("the cable is out") == 0 && !hakios_typec_offer(&o), "the source starts again");
	ph.far_power = true;
	CHECK(session_within(2000) != ~0u && said("power is back") == 1, "and the computer has the phone back");
	ph.far_power = false;
	run(10000);
	CHECK(!ph.link_stopped && said("no power from it") == 1, "gone for good: the link left to look after itself");
}

static void
listening(void)
{
	start(6, 3, 2);
	run(5000);
	CHECK(ph.reg[0x12] == 3 && ph.reg[0x13] == 0 && ph.reg[0x14] == 4 && ph.pad_on && ph.attached, "the two alerts, the pad and the line");
	CHECK(said("the interrupt for the CC lines and VBUS: on") == 1, "said");
	unsigned reads = ph.reads;
	run(60000);
	CHECK(ph.reads - reads < 60 / 2 * 4 + 10, "looked at every two seconds");
	uint32_t from = ph.ms;
	phone_plug(FAR_COMPUTER, false, 1);
	run(260);
	CHECK(said("a cable in") == 1 && ph.ms - from <= 260, "a plug seen at once");
	run(5000);
	/* an interrupt that never comes: the slow look finds out */
	ph.lose_irqs = true;
	phone_plug(FAR_NOTHING, false, 0);
	run(2100);
	CHECK(ph.link_stopped, "an unplug without its interrupt, two seconds late");
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(3000) != ~0u, "a plug too");
	ph.lose_irqs = false;
	run(3000);
	/* the chip reset behind the kernel's back: its masks are its own again */
	ph.reg[0x12] = 0xff; ph.reg[0x13] = 0x7f; ph.reg[0x14] = 0xff;
	ph.reg[0x11] = 0x04;                            /* something nobody here clears */
	run(5000);
	CHECK(said("it was reset") == 1 && ph.reg[0x12] == 3 && ph.reg[0x13] == 0 && ph.reg[0x14] == 4, "set again");
	CHECK(ph.attached && !ph.masked && ph.wrong == 0, "and the line still served");
	phone_plug(FAR_NOTHING, false, 0);
	run(100);
	CHECK(ph.link_stopped, "at once again");
}

static void
interrupt_storm(void)
{
	phone_plug(FAR_COMPUTER, false, 1);
	start(6, 3, 2);
	run(3000);
	unsigned before = ph.handled;
	for (unsigned i = 0; i < 20000; i++) {          /* a line of the chip's that is up again as soon as it is cleared */
		ph.reg[0x10] |= 1;
		run(1);
	}
	CHECK(ph.handled - before <= 420 && said("more of them than a cable makes") == 1, "given up");
	CHECK(!ph.attached && !ph.pad_on && ph.reg[0x12] == 0, "at the chip, the pad and the GIC");
	CHECK(ph.configured && ph.link_stops == 0, "the console none the worse");
	phone_plug(FAR_NOTHING, false, 0);
	run(600);
	CHECK(ph.link_stopped, "and the port looked at in time again");
	run(60000);
	CHECK(ph.reg[0x12] == 0 && !ph.attached, "for good");
}

static void
interrupt_refused(void)
{
	start(6, 3, 1);
	run(5000);
	CHECK(said("no interrupt any more: lga_gpio=2 is not on the command line") == 1 && ph.reg[0x12] == 0, "no pad: no interrupt");
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(3000) != ~0u, "and all the rest");
}

static void
gic_refused(void)
{
	gic_refuses = true;
	start(6, 3, 2);
	run(5000);
	CHECK(said("the GIC does not give the line") == 1 && !ph.pad_on && ph.reg[0x12] == 0, "no line: the pad let go too");
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(3000) != ~0u, "and all the rest");
}

static void
bus_fails(void)
{
	struct typec_offer o;

	phone_plug(FAR_COMPUTER, false, 1);
	start(6, 3, 2);
	run(4000);
	ph.dead = true;
	run(30000);
	CHECK(ph.link_stops == 0 && ph.configured && ph.sessions == 1, "a bus that fails is not a cable pulled");
	CHECK(!hakios_typec_offer(&o) && said("the port was not read") == 1, "but the battery is told no more; said once");
	ph.dead = false;
	run(3000);
	CHECK(said("the port is read again") == 1 && hakios_typec_offer(&o) && ph.sessions == 1, "and on it goes");
	ph.ones = true;
	run(5000);
	CHECK(ph.link_stops == 0 && said("reads as all ones") == 1, "nor is a bus that reads as ones");
	ph.ones = false;
	run(2100);
	/* the cable pulled while nobody could read */
	phone_plug(FAR_NOTHING, false, 0);
	ph.dead = true;
	run(5000);
	ph.dead = false;
	run(1100);
	CHECK(ph.link_stopped, "seen as soon as it can be");
	/* and with the link down, the bus gone: it does not stay down for ever */
	ph.dead = true;
	run(5000);
	CHECK(!ph.link_stopped, "the link looks after itself");
}

static void
no_bus(void)
{
	struct typec_offer o;

	phone_plug(FAR_COMPUTER, false, 1);
	start(-1, 1, 0);
	run(30000);
	CHECK(thread_ended && said("not watched: lga_spmi=2 is not on the command line") == 1 && said("lga_usbc") == 1, "one line and the end");
	CHECK(ph.configured && ph.link_told == -1 && !hakios_typec_offer(&o), "the USB link as before there was this driver");
	hakios_lga_usbc_console("");
	hakios_lga_usbc_no_host();
	CHECK(said("the port is not watched") == 1, "and the console says so");
}

static void
other_chip(void)
{
	ph.reg[0x02] = 0x59;
	start(6, 3, 2);
	run(5000);
	CHECK(thread_ended && said("not a MAX77779's port controller") == 1, "another chip is not driven");
	nothing_written();
}

static void
off(void)
{
	start(0, 3, 2);
	run(3000);
	CHECK(!thread_there && ph.reads == 0 && log_len == 0, "lga_usbc=0 is nothing at all");
}

static void
look_only(void)
{
	struct typec_offer o;

	ph.reg[0x93] = 0;
	ph.reg[0x1a] = 0x0a;
	phone_plug(FAR_COMPUTER, false, 1);
	start(1, 3, 2);
	run(4000);
	CHECK(!hakios_typec_offer(&o), "the battery's driver told nothing");
	phone_plug(FAR_NOTHING, false, 0);
	run(10000);
	CHECK(said("a cable in") == 1 && said("the cable is out") == 1, "every change said");
	CHECK(ph.link_told == -1 && !hakios_typec_offer(&o), "nobody told");
	nothing_written();
}

/* an ordinary start, without fastboot: the boot loader never turned the repeater's supplies on */
static void
powered(void)
{
	ph.rail33 = ph.rail12 = false;
	start(3, 2, 0);
	run(10000);
	CHECK(ph.rail_asks == 0, "nothing turned on for nobody");
	phone_plug(FAR_COMPUTER, false, 1);
	CHECK(session_within(8000) != ~0u && ph.rail_asks == 2 && ph.rail33 && ph.rail12, "two supplies, and there is data");
	CHECK(said("LDO 19 (3.3 V) was off, turned on: done") == 1 && said("LDO 11 (1.2 V, its reset) was off, turned on: done") == 1, "said");
	CHECK(said("supplies: on; repeater: answers") == 1 && said("open all the way") == 1, "and the way looked at after it");
	phone_plug(FAR_NOTHING, false, 0);
	run(3000);
	phone_plug(FAR_COMPUTER, true, 1);
	CHECK(session_within(3000) != ~0u && ph.rail_asks == 2, "on already for the next plug: left alone");
	nothing_written();
}

/* with the arguments of all later steps, and everything they are for */
static void
only_powered(void)
{
	ph.reg[0x93] = 0;
	ph.reg[0x1a] = 0x0f;
	start(3, 3, 2);
	run(10000);
	nothing_written();
	ph.reg[0x1a] = 0x0a;
	phone_plug(FAR_COMPUTER, false, 1);
	run(12000);
	CHECK(!ph.configured && said("the switch at the connector is open: no data") >= 1, "step 3 says that the switch is open and leaves it");
	CHECK(!ph.attached, "and takes no interrupt");
	nothing_written();
}

static void
not_powered(void)
{
	ph.rail33 = ph.rail12 = false;
	ph.rail_refused = true;
	phone_plug(FAR_COMPUTER, false, 1);
	start(3, 2, 0);
	run(120000);
	CHECK(ph.rail_asks == 3 && said("was off, turned on: the supply does not stand") == 3, "refused: three tries, and the second supply left off");
	ph.rail_refused = false;
	ph.rail_known = false;
	phone_plug(FAR_NOTHING, false, 0);
	run(3000);
	phone_plug(FAR_COMPUTER, false, 1);
	run(20000);
	CHECK(ph.rail_asks == 3 && said("supplies: not all read: lga_cpm=3 is not on the command line") >= 1, "not known: not turned on");
	nothing_written();
}

static void
no_repeater(void)
{
	ph.rail33 = false;
	phone_plug(FAR_COMPUTER, false, 1);
	start(2, 2, 0);
	run(20000);
	CHECK(said("supplies: off: LDO 19 (3.3 V); repeater: it has no power") >= 1 && said("the repeater is without a supply: no data") >= 1 &&
	    ph.i2c_asked == 0 && ph.rail_asks == 0, "no supply: said, and the chip not asked");
	ph.rail33 = true;
	ph.repeater_off = true;
	phone_plug(FAR_NOTHING, false, 0);
	run(1000);
	phone_plug(FAR_COMPUTER, false, 1);
	run(2000);
	CHECK(said("the repeater's port is switched off: no data") >= 1 && ph.i2c_asked > 0, "switched off: said");
	ph.repeater_off = false;
	ph.i2c_ready = false;
	phone_plug(FAR_NOTHING, false, 0);
	run(1000);
	phone_plug(FAR_COMPUTER, false, 1);
	run(2000);
	CHECK(said("the switch is closed; the repeater was not all read") >= 1, "not asked: said as not known");
	nothing_written();
}

static void
faults(void)
{
	phone_plug(FAR_COMPUTER, false, 1);
	start(2, 2, 0);
	run(4000);
	ph.reg[0x1f] = 0x04;
	run(5000);
	CHECK(said("a fault: too high a voltage on VBUS (4)") == 1, "a fault said once");
	ph.reg[0x1f] = 0;
	run(1000);
	ph.reg[0x1f] = 0x04;
	run(1000);
	CHECK(said("a fault:") == 2, "and again when it comes again");
	ph.reg[0x8c] = 0x80;
	run(61000);
	CHECK(said("the connector: the chip was left waiting for a dry connector") == 1, "water, as far as reading tells");
	ph.reg[0x8c] = 0;
	ph.reg[0x8d] = 0x03;
	run(61000);
	CHECK(said("a measuring current was left on the CC lines") == 1, "a measurement left on");
	ph.reg[0x8d] = 0;
	run(61000);
	CHECK(said("no sign of water any more") == 1, "and its end");
	nothing_written();
}

static const struct { const char *name; void (*run)(void); } scenarios[] = {
	{ "warm boot", warm_boot }, { "re-plugs, polled", replugs_told }, { "re-plugs, with the interrupt", replugs_listening },
	{ "fast re-plugs", fast_replug }, { "glitches", glitch }, { "cold boot, told", cold_told }, { "cold boot, joined", cold_joined },
	{ "cold boot, the interrupt", cold_listening },
	{ "cold boot, one key missing", cold_one_key }, { "a stuck switch", stuck_switch }, { "chargers", charger },
	{ "other partners", other_partners }, { "a stick", stick }, { "a blind port, told", blind_told }, { "a blind port, a sink", blind_sink },
	{ "one line", half_blind }, { "a port that looks", looking }, { "VBUS not watched", vbus_not_watched }, { "a hard reset", hard_reset },
	{ "the interrupt", listening }, { "a storm", interrupt_storm }, { "no pad", interrupt_refused }, { "no line", gic_refused },
	{ "a bus that fails", bus_fails }, { "no bus", no_bus }, { "another chip", other_chip }, { "off", off }, { "a look", look_only },
	{ "the repeater", no_repeater }, { "supplies turned on", powered }, { "supplies and no more", only_powered },
	{ "supplies left off", not_powered }, { "faults and water", faults },
};

int
main(int argc, char **argv)
{
	unsigned bad = 0;

	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		int status = 0;
		pid_t child;

		if (argc > 1 && strcmp(argv[1], scenarios[i].name) != 0) {
			continue;
		}
		fflush(stdout);
		child = fork();
		if (child == 0) {
			phone_new();
			scenarios[i].run();
			CHECK(ph.wrong == 0, "no write that is not on the list, or not at that moment");
			CHECK(locks == 0, "no lock left");
			if (failed != 0 || argc > 1) {
				printf("%s\n^ %s: %u checks, %u failed\n", log_text, scenarios[i].name, checks, failed);
			}
			fflush(stdout);
			_exit(failed != 0);
		}
		(void)waitpid(child, &status, 0);
		bad += status != 0;
	}
	printf("lga_usbc_test: %zu scenarios, %u failed\n", sizeof(scenarios) / sizeof(scenarios[0]), bad);
	return bad != 0;
}
