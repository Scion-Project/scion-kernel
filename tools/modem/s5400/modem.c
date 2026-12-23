// SPDX-License-Identifier: MIT-0
/*
 * A Samsung S5400 as far as the Pixel 10's modem driver can tell, on a computer: its ROM, its boot loader, its main image's
 * start and what it says after that, a millisecond at a time. Written from docs/pixel10-modem.md, not from the driver: what the
 * driver does wrong, this one does not answer. It proves the order and the layouts as that page has them, not that the page is
 * right: no phone was asked. Every number of a card, a phone or a place in here is made up and says so.
 */
#include "phone.h"
#include "hakios.s5400_map.h"
#include "hakios.s5400_image.h"
#include "hakios.sipc_ctl.h"
#include "hakios.sit.h"

struct modem_seen seen;

static enum { OFF, ROM, FIRST, SECOND, ASLEEP, LOADING, STARTING, LAID_OUT, READY, ONLINE, DEAD } state;
static uint64_t since;
static uint32_t later;                          /* a stage to be written, */
static uint64_t later_at;                       /* ... then */
static struct sit_tx tx;
static uint8_t scratch[SIT_FRAME_MOST], frame[SIT_FRAME_MOST], whole[1 << 16];
static struct sipc_q q_fmt_in, q_fmt_out, q_raw_in, q_raw_out;

#define WAKES_AP        LGA_GPIO_CPM, 25
#define ACTIVE          LGA_GPIO_CPM, 11
#define AP_WAKES        LGA_GPIO_LSIOS, 38

/* ---- power ---- */

static bool
has_power(void)
{
	static bool order_wrong;
	bool power = level(LGA_GPIO_HSIOS, 6), main_reset = level(LGA_GPIO_HSIOS, 2), partial = level(LGA_GPIO_LSIOE, 14);

	/* its partial reset let go of before it has power, and its power before its resets go */
	order_wrong = !power ? !partial || main_reset || level(LGA_GPIO_HSIOS, 7) : order_wrong;
	return power && main_reset && level(LGA_GPIO_HSIOS, 5) && level(LGA_GPIO_HSIOS, 7) && partial && !order_wrong &&
	       level(LGA_GPIO_HSIOS, 4) && !level(LGA_GPIO_HSIOS, 3);
}

static void
gets_power(void)
{
	const uint8_t *block = shared + S5400_HANDOVER;

	state = ROM;
	since = now_ms;
	later = 0;
	seen.starts++;
	seen.block_right = memcmp(block + 0x40, tree_id[0], 16) == 0 && memcmp(block + 0x50, tree_id[1], 16) == 0 &&
	    memcmp(block + 0x60, tree_signature, 64) == 0 && le32(block) == 1 && le32(block + 4) == 5;
	q_fmt_in = (struct sipc_q){ shared, 8, 12, 0x1000, 0x1000 };
	q_fmt_out = (struct sipc_q){ shared, 16, 20, 0x2000, 0x1000 };
	q_raw_in = (struct sipc_q){ shared, 24, 28, 0x3000, 0x1fd000 };
	q_raw_out = (struct sipc_q){ shared, 32, 36, 0x200000, 0x200000 };
}

void
modem_link(bool up)
{
	if (!up && state == SECOND && le32(bootinfo + 0x10) == 0 && !level(AP_WAKES)) {
		state = ASLEEP;
		since = now_ms;
	}
	if (up && state == ROM && now_ms - since < 150) {
		wrong("the link before its ROM is ready for it");
	}
	if (up && state == ROM && link_speed != 1) {
		wrong("the ROM's link faster than the ROM can");
	}
}

/* ---- the boot loader ---- */

static uint32_t part, part_at, part_size;
static bool parts_right, summed;

static void
answers(uint32_t word)
{
	uint8_t w[4];

	put32(w, set.refuses && part == 3 ? word + 1 : word);
	(void)sit_send(&tx, &q_raw_out, 0xf1, w, 4, true, scratch, NULL);
}

