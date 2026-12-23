/*
 * The Pixel 10's battery: the fuel gauge and the charger's state of its MAX77779, read over the phone's SPMI bus
 * (hakios.lga_spmi.c, so lga_spmi=2 has to be there too) and handed to HakiosBattery, the power source iOS reads
 * the charge from (hakios_battery_report(), drivers/power/battery/hakios.battery.c; in the ios-27 tree, whose power source is
 * its own SweetBattery, drivers/power/battery/hakios.battery_latest.c keeps the report for it). What the registers mean is plain C
 * beside this file (hakios.max77779_fg.h), run on a computer (tools/max77779-test.sh).
 *
 * Read only, and not by promise alone: neither this file, nor the header, nor the bus underneath has a way to
 * write to the chip. The gauge's model and learning, the charger's limits and the chip's memory stay as Android
 * and the boot loader left them, and the charger goes on charging by its own settings.
 *
 *   max77779=1   one reading, said in the log
 *   max77779=2   ... and a reading every max77779_s seconds (5; 1 to 600) handed to the power source; said in the
 *                log when the cable or the charger's state changes, and every minute
 * Nothing is read without max77779=. A reading that fails is said (the first, and every twelfth after it) and the
 * power source keeps the last good one.
 *
 * What is on the USB-C port (a computer or a charger, the current it offers) is that port's driver's word
 * (hakios_typec_offer(), hakios.lga_usbc.c), passed on with a reading. It is what is offered: nothing is set by it.
 *
 * Not here: the charger's limits, wireless charging's chip, the battery's own memory chip, and interrupts (the state is
 * polled).
 *
 * Sources: hakios.max77779_fg.h says where the chip's facts are from; that the gauge is device 6 and the charger
 * device 3 on the bus, and that no sense resistor is named (so the chip's driver takes 2 milli-ohms), is the
 * phone's stock device tree (Google's factory image CP3A.261005.005). Not run on a phone.
 */

#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_spmi.h"
#include "hakios.max77779_fg.h"
#include "hakios.typec_offer.h"

#define FIRST_READ_MS           1500            /* after the bus's own start */
#define POLL_S_DEFAULT          5
#define POLL_S_MAX              600
#define SAY_EVERY_S             60
#define SAY_FAILURE_EVERY       12

static thread_call_t poll_call;
static uint32_t mode, poll_s = POLL_S_DEFAULT;
static uint64_t readings, failures;
static struct max77779_reading last;

static const char *
gauge16(void *ctx __unused, uint8_t reg, uint16_t *v)
{
	uint8_t b[2];
	const char *why = hakios_lga_spmi_read(LGA_SPMI_GAUGE, reg, b, sizeof(b));
	if (why == NULL) {
		*v = (uint16_t)(b[0] | (b[1] << 8));
	}
	return why;
}

static const char *
charger8(void *ctx __unused, uint8_t reg, uint8_t *v)
{
	return hakios_lga_spmi_read(LGA_SPMI_CHARGER, reg, v, 1);
}

static const struct max77779_io io = { gauge16, charger8, NULL, MAX77779_RSENSE_DEFAULT };

static void
say_reading(const struct max77779_reading *r)
{
	say("max77779: %d.%02d %%, %d mV, %d mA, %d.%d C, %d of %d mAh (design %d), %d cycles; battery=%d cable=%d wireless=%d status=%d\n",
	    r->percent_hundredths / 100, r->percent_hundredths % 100, r->voltage_uv / 1000, r->current_ua / 1000,
	    r->temperature_hundredths / 100, (r->temperature_hundredths < 0 ? -r->temperature_hundredths : r->temperature_hundredths) % 100 / 10,
	    r->charge_uah / 1000, r->full_uah / 1000, r->design_uah / 1000, r->cycles, r->present, r->external, r->wireless,
	    (int)r->status);
}

static void
report(const struct max77779_reading *r)
{
	struct hakios_battery_state b;
	struct typec_offer offer;
	memset(&b, 0, sizeof(b));
	b.size = sizeof(b);
	b.percent_hundredths = r->percent_hundredths;
	b.voltage_uv = r->voltage_uv;
	b.current_ua = r->current_ua;
	b.temperature_hundredths = r->temperature_hundredths;
	b.present = r->present;
	b.external = r->external;
	b.status = (int32_t)r->status;
	b.charge_uah = r->charge_uah;
	b.full_uah = r->full_uah;
	b.design_uah = r->design_uah;
	b.cycles = r->cycles;
	if (r->external) {
		b.usb_type = TYPEC_USB_TYPE_DCP;        /* a charger, as long as the USB-C port's driver does not know better */
		if (hakios_typec_offer(&offer)) {
			b.usb_type = offer.usb_type != TYPEC_USB_TYPE_UNKNOWN ? offer.usb_type : b.usb_type;
			b.usb_current_ua = offer.ma * 1000;
			b.usb_voltage_uv = offer.mv * 1000;
		}
	}
	hakios_battery_report(&b);
}

static void
poll(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	struct max77779_reading r;
	uint64_t deadline;
	const char *why = max77779_read(&io, &r);
	if (why != NULL) {
		if (failures++ % SAY_FAILURE_EVERY == 0) {
			say("max77779: no reading: %s (%llu failed, %llu read)\n", why, (unsigned long long)failures,
			    (unsigned long long)readings);
		}
	} else {
		bool changed = readings == 0 || r.external != last.external || r.status != last.status || r.present != last.present;
		if (changed || readings % (SAY_EVERY_S / poll_s ? SAY_EVERY_S / poll_s : 1) == 0) {
			say_reading(&r);
		}
		last = r;
		readings++;
		if (mode >= 2) {
			report(&r);
		}
	}
	if (mode >= 2) {
		clock_interval_to_deadline(poll_s * 1000, NSEC_PER_MSEC, &deadline);
		thread_call_enter_delayed(poll_call, deadline);
	}
}

__startup_func
static void
max77779_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("max77779", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	if (PE_parse_boot_argn("max77779_s", &poll_s, sizeof(poll_s)) && (poll_s < 1 || poll_s > POLL_S_MAX)) {
		say("max77779: max77779_s=%u is not 1 to %u seconds: %u\n", poll_s, POLL_S_MAX, POLL_S_DEFAULT);
		poll_s = POLL_S_DEFAULT;
	}
	poll_call = thread_call_allocate(poll, NULL);
	if (poll_call == NULL) {
		say("max77779: no call to read from: nothing read\n");
		mode = 0;
		return;
	}
	clock_interval_to_deadline(FIRST_READ_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(poll_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, max77779_init);