/* the byte at `at` of part n as the phone has it */
static uint8_t
right_byte(uint32_t n, uint32_t at)
{
	const uint8_t *entry = file_modem + 32 * (n == 1 ? 0 : n);

	if (memcmp(entry, "NV_NORM", 7) == 0) {
		return file_nv[0][at];
	}
	if (memcmp(entry, "NV_PROT", 7) == 0) {
		return file_nv[1][at];
	}
	if (memcmp(entry, "RF_CFG", 6) == 0) {
		return file_rf[at];
	}
	return memcmp(entry, "REPLAY", 6) == 0 ? 0 : file_modem[le32(entry + 12) + at];
}

static void
loads(const uint8_t *m, uint32_t n)
{
	uint32_t word = m[0] | (uint32_t)m[1] << 8;

	if (n == 4 && word == 0xa400) {
		seen.downloads++;
		seen.image_right = parts_right && part == le32(file_modem + 28) && part_at == 0;
		answers(0xc400);
		state = STARTING;
		since = now_ms;
	} else if (n == 4 && (word & 0xff0f) == 0xa100) {
		parts_right = part_at == 0 && (word >> 4 & 0xf) == part + 1 && (part != 0 || word == 0xa110) && (part == 0 || parts_right);
		part = word >> 4 & 0xf;
		part_size = le32(file_modem + 32 * (part == 1 ? 0 : part) + 20);
		summed = false;
		answers(0xc100 + 16 * part);
	} else if (n >= 12 && word == 0xa10b + 16 * part) {
		uint32_t count = (m[2] | (uint32_t)m[3] << 8) - 8, at = le32(m + 8);
		bool nv = memcmp(file_modem + 32 * part, "NV_", 3) == 0;

		parts_right = parts_right && n == 12 + count && le32(m + 4) == part_size && at == part_at && at + count <= part_size;
		for (uint32_t i = 0; i < count && parts_right; i++) {
			/* (after a restart the NV files are as this modem wrote them: driver.c looks at their first bytes) */
			parts_right = m[12 + i] == right_byte(part, at + i) || (nv && at + i < 16 && seen.nv_written);
		}
		if (nv && at == 0) {
			memcpy(seen.nv_start[memcmp(file_modem + 32 * part, "NV_N", 4) != 0], m + 12, 16);
		}
		part_at += count;
		answers(0xc10b + 16 * part);
	} else if (n == 8 && word == 0xa301 + 16 * part) {
		summed = le32(m + 4) == le32(file_modem + 32 * part + 24);
		answers(0xc300 + 16 * part);
	} else if (n == 4 && word == 0xa10d + 16 * part) {
		bool is_main = memcmp(file_modem + 32 * part, "MAIN", 4) == 0;

		parts_right = parts_right && part_at == part_size && (!is_main || summed);
		part_at = 0;
		answers(0xc10d + 16 * part);
	} else {
		parts_right = false;
	}
}

/* ---- online: what it says ---- */

static struct {
	uint64_t next_oem, up_since, last;
	uint32_t file_step, transaction, gps_step;
	bool ready_said, context_ended;
} on;

static void
says(uint8_t channel, const uint8_t *data, uint32_t n)
{
	bool fmt = channel == 0xf5 || channel == 0xf6 || channel == 0x81;

	if (!sit_send(&tx, fmt ? &q_fmt_out : &q_raw_out, channel, data, n, false, scratch, NULL) && !set.wild) {
		wrong("its queue is not emptied");
	}
	put32(shared + S5400_TO_AP, SIPC_CTL_VALID | (fmt ? SIPC_CTL_FMT : SIPC_CTL_RAW));
	on.last = now_ms;
}

static void
tells(uint32_t kind, uint32_t what, const uint8_t *token, uint8_t error, const void *more, uint32_t n)
{
	uint8_t m[2048] = { (uint8_t)kind, 0, (uint8_t)what, (uint8_t)(what >> 8) };
	uint32_t from = kind == 1 ? 12 : 8;

	m[4] = (uint8_t)(from + n);
	m[5] = (uint8_t)((from + n) >> 8);
	if (kind == 1) {
		memcpy(m + 6, token, 4);
		m[10] = error;
	}
	if (n != 0) {
		memcpy(m + from, more, n);
	}
	says((uint8_t)seen.channel, m, from + n);
}

static void
context(uint8_t *item)
{
	memset(item, 0, 0x84);
	item[2] = 1;
	item[3] = 2;
	item[4] = 1;
	memcpy(item + 5, (const uint8_t[]){ 192, 0, 2, on.context_ended ? 8 : 7 }, 4);
	memcpy(item + 26, (const uint8_t[]){ 198, 51, 100, 1 }, 4);
	memcpy(item + 46, (const uint8_t[]){ 198, 51, 100, 2 }, 4);
	put32(item + 127, 1400);
}

static void
asked(const uint8_t *m, uint32_t n)
{
	uint32_t what = m[2] | (uint32_t)m[3] << 8;
	uint8_t a[256] = { 0 };

	if (n < 12 || m[0] != 0 || (m[4] | (uint32_t)m[5] << 8) != n || set.mute) {
		return;
	}
	seen.others += le32(m + 6) < 0x40000000 && what != 0x0901 && (what != 0x0800 || m[12] == 2);
	switch (what) {
	case 0x0800:
		if (m[12] == 2) {
			seen.programs_radio += le32(m + 6) >= 0x40000000;
			seen.radio_on = seen.radio_on_asked = true;
		} else {
			seen.radio_on = false;
			seen.radio_off_asked = true;
		}
		tells(1, what, m + 6, 0, NULL, 0);
		put32(a, m[12] == 2 ? 2 : 0);
		tells(2, 0x0802, NULL, 0, a, 4);
		break;
	case 0x0901:
		a[0] = 0xff;
		(snprintf)((char *)a + 1, 60, "g5400-test-1");
		tells(1, what, m + 6, 0, a, 65);
		break;
	case 0x0200:
		a[0] = set.card != 1;
		a[2] = 1;
		a[3] = 2;
		a[4] = set.card == 2 ? 2 : 5;
		/* a card's own number would be somewhere behind it: this one is nobody's */
		(snprintf)((char *)a + 10, 40, "%s", set.other_owner ? "card-of-another-7" : "card-made-up-00000");
		tells(1, what, m + 6, set.card == 1 ? 11 : 0, a, 66);
		break;
	case 0x0700:
	case 0x0701:
		a[0] = seen.radio_on ? 1 : 0;
		a[3] = 14;
		/* and where it is */
		put32(a + 8, set.other_owner ? 0x0badcafe : 0x0ce11ce1);
		tells(1, what, m + 6, 0, a, 40);
		break;
	case 0x0702:
		memcpy(a, "00101", 5);
		tells(1, what, m + 6, 0, a, 6);
		break;
	case 0x0900:
		a[0] = 0x84;
		put32(a + 2 + 4 * 16, 97);
		tells(1, what, m + 6, 0, a, 110);
		break;
	case 0x0d00: {
		uint8_t call[692] = { 1 };

		seen.dialled += n == 691 && memcmp(m + 40, "5550100", 7) == 0 && m[690] == 0x5a;
		tells(1, what, m + 6, 0, NULL, 0);
		memcpy(call + 12, "5550100", 7);
		call[691] = 0xa5;
		tells(2, 0x0d04, NULL, 0, call, sizeof(call));
		break;
	}
	case 0x0710:
		tells(1, what, m + 6, 0, NULL, 0);
		break;
	case 0x0603:
		seen.attach_asked = true;
		tells(1, what, m + 6, 0, NULL, 0);
		break;
	case 0x0600:
		seen.context_asked = true;
		memcpy(seen.apn, m + 16, 100);
		context(a);
		tells(1, what, m + 6, 0, a, 0x84);
		break;
	default:
		wrong("a question nobody described");
	}
}

static void
file_do(uint32_t command, const uint32_t *words, uint32_t count, const uint8_t *more, uint32_t n)
{
	uint8_t m[2112];

	put32(m, command | ++on.transaction << 16);
	put32(m + 4, 4 * count + n);
	for (uint32_t i = 0; i < count; i++) {
		put32(m + 8 + 4 * i, words[i]);
	}
	if (n != 0) {
		memcpy(m + 8 + 4 * count, more, n);
	}
	says(0x29, m, 8 + 4 * count + n);
}

static uint8_t new_nv[16] = { 'w', 'r', 'i', 't', 't', 'e', 'n', ' ', 'b', 'y', ' ', 'i', 't', '.', '.', '.' };

/* its files: the normal one read and written, the protected one refused and then allowed, one of its own, one that is not its */
static void
files(const uint8_t *m, uint32_t n)
{
	uint32_t command = m == NULL ? 0 : m[0] | (uint32_t)m[1] << 8;

	switch (on.file_step++) {
	case 0:
		file_do(6, (const uint32_t[]){ 1, 0x7fff0, 16, 1 }, 4, NULL, 0);
		return;
	case 1:
		seen.nv_read_right = command == 1 && n == 8 + 12 + 16 && le32(m + 8) == 1 && le32(m + 12) == 0x7fff0 && memcmp(m + 20, file_nv[0] + 0x7fff0, 16) == 0;
		file_do(1, (const uint32_t[]){ 0, 1 }, 2, NULL, 0);
		return;
	case 2:
		file_do(6, (const uint32_t[]){ 1, 0, 16, 2 }, 4, NULL, 0);
		return;
	case 3:
		if (command == 2) {
			file_do(2, (const uint32_t[]){ 0, 1, 16 }, 3, new_nv, 16);
		}
		return;
	case 4:
		seen.nv_written = seen.nv_written || (command == 3 && le32(m + 8) == 0);
		file_do(6, (const uint32_t[]){ 3, 0, 16, 2 }, 4, NULL, 0);
		return;
	case 5:
		seen.protected_refused = command == 3 && le32(m + 8) != 0;
		file_do(7, (const uint32_t[]){ 3 }, 1, NULL, 0);
		return;
	case 6:
		file_do(6, (const uint32_t[]){ 3, 0, 16, 2 }, 4, NULL, 0);
		return;
	case 7:
		file_do(2, (const uint32_t[]){ 0, 3, 16 }, 3, new_nv, 16);
		return;
	case 8:
		seen.protected_written = command == 3 && le32(m + 8) == 0;
		file_do(4, (const uint32_t[]){ 9, 12 }, 2, (const uint8_t *)"own/made.up", 12);
		return;
	case 9:
		seen.other_file = command == 3 && le32(m + 8) == 0 && le32(m + 16) == 0;
		file_do(3, (const uint32_t[]){ 0, 9 }, 2, NULL, 0);
		file_do(4, (const uint32_t[]){ 10, 16 }, 2, (const uint8_t *)"/data/system/x.x", 16);
		return;
	case 10:
		seen.stranger_refused = command == 3 && le32(m + 8) != 0;
		return;
	default:
		return;
	}
}

static void
gps(const uint8_t *m, uint32_t n)
{
	static const uint8_t load_words[8];
	uint8_t a[7] = { m[0], n >= 2 && (m[0] == 1 || m[0] == 9) ? 7 : 3 };
	uint32_t command = n == 14 ? m[4] | (uint32_t)m[5] << 8 : 0;

	if (n != m[1]) {
		wrong("a message for the GPS chip with another length");
	}
	if (m[0] == 1) {
		a[2] = now_ms - seen.last_online < 200;         /* not ready yet */
	} else if (m[0] == 9 && command == 5) {
		put32(a + 3, set.gps_runs ? 0x60000001u : 0);
		seen.gps_runs = set.gps_runs;
	} else if (m[0] == 2 || m[0] == 3 || m[0] == 4) {
		on.gps_step = on.gps_step + 2 == m[0] ? m[0] - 1 : 9;
	} else if (m[0] == 5) {
		seen.gps_loads++;
		seen.gps_image_right = on.gps_step == 3 && memcmp(m + 2, load_words, 8) == 0 && le32(m + 10) == size_kepler &&
		    memcmp(shared + 0x800000, file_kepler, size_kepler) == 0;
		a[2] = set.gps_refuses;
	} else if (m[0] == 9 && command == 2) {
		seen.gps_runs = seen.gps_image_right && m[2] == 0x20 && le32(m + 6) == 0x60000001u;
		put32(a + 3, !seen.gps_runs);
	} else {
		wrong("a word for the GPS chip nobody described");
	}
	if (set.gps_silent && m[0] != 1) {
		return;
	}
	says(0xf0, a, a[1]);
}

/* ---- the packets ---- */

static uint32_t up_rear[2], down_next;

/* the way down as it has to be when it is told that the memory is laid out */
static bool
rings_right(void)
{
	uint32_t desc = 0x1000, count = 0x6c0000 / 0x630;

	for (uint32_t i = 0; i < 4; i++) {
		const uint8_t *w = packets + 4 + 20 * i;

		if (le32(w) != 0x20000000u + desc || le32(w + 4) != count || le32(w + 8) != 0x20100000u + i * 0x6c0000 || le32(w + 12) != count - 1 || le32(w + 16) != 0) {
			return false;
		}
		for (uint32_t n = 0; n < count; n++) {
			if (le32(packets + desc + 16 * n) != 0x20100000u + i * 0x6c0000 + n * 0x630) {
				return false;
			}
		}
		desc += 16 * count;
	}
	return (le32(packets) & 0xf) == 4;
}

static void
packet_down(const uint8_t *p, uint32_t n)
{
	uint8_t *d = packets + 0x1000 + 16 * down_next;

	memcpy(packets + (le32(d) - 0x20000000u), p, n);
	put32(d + 8, n);
	put32(d + 12, 0xb5u << 16);
	down_next++;
	put32(packets + 4 + 16, down_next);
	on.last = now_ms;
}

static void
packets_up(void)
{
	for (uint32_t i = 0; i < 2; i++) {
		const uint8_t *w = packets + 0x1c00000 + 8 + 20 * i;

		while (le32(w + 12) != up_rear[i]) {
			const uint8_t *d = packets + (le32(w) - 0x20000000u) + 32 * up_rear[i];
			const uint8_t *p = packets + (le32(d + 8) - 0x20000000u);
			uint32_t n = le32(d) - 76;

			seen.up_packets++;
			seen.up_right = i == 1 && le32(d) == le32(d + 4) && (le32(d + 16) & 1) == 1 && d[21] == 0xb5 && n == 28 && p[0] == 0x45 && p[27] == 27;
			up_rear[i]++;
			put32(packets + 0x1c00000 + 8 + 20 * i + 16, up_rear[i]);
			if (n < 1500) {
				uint8_t back[1500];

				memcpy(back, p, n);
				back[27] = 72;
				packet_down(back, n);
			}
		}
	}
}

/* ---- its life ---- */

static void
goes_online(void)
{
	state = ONLINE;
	seen.onlines++;
	seen.last_online = now_ms;
	memset(&on, 0, sizeof(on));
	on.next_oem = now_ms + 300;
	on.last = now_ms;
	memset(up_rear, 0, sizeof(up_rear));
	down_next = 0;
	seen.channel = strstr(set.args, "s5400_sim=2") != NULL ? 0xf6 : 0xf5;
}

static void
hears_all(void)
{
	struct sit_head h;
	static struct sit_join raw, fmt;
	static uint8_t fmt_whole[1 << 16];

	raw.data = whole;
	fmt.data = fmt_whole;
	raw.most = fmt.most = sizeof(whole);
	while (sit_take(&q_fmt_in, frame, &h) == SIT_FRAME_READ) {
		seen.frames++;
		if (h.channel != seen.channel) {
			wrong("something on another channel");
		}
		if (sit_joined(&fmt, &h, frame + SIT_HEAD)) {
			asked(fmt_whole, fmt.length);
		}
	}
	while (sit_take(&q_raw_in, frame, &h) == SIT_FRAME_READ) {
		seen.frames++;
		if (!sit_joined(&raw, &h, frame + SIT_HEAD)) {
			continue;
		}
		if (h.channel == 0x29) {
			files(whole, raw.length);
		} else if (h.channel == 0xf0) {
			gps(whole, raw.length);
		} else {
			wrong("something on a channel that is not for it");
		}
	}
	if (!set.wild_rings) {                  /* (it has written over the words this side goes by) */
		packets_up();
	}
}

static void
lives(void)
{
	uint64_t age = now_ms - seen.last_online;

	if (!on.ready_said && age > 50) {
		on.ready_said = true;
		tells(2, 0x0803, NULL, 0, NULL, 0);
		files(NULL, 0);
	}
	if (on.file_step == 2 && age > 80) {
		files(NULL, 0);
	}
	if (now_ms >= on.next_oem && age > 300) {
		/* the second one, read as telephony by mistake, would be news of a radio that is on */
		static const uint8_t noise[3000] = { 0x11 }, news[12] = { 2, 0, 0x02, 0x08, 12, 0, 0, 0, 2 };

		says(0x81, noise, sizeof(noise));
		says(0x81, news, sizeof(news));
		seen.oem++;
		on.next_oem = now_ms + 5000;
	}
	if (set.chatters && on.ready_said && now_ms % 10 == 0) {
		uint8_t levels[100] = { 0x84, [2 + 4 * 16] = 97 };

		tells(2, 0x0906, NULL, 0, levels, sizeof(levels));
	}
	if (set.context_ends && !on.context_ended && age > 10000) {
		on.context_ended = true;
		tells(2, 0x0604, NULL, 0, "", 1);
	}
	if (set.wild) {
		/* anything at all where it may write */
		for (uint32_t i = 0; i < 3; i++) {
			shared[(i == 0 ? rnd() % 0x30 : i == 1 ? 0x2000 + rnd() % 0x1000 : 0x200000 + rnd() % 0x2000)] = (uint8_t)rnd();
		}
		if (rnd() % 50 == 0) {
			put32(shared + 16 + 16 * (rnd() % 2), rnd() % 0x1000);
		}
	}
	if (set.wild_rings) {
		packets[rnd() % 2 == 0 ? rnd() % 0x60 : 0x1000 + rnd() % 0x400] = (uint8_t)rnd();
		put32(packets + 4 + 20 * (rnd() % 4) + 16, rnd() % 5000);
		packets[0x1c00000 + rnd() % 0x40] = (uint8_t)rnd();
	}
	if (set.crash_at != 0 && age == set.crash_at + (seen.onlines - 1) * set.crash_every) {
		if (set.crash_by == 0) {
			set_level(ACTIVE, false);
		} else {
			put32(shared + S5400_TO_AP, SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_CRASH_EXIT);
		}
		state = DEAD;
	}
	if (set.sleeps) {
		bool wants = now_ms - on.last < 100 || (!link_up && level(AP_WAKES));      /* (asked for, or for itself) */

		seen.slept += level(WAKES_AP) && !wants;
		set_level(WAKES_AP, wants);
	}
}

void
modem_runs(void)
{
	if (!has_power()) {
		if (state != OFF) {
			state = OFF;
			set_level(WAKES_AP, false);
			set_level(ACTIVE, false);
		}
		return;
	}
	if (state == OFF) {
		gets_power();
	}
	if (later != 0 && now_ms >= later_at && mastering) {
		put32(bootinfo + 0x10, later);
		later = 0;
	}
	if (state == ASLEEP && now_ms - since > 60 && !set.no_wake) {
		set_level(WAKES_AP, true);
	}
	if (state == LOADING) {
		struct sit_head h;

		while (sit_take(&q_raw_in, frame, &h) == SIT_FRAME_READ) {
			if (h.channel != 0xf1 || h.left != 0) {
				wrong("the download in pieces, or beside it something else");
			}
			loads(frame + SIT_HEAD, h.length);
		}
	}
	if (state == STARTING && now_ms - since > 100 && !set.never_ready) {
		set_level(ACTIVE, true);
		put32(shared + S5400_TO_AP, SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_INIT_START);
		state = LAID_OUT;
		since = now_ms;
	}
	if (state == READY && now_ms - since > 50) {
		put32(shared + S5400_TO_AP, SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_PHONE_START);
		since = now_ms + 100000;
	}
	if (state == ONLINE) {
		lives();
	}
}

/* its doorbell */
void
modem_rung(uint32_t word)
{
	uint32_t bell = word & 0xffff, said_word = le32(shared + S5400_TO_CP);

	if ((word >> 16) != 1) {
		wrong("another word than the doorbell's");
	}
	if (!message_interrupts || !mastering || set.deaf_rom || set.bell_dead) {
		return;
	}
	if ((state == ROM || state == FIRST) && bell == S5400_BELL_MESSAGE && later == 0) {
		uint32_t at = state == ROM ? 0 : 0xb400, size = state == ROM ? 0xb400 : le32(file_modem + 32 + 20) - 0xb400;

		if (le32(bootinfo + 0x14) != 0xea410000u || le32(bootinfo + 0x18) != 0 || le32(bootinfo + 0x1c) != size ||
		    memcmp(shared + 0x10000, file_modem + le32(file_modem + 32 + 12) + at, size) != 0 || le32(shared) != S5400_MAGIC_BOOT) {
			wrong("a boot loader that is not the phone's own, or not where it is said to be");
			return;
		}
		later = state == ROM ? 0x3fff : 0xffff;
		later_at = now_ms + 40;
		state = state == ROM ? FIRST : SECOND;
	} else if (state == ASLEEP && bell == S5400_BELL_LINK) {
		if (link_speed != 0 || !level(AP_WAKES)) {
			wrong("its boot loader's link not at full speed, or not asked for with the line");
		}
		state = LOADING;
		part = part_at = 0;
		parts_right = true;
	} else if (state == LAID_OUT && bell == S5400_BELL_MESSAGE && said_word == (0xC0 | SIPC_CMD_PIF_INIT_DONE)) {
		if (!rings_right() || le32(shared + 0x70) != 0xa0 || le32(shared + 0x64) != 0x400000) {
			wrong("the packets' memory not laid out");
		}
		put32(shared + 0xa4, set.no_capability ? 0 : 7);
		state = READY;
		since = now_ms;
	} else if (state == READY && bell == S5400_BELL_MESSAGE && said_word == (0xC0 | SIPC_CMD_INIT_END)) {
		if (le32(shared) != SIPC_MAGIC_IPC || le32(shared + 4) != 1 || le32(shared + 0x80c) != 0 || (le32(shared + 0x808) >> 14 & 3) != 1) {
			wrong("told to begin with words that are not ready");
		}
		goes_online();
	} else if (state == ONLINE && bell == S5400_BELL_MESSAGE) {
		if ((said_word & 0xC0) != 0x80) {
			wrong("a control word that says nothing");
		}
		hears_all();
	}
}
