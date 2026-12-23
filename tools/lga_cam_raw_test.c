// SPDX-License-Identifier: MIT-0
/*
 * Raw frames of the Pixel 10's cameras, on a computer (tools/lga-cam-raw-test.sh, under the sanitizers): drivers/camera/lga's
 * hakios.lga_cam_shoot.h and everything below it against a model of the front end (resets, PHYs, hosts, one stream with its
 * writer, the picture generator, the SMMU), of the sensors' registers and of the phone's camera package. The model runs on
 * the driver's own waiting: a frame begins and ends when its time has come, and only when everything on its way is set as
 * the notes say. The PHY settings and the sensors' numbers are here a second time, as they stand in those notes.
 * The script then builds this against copies of the headers with one mistake in each, and each must make it fail.
 */
#include "hakios.lga_fe_judge.h"
#include "lga-cam-raw/model.h"

/* the notes' own text of a PHY's settings: "register=value" or "register=slow|fast", in hexadecimal, a letter for a group */
static const char dphy_first[] =
    "83028=30 83040=2F 873C8=444 873C0=1BFD 83044=233 83018=27 83098=1F4 83144=C 83148=833 83808=320 8380C=1B 83814=FE2F 83818=17EF 83820=105 "
    "83008=5 83900=26 83940=7 83804=99 87080=0 87084=400 8708C=43B6 87098=7000 87094=4000 87124=CC 87090=1A92 870AC=4 87100=DE 8711C=0 "
    "8301C=68|28 83020=50 83880=BF 8389C=1113 838A0=2026 83888=4B26 83890=A 83898=A 8388C=76|83 83884=3000 83894=0|1000 838A4=8000 "
    "84108=1000 84908=1001 85108=1000 A24=0 D100=163D 87118=9 A34=1002|1000 84128=2BD 84928=285 85128=2BD A2C=4 D200=1C D004=A|4 D108=0 "
    "D21C=1B06 D218=0 830AC=2 830B8=18 870A0=2599 8709C=7800 838D8=3 84140=18|1B X=18|1B 85140=18|1B A38=400A|4000 ";
static const char dphy_last[] =
    "83894=1133 A0C=110 A10=800 A00=100 D20C=27FF D210=FFFF D204=4009 D208=1A99 D224=0 D230=6 D214=0 D228=F D22C=1E ";
static const char cphy[] =
    "23028=30 23040=2F 273C8=444 273C0=1BFD 23044=233 23018=27 23098=1F4 23140=0 23144=C 23148=833 23808=320 2380C=1B 23814=FE2F 23818=17EF "
    "23820=105 23008=5 23900=26 23940=7 23804=99 27080=0 27084=400 27098=7000 27094=4000 2708C=43B6 27090=1A92 270AC=C 27100=4000 27118=89 "
    "L34=1000 L2C=0 230AC=802 230B8=8 2301C=68 2711C=155 23020=10 T108=0 238B0=213 230C0=3 230C4=26 230D4=26 230CC=A "
    "24108=1 24908=0 25108=1 25908=1 26108=0 T00=F0 270A0=2599 2709C=7800 238D8=B U08=5 U04=FFFB U00=164A T100=173D T200=67 L28=2BD L20=0 "
    "230C8=187 L38=4000 L24=0 ";

/* the text's settings against the log from *n on */
static bool
phy_is(const struct model *m, unsigned *n, const char *text, uint32_t add, bool fast, bool second)
{
	static const uint32_t a[] = { 0x84100, 0x84900, 0x85100, 0 }, d[] = { 0x8c000, 0x8c800, 0x8e000, 0 };
	static const uint32_t l[] = { 0x24100, 0x24900, 0x25100, 0x25900, 0x26100, 0 }, tt[] = { 0x34000, 0x34800, 0x35000, 0 };
	static const uint32_t u[] = { 0x24200, 0x24a00, 0x25200, 0 };
	while (*text != 0) {
		const uint32_t *group = NULL, one[] = { 0x84940, 0 };
		const char kind = *text;
		/* "D" begins no single register's number here, "A" neither */
		group = kind == 'A' ? a : kind == 'D' ? d : kind == 'L' ? l : kind == 'T' ? tt : kind == 'U' ? u : kind == 'X' ? one : NULL;
		char *at;
		uint32_t reg = kind == 'X' ? 0 : (uint32_t)strtoul(text + (group != NULL), &at, 16);
		at = kind == 'X' ? (char *)(uintptr_t)text + 1 : at;
		uint32_t v = (uint32_t)strtoul(at + 1, &at, 16);
		if (*at == '|') {
			const uint32_t other = (uint32_t)strtoul(at + 1, &at, 16);
			v = fast ? other : v;
		}
		if (kind == 'X' && second) {
			v = fast ? 3 : 0;
		}
		for (unsigned i = 0; i == 0 || (group != NULL && group[i] != 0); i++) {
			const uint32_t want = (group != NULL ? group[i] : 0) + reg + add;
			if (*n >= m->phys || m->phy[*n].at != want || m->phy[*n].value != v) {
				printf("     at %x: %x, wanted %x: %x\n", m->phy[*n].at, m->phy[*n].value, want, v);
				return false;
			}
			++*n;
		}
		text = at + 1;
	}
	return true;
}

static bool
skew_is(const struct model *m, unsigned *n, uint32_t add)
{
	/* the notes' list and rule, by hand */
	static const unsigned low[32] = { 4, 12, 20, 28, 35, 41, 48, 58, 69, 74, 80, 90, 101, 105, 114, 122, 133, 137, 144, 154, 164, 172, 180,
		                          188, 196, 204, 212, 220, 228, 236, 244, 252 };
	for (unsigned i = 0; i < 256; i++, ++*n) {
		unsigned v = 0x400 + (i % 128) / 32 * 0x100 + low[i % 32];
		if (i % 128 == 70) {
			v = 0x632;
		} else if (i % 128 == 101) {
			v = 0x72a;
		}
		if (*n >= m->phys || m->phy[*n].at != 0x87fc0 + add || m->phy[*n].value != v) {
			return false;
		}
	}
	return true;
}

static void
link_tests(void)
{
	struct bench t;
	static const struct { unsigned cam, link; uint32_t rate, add; bool fast; } on[] = {
		{ LGA_CAM_ULTRAWIDE, 4, 1106, 0, false }, { LGA_CAM_TELE, 6, 1665, 0x40000, true }, { LGA_CAM_FRONT, 6, 1665, 0x40000, true },
	};
	uint32_t state[2];
	for (unsigned i = 0; i < 3; i++) {
		unsigned n = 0;
		make(&t, on[i].cam, 33000);
		CHECK(lga_cam_mode(on[i].cam)->link == on[i].link && lga_cam_mode(on[i].cam)->rate == on[i].rate, "a camera's link and rate");
		CHECK(lga_cam_link_up(&t.fe, lga_cam_link_part(on[i].link), on[i].rate, 0, 0x2b) == NULL && link_runs(&t.m, on[i].link, false), "a D-PHY link up");
		CHECK(phy_is(&t.m, &n, dphy_first, on[i].add, on[i].fast, false) && skew_is(&t.m, &n, on[i].add) &&
		    phy_is(&t.m, &n, dphy_last, on[i].add, on[i].fast, false), "its first PHY as noted, in order");
		CHECK(phy_is(&t.m, &n, dphy_first, on[i].add + 0x20000, on[i].fast, true) && skew_is(&t.m, &n, on[i].add + 0x20000) &&
		    phy_is(&t.m, &n, dphy_last, on[i].add + 0x20000, on[i].fast, true) && n == t.m.phys, "and its second");
		CHECK(lga_cam_link_rests(&t.fe, lga_cam_link_part(on[i].link), state) && state[0] == 0x131 && state[1] == 0x31, "its lanes at rest");
		*R(&t.m, LINKS + (on[i].link == 4 ? 0xb8008 : 0xf8008)) = 1;
		CHECK(!lga_cam_link_rests(&t.fe, lga_cam_link_part(on[i].link), state), "a lane that is not");
		*R(&t.m, LINKS + (on[i].link == 4 ? 0xb8008 : 0xf8008)) = 0x31;
		*R(&t.m, LINKS + (on[i].link == 4 ? 0x98008 : 0xd8008)) = 1;
		CHECK(!lga_cam_link_rests(&t.fe, lga_cam_link_part(on[i].link), state), "or one of the other PHY's");
		lga_cam_link_down(&t.fe, lga_cam_link_part(on[i].link));
		CHECK((*R(&t.m, LINKS + (on[i].link == 4 ? 0x98000 : 0xd8000)) & 3) == 0 && (*R(&t.m, LINKS + (on[i].link == 4 ? 0xb8000 : 0xf8000)) & 3) == 0 &&
		    *R(&t.m, LINKS + (on[i].link == 4 ? 0xbc00c : 0xfc00c)) == 0, "down again");
		CHECK(t.fe.stray == 0 && t.m.bad == 0, "nothing written elsewhere");
		end(&t);
	}
	unsigned n = 0;
	make(&t, LGA_CAM_MAIN, 33000);
	CHECK(lga_cam_link_up(&t.fe, lga_cam_link_part(1), 2740, 0, 0x2b) == NULL && link_runs(&t.m, 1, true), "the C-PHY link up");
	CHECK(phy_is(&t.m, &n, cphy, 0, false, false) && n == t.m.phys, "its PHY as noted, in order");
	CHECK(lga_cam_link_rests(&t.fe, lga_cam_link_part(1), state) && state[0] == 0x11 && state[1] == 0, "its trios at rest");
	CHECK(IS(lga_cam_link_up(&t.fe, lga_cam_link_part(1), 2000, 0, 0x2b), "no settings are known for a camera link at that rate"), "another C-PHY rate refused");
	CHECK(lga_cam_link_up(&t.fe, lga_cam_link_part(4), 1800, 0, 0x2b) != NULL, "a D-PHY rate that is not known refused");
	CHECK(lga_dphy_rate(1500) == 0x76 && lga_dphy_rate(1501) == 0 && lga_dphy_rate(1665) == 0x83 && lga_dphy_rate(2021) == 0x9e && lga_dphy_rate(0) == 0,
	    "the rates that are known");
	CHECK(lga_cam_link_part(0) == NULL && lga_cam_link_part(5) == NULL, "no other links");
	t.m.dead_phy = true;
	CHECK(IS(lga_cam_link_up(&t.fe, lga_cam_link_part(4), 1106, 0, 0x2b), "a PHY of the camera's link did not get ready") &&
	    (*R(&t.m, LINKS + 0x98000) & 3) == 0 && *R(&t.m, LINKS + 0xbc00c) == 0, "a PHY that does not start: down again");
	end(&t);
}

static void
front_end_tests(void)
{
	struct bench t;
	uint32_t gbpa;
	make(&t, LGA_CAM_ULTRAWIDE, 33000);
	CHECK(lga_fe_open(&t.fe) == NULL && t.m.resets == 6 && *R(&t.m, 0xc41010) == 1 && *R(&t.m, 0xc41000) == 0x46 && *R(&t.m, 0xc41004) == 0x111, "reset and open");
	for (unsigned i = 0; i < 8; i++) {
		static const uint32_t host[8] = { 0x3c000, 0x3d000, 0x7c000, 0x7d000, 0xbc000, 0xbd000, 0xfc000, 0xfd000 };
		CHECK(*R(&t.m, LINKS + 0x18000 + i * 0x20000) == 0x700 && *R(&t.m, LINKS + host[i] + 0x824) == 1 && *R(&t.m, LINKS + host[i] + 0x10) == 3 &&
		    *R(&t.m, LINKS + host[i] + 0xc) == 1, "each PHY held, each host reset");
	}
	CHECK(lga_fe_close(&t.fe) == NULL && t.m.resets == 12 && *R(&t.m, 0xc41010) == 0, "closed");
	t.m.stuck_unit = true;
	CHECK(IS(lga_fe_open(&t.fe), "a unit behind the cameras' receiver did not finish its reset") && *R(&t.m, 0xc41010) == 0, "a unit that hangs");
	t.m.stuck_unit = false;
	t.m.stuck_csis = true;
	CHECK(IS(lga_fe_open(&t.fe), "the cameras' receiver did not finish its reset"), "a receiver that hangs");

	CHECK(lga_fe_smmu(&t.fe, &gbpa) == LGA_FE_SMMU_PASSES && lga_fe_smmu_pass(&t.fe) != NULL && t.m.open_smmu == 0, "an SMMU that passes left alone");
	*R(&t.m, 0xd00044) = 0x00101234;
	CHECK(lga_fe_smmu(&t.fe, &gbpa) == LGA_FE_SMMU_REFUSES && gbpa == 0x00101234, "one that refuses");
	CHECK(lga_fe_smmu_pass(&t.fe) == NULL && *R(&t.m, 0xd00044) == 0x00001234 && t.m.open_smmu == 1, "opened, its other bits kept");
	*R(&t.m, 0xd00044) = 1u << 20;
	*R(&t.m, 0xd00024) = 1;
	CHECK(lga_fe_smmu(&t.fe, &gbpa) == LGA_FE_SMMU_TRANSLATES && lga_fe_smmu_pass(&t.fe) != NULL && t.m.open_smmu == 1, "one that translates left alone");
	*R(&t.m, 0xd00024) = 0;
	t.m.smmu_stuck = true;
	CHECK(IS(lga_fe_smmu_pass(&t.fe), "the cameras' SMMU did not open"), "one that does not take it");
	t.m.smmu_stuck = false;
	*R(&t.m, 0xd00020) = *R(&t.m, 0xd00044) = ~0u;
	CHECK(t.m.bad == 0, "only that register of it written");

	unsigned allowed = 0;
	for (uint32_t at = 0; at < LGA_FE_SIZE; at += 4) {
		allowed += lga_fe_may_write(at);
	}
	CHECK(allowed == (0x100000 + 0x40 + 0x10a0 + 0x7000 + 0x700 + 0x50000 + 0x14) / 4 && !lga_fe_may_write(0xd00044) && !lga_fe_may_write(0xa40001), "the registers this driver may write");
	t.fe.stray = 0;
	lga_fe_put(&t.fe, 0x19aa4, 1);
	CHECK(t.fe.stray == 0x19aa4 && *R(&t.m, 0x19aa4) == 0, "any other left out, and remembered");
	end(&t);
}

static void
picture_tests(void)
{
	static const uint16_t colour[4] = { 100, 300, 500, 900 };
	struct bench t;
	unsigned slot = 9;
	uint64_t n = 99;
	make(&t, LGA_CAM_ULTRAWIDE, 33000);
	for (uint32_t k = 0; k < SLOTS * t.m.place_words; k++) {
		t.m.place[k % SLOTS][k / SLOTS] = LGA_FE_BEFORE;
	}
	CHECK(lga_fe_open(&t.fe) == NULL, "open");
	lga_cam_shape(&t.ring, lga_cam_mode(LGA_CAM_ULTRAWIDE), 0xffff, 0xffff);
	struct lga_fe_judged none = lga_fe_judge(t.m.place[0], 8416, 4208, 3120);
	CHECK(none.untouched == 3120 && none.shift == -1, "a place nothing was written to");
	CHECK(t.ring.out.stride == 8416 && t.ring.out.width == 4208 && t.ring.out.height == 3120 && t.ring.out.x == 0, "the whole picture's shape");
	CHECK(lga_cam_picture_start(&t.ring, colour) == NULL, "the generator started");
	for (unsigned i = 0; i < 5; i++) {
		CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n == i && slot == i % 3, "one frame after another, each in its place");
	}
	CHECK(t.ring.lost == 0 && t.ring.errors == 0 && t.m.late == 0, "none lost, none late");
	struct lga_fe_judged j = lga_fe_judge(t.m.place[slot], 8416, 4208, 3120);
	CHECK(lga_fe_judge_flat(&j, colour) && j.shift == 0 && j.untouched == 0, "the four colours, everywhere");
	for (uint32_t i = 0; i < t.m.place_words; i++) {
		t.m.place[slot][i] = (uint16_t)(t.m.place[slot][i] << 6);
	}
	j = lga_fe_judge(t.m.place[slot], 8416, 4208, 3120);
	CHECK(lga_fe_judge_flat(&j, colour) && j.shift == 6, "and with the ten bits at the top");
	t.m.place[slot][8416 / 2 * 7 + 5]++;
	j = lga_fe_judge(t.m.place[slot], 8416, 4208, 3120);
	CHECK(!lga_fe_judge_flat(&j, colour) && j.shift == -1, "one wrong sample seen");
	CHECK(lga_cam_picture_stop(&t.ring) == NULL && *R(&t.m, 0xa47084) == 0 && *R(&t.m, 0xa4707c) == 0 && *R(&t.m, S0 + 0x40) == 0 && *R(&t.m, S0 + 0x854) == 0, "stopped");
	uint64_t frames = t.m.frames;
	wait_us(&t.m, 200000);
	CHECK(t.m.frames == frames && t.fe.stray == 0 && t.m.bad == 0, "and nothing comes after");

	/* the middle of it only */
	lga_cam_shape(&t.ring, lga_cam_mode(LGA_CAM_ULTRAWIDE), 4032, 3024);
	CHECK(t.ring.out.x == 88 && t.ring.out.y == 48 && t.ring.out.stride == 8064, "a part's shape, from an even place");
	t.m.frame_at = 0;
	CHECK(lga_cam_picture_start(&t.ring, colour) == NULL && lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n == 0, "a part of it");
	j = lga_fe_judge(t.m.place[slot], 8064, 4032, 3024);
	CHECK(lga_fe_judge_flat(&j, colour), "the colours in their places");
	CHECK(t.m.crop == 1 && t.m.crop_size == (4032 | 3024u << 16) && t.m.crop_at == (88 | 48u << 16), "and only that part stored");

	/* a frame the writer leaves out, and a look that comes late */
	t.m.skip = 2;
	CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n == 1, "the next");
	CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n == 3 && slot == 0 && t.ring.lost == 1, "one left out is counted, the next is in its place");
	wait_us(&t.m, 70000);
	CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n >= 4 && t.m.late > 0 && t.ring.errors != 0, "nothing armed in time: late, and said");
	CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && slot == n % 3, "and in step again");

	/* a writer that hangs */
	wait_us(&t.m, 20000);
	t.m.stuck_writer = true;
	lga_cam_frame(&t.ring, 300, &slot, &n);
	*R(&t.m, S0 + 0x854) = 1;
	CHECK(lga_cam_picture_stop(&t.ring) == NULL && *R(&t.m, 0xa4708c) == 1 && *R(&t.m, S0 + 0x40) == 0, "given up when it hangs");
	*R(&t.m, S0 + 0x854) = 1;
	t.m.stuck_abort = true;
	CHECK(IS(lga_fe_stream_off(&t.fe, 0), "the receiver's writer did not stop") && *R(&t.m, 0xa4707c) == 0, "and said when that does not help");
	end(&t);

	/* what is refused before anything is written */
	make(&t, LGA_CAM_ULTRAWIDE, 33000);
	lga_cam_shape(&t.ring, lga_cam_mode(LGA_CAM_ULTRAWIDE), 0xffff, 0xffff);
	const struct lga_fe_ring good = t.ring;
	static const char far[] = "the receiver cannot reach that memory", line[] = "a line of the picture does not fit its place";
	t.ring.address[2] = 0x1000000000ULL - 0x100000;
	CHECK(IS(lga_fe_ring_start(&t.ring), far), "memory it cannot reach");
	t.ring = good;
	t.ring.address[1] += 16;
	CHECK(IS(lga_fe_ring_start(&t.ring), far), "... or not aligned");
	t.ring = good;
	t.ring.address[1] = 0;
	CHECK(IS(lga_fe_ring_start(&t.ring), far), "... or none");
	t.ring = good;
	t.ring.record[2] += 32;
	CHECK(IS(lga_fe_ring_start(&t.ring), far), "a record across two");
	t.ring = good;
	t.ring.out.stride = 8416 - 32;
	CHECK(IS(lga_fe_ring_start(&t.ring), line), "a line too short");
	t.ring.out.stride = 8420;
	CHECK(IS(lga_fe_ring_start(&t.ring), line), "a line not a multiple of 32");
	t.ring = good;
	t.ring.out.x = 2;
	CHECK(IS(lga_fe_ring_start(&t.ring), "that part of the picture is not in it"), "a part that runs over the edge");
	t.ring = good;
	t.ring.out.y = 2;
	CHECK(IS(lga_fe_ring_start(&t.ring), "that part of the picture is not in it"), "... or the lower one");
	t.ring = good;
	t.ring.out.width -= 3;
	CHECK(IS(lga_fe_ring_start(&t.ring), "that part of the picture is not in it"), "an odd one");
	t.ring = good;
	t.ring.slots = 1;
	CHECK(IS(lga_fe_ring_start(&t.ring), "the frames need two to four places"), "one place alone");
	t.ring = good;
	t.ring.stream = 7;
	CHECK(lga_fe_ring_start(&t.ring) != NULL, "a stream there is not");
	CHECK(*R(&t.m, 0xa4707c) == 0 && t.m.frames == 0, "nothing was started");
	end(&t);
}

/* a list as the phone has it: the known pairs, others between them */
static uint8_t *
list(const struct lga_cam_table *t, uint32_t *bytes)
{
	const uint32_t all = (uint32_t)t->before + t->pairs;
	uint8_t *p = calloc(all, 16);
	*bytes = all * 16;
	for (uint32_t i = 0; i < all; i++) {
		uint64_t v[2] = { 0x8000 + 2 * (i % 0x1000), i & 0xffff };
		if (i >= t->before && i - t->before < t->keys) {
			const struct lga_cam_pair *k = &t->first[i - t->before];
			v[0] = k->reg == LGA_CAM_PAIR_WAIT ? ~0ULL : k->reg;
			v[1] = k->value;
		} else if (i == all - 1) {
			v[0] = t->last.reg;
			v[1] = t->last.value;
		} else if (i == 0) {
			v[0] = 0xfcfc;                  /* what lies before goes to the public page */
			v[1] = 0x4000;
		}
		memcpy(p + i * 16, v, 16);
	}
	return p;
}

static void
camera_tests(void)
{
	/* the notes: what each sensor sends, its link's rate from its own clocks, its frames a second */
	static const struct { unsigned w, h, fps; } sends[LGA_CAMS] = { { 4000, 3000, 30 }, { 4208, 3120, 30 }, { 3976, 2736, 30 }, { 3840, 2736, 30 } };
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		const struct lga_cam_mode *mode = lga_cam_mode(cam);
		struct bench t;
		struct lga_cam_exposure e = lga_cam_exposure_for(mode, mode->frame_lines / 2, 0x400);
		uint32_t bytes = 0;
		uint8_t *table = mode->table != NULL ? list(mode->table, &bytes) : NULL;
		unsigned slot;
		uint64_t n;
		CHECK(mode->width == sends[cam].w && mode->height == sends[cam].h, "a camera's size");
		const uint64_t frame_ns = (uint64_t)lga_cam_line_ns(mode) * mode->frame_lines;
		CHECK(frame_ns > 33000000 && frame_ns < 33500000, "thirty frames a second");
		make(&t, cam, (uint32_t)(frame_ns / 1000));
		struct model *m = &t.m;
		struct lga_cam_shoot s = { .board = &t.board, .part = lga_cam_part(cam), .mode = mode, .ring = &t.ring };
		CHECK(lga_fe_open(&t.fe) == NULL, "open");
		lga_cam_shape(&t.ring, mode, 0xffff, 0xffff);
		CHECK(lga_cam_start(&s, table, &e) == NULL && s.rested && m->order_bad == 0 && m->held_writes == 3 && !m->held, "a camera started");
		for (unsigned i = 0; i < 4; i++) {
			CHECK(lga_cam_frame(&t.ring, 300, &slot, &n) == NULL && n == i, "its frames");
		}
		const uint32_t stride = t.ring.out.stride / 2, last = mode->height - 1u;
		CHECK(m->place[slot][0] == 0 && m->place[slot][mode->width - 1] == ((mode->width - 1) & 0x3ff) && m->place[slot][stride] == 3 &&
		    m->place[slot][last * stride] == ((3 * last) & 0x3ff), "each line where it belongs");
		CHECK(t.ring.lost == 0 && m->late == 0 && t.ring.errors == 0, "none lost");
		if (cam == LGA_CAM_ULTRAWIDE) {
			CHECK(24576 / 3 * sensor_word(m, 0x030e) / 1000 == 1105 && m->pub[0x030d] == 3 && m->pub[0x030b] == 1 && m->pub[0x0114] == 3 &&
			    sensor_word(m, 0x0820) == 4423 && m->pub[0x0136] == 0x18 && m->pub[0x0137] == 0x93 && m->pub[0x4109] == 7 && m->pub[0x45c7] == 0xcc &&
			    sensor_word(m, 0x0816) == 295 && sensor_word(m, 0x3122) == 0x77 && m->pub[0x0112] == 10 && sensor_word(m, 0x0348) == 4207 &&
			    sensor_word(m, 0x034a) == 3119 && sensor_word(m, 0x0342) == 5192, "the ultra-wide's mode");
			unsigned wide = 0;
			for (unsigned i = 24; i < mode->nwords; i++) {
				wide += lga_cam_words_wide[i].bytes;
			}
			CHECK(wide == 66, "its 66 bytes, after the 24 of the first settings");
			CHECK(sensor_word(m, 0x0202) == 1604 && sensor_word(m, 0x0204) == 768 && sensor_word(m, 0x020e) == 256, "its exposure, at 4x");
		} else if (cam != LGA_CAM_MAIN) {
			unsigned writes = 0;
			for (unsigned i = 0; i < mode->nwords; i++) {
				writes += mode->words[i].count;
			}
			CHECK(writes == (cam == LGA_CAM_FRONT ? 105u : 108u), "as many writes as stock's");
			CHECK(24576 / m->pub[0x030e] * m->pub[0x0310] / 1000 == 1665 && m->pub[0x0114] == 0x0301 && m->pub[0x0136] == 0x1894 && m->pub[0x6000] == 0x85 &&
			    m->pub[0x6214] == 0x7970 && m->pub[0x0306] == 247 && m->pub[0x0814] == 0x1605 && m->pub[0x0b80] == 0x0100, "a 3J1's public settings");
			CHECK(m->priv[0x0d9c] == 0xa && m->priv[0x3d32] == 0x130 && m->priv[0x5a40] == 0x100 && m->priv[0x0ee2] == (cam == LGA_CAM_TELE ? 0x10 : 0xa7) &&
			    m->priv[0x5b7e] == (cam == LGA_CAM_TELE ? 0x50 : 0) && m->priv[0x0114] == 0, "and its maker's own, on their page");
			CHECK(m->pub[0x0348] - m->pub[0x0344] + 1 == 2 * mode->width + (cam == LGA_CAM_TELE ? 16 : 0), "columns count twice");
			CHECK(m->pub[0x0202] == mode->frame_lines / 2 && m->pub[0x0204] == 128 && m->pub[0x020e] == 256, "its exposure, at 4x");
		} else {
			CHECK(m->pub[0x0202] == 4660 && m->pub[0x0204] == 128 && m->pub[0x8002] == 1, "the main's: the mode after the first settings, on its page");
		}
		CHECK(lga_cam_stop(&s) == NULL && !m->streams && *R(m, 0xa4707c) == 0, "and stopped");
		const uint32_t host = LINKS + (mode->link == 1 ? 0x3d000 : mode->link == 4 ? 0xbc000 : 0xfc000);
		const uint32_t phy = LINKS + (mode->link == 1 ? 0x38000 : mode->link == 4 ? 0x98000 : 0xd8000);
		CHECK(*R(m, host + 0x00c) == 0 && (*R(m, phy) & 3) == 0, "and its link down");
		CHECK(m->bad == 0 && t.fe.stray == 0, "nothing else written");
		end(&t);

		/* every message failing in turn, a few of them for the long lists */
		const unsigned all = m->messages;
		for (unsigned f = 1; f < all; f += all > 200 ? all / 23 : 1) {
			make(&t, cam, 33000);
			t.m.fail_message = f;
			s.ring = &t.ring;
			(void)lga_fe_open(&t.fe);
			lga_cam_shape(&t.ring, mode, 0xffff, 0xffff);
			CHECK(IS(lga_cam_start(&s, table, &e), "planned") && *R(&t.m, 0xa4707c) == 0 && !t.m.streams &&
			    (!t.m.held || t.m.failed_reg == 0x0104), "a message that fails: nothing left running");
			end(&t);
		}
		if (mode->table != NULL) {
			make(&t, cam, 33000);
			s.ring = &t.ring;
			CHECK(IS(lga_cam_start(&s, NULL, &e), "the sensor needs its settings from the phone's /vendor") && t.m.messages == 0, "no list: nothing sent");
			table[bytes - 8]++;
			CHECK(IS(lga_cam_start(&s, table, &e), "a sensor's settings do not end where they should") && t.m.messages == 0, "a wrong list: nothing sent");
			end(&t);
		}
		free(table);
	}

	/* the flat colours, and a sensor that sends nothing */
	struct bench t;
	const struct lga_cam_mode *mode = lga_cam_mode(LGA_CAM_ULTRAWIDE);
	const struct lga_cam_exposure e = lga_cam_exposure_for(mode, 1000, 0x100);
	unsigned slot;
	uint64_t n;
	make(&t, LGA_CAM_ULTRAWIDE, 33000);
	struct lga_cam_shoot s = { .board = &t.board, .part = lga_cam_part(LGA_CAM_ULTRAWIDE), .mode = mode, .ring = &t.ring, .test = true };
	lga_cam_shape(&t.ring, mode, 0xffff, 0xffff);
	CHECK(lga_cam_start(&s, NULL, &e) == NULL && sensor_word(&t.m, 0x0600) == 1 && sensor_word(&t.m, 0x0602) == 0x300 && sensor_word(&t.m, 0x0604) == 0x200 &&
	    sensor_word(&t.m, 0x0606) == 0x100 && sensor_word(&t.m, 0x0608) == 0x180, "the sensor's flat colours");
	CHECK(IS(lga_cam_frame(&t.ring, 300, &slot, &n), "no frame arrived"), "a receiver that was not opened gets nothing, and says so");
	end(&t);
}

static void
exposure_tests(void)
{
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		const struct lga_cam_mode *m = lga_cam_mode(cam);
		bool within = true, near = true, rises = true;
		uint32_t before = 0;
		for (uint32_t gain = 0; gain < 0x8000; gain += 7) {
			const struct lga_cam_exposure e = lga_cam_exposure_for(m, 1000, gain);
			const uint32_t is = e.again * e.dgain / 0x100, most = m->again_most * (m->dgain_most >> 8);
			const uint32_t want = gain < 0x100 ? 0x100 : gain > most ? most : gain;
			within = within && e.again >= 0x100 && e.again <= m->again_most && e.dgain >= 0x100 && e.dgain <= m->dgain_most;
			near = near && is <= want && is + is / 50 + 2 >= want;
			rises = rises && is + 2 >= before;
			before = is;
		}
		CHECK(within, "a gain inside the sensor's limits");
		CHECK(near && rises, "and what was asked, within two in a hundred");
		struct lga_cam_exposure e = lga_cam_exposure_for(m, 0, 0x100);
		CHECK(e.lines == m->least_lines && e.frame_lines == m->frame_lines, "the shortest exposure");
		e = lga_cam_exposure_for(m, m->frame_lines, 0x100);
		CHECK(e.lines == m->frame_lines && e.frame_lines == m->frame_lines + m->margin, "a longer one makes the frame longer");
		e = lga_cam_exposure_for(m, 1u << 20, 0x100);
		CHECK(e.lines + m->margin == 0xffff && e.frame_lines == 0xffff, "the longest");
	}
	CHECK(lga_cam_again_reg(lga_cam_mode(1), 0x100) == 0 && lga_cam_again_reg(lga_cam_mode(1), 0x200) == 512 && lga_cam_again_reg(lga_cam_mode(1), 0x1000) == 960,
	    "the Sony's gain, by hand");
	CHECK(lga_cam_again_reg(lga_cam_mode(0), 0x100) == 32 && lga_cam_again_reg(lga_cam_mode(0), 0x4000) == 2048, "the Samsung's");
}

struct file {
	const uint8_t *bytes;
	uint64_t size;
	unsigned reads, fail_at, bad;
};

static int
part(void *ctx, uint64_t at, uint8_t *to, uint32_t length, uint64_t *size)
{
	struct file *f = ctx;
	*size = f->size;
	if (++f->reads == f->fail_at) {
		return EIO;
	}
	if (length != 0 && (at % 4096 != 0 || at > f->size || length > f->size - at)) {
		f->bad++;
		return EINVAL;
	}
	if (length != 0) {
		memcpy(to, f->bytes + at, length);
	}
	return 0;
}

static void
search_tests(void)
{
	const struct lga_cam_table *t = &lga_cam_table_gn8;
	uint32_t bytes;
	uint8_t *l = list(t, &bytes);
	const uint64_t size = 1 << 20;
	uint8_t *file = malloc(size), *buffer = malloc(64 << 10), *found = malloc(bytes);
	/* across the pieces' edges, at their beginnings, at the very start and the very end */
	const uint64_t places[] = { 0, 8, 0x1000, 0x10000 - 0x1880 - 24, 0xf000 - 0x1880 - 8, 0xf000 - 0x1880, 0x54328, size - bytes };
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		for (uint64_t k = 0; k < size; k++) {
			file[k] = (uint8_t)(k * 2654435761u >> 13);
		}
		memcpy(file + places[i], l, bytes);
		struct file f = { file, size, 0, 0, 0 };
		struct lga_cam_search s = { .part = part, .ctx = &f, .want = t, .buffer = buffer, .buffer_bytes = 64 << 10, .align = 4096, .table = found };
		memset(found, 0, bytes);
		CHECK(lga_cam_search(&s) == NULL && s.found == places[i] && memcmp(found, l, bytes) == 0 && f.bad == 0, "a list found, wherever it lies");
		const unsigned reads = f.reads;
		for (unsigned r = 1; r <= reads; r += reads > 6 ? reads / 5 : 1) {
			f.reads = 0;
			f.fail_at = r;
			CHECK(lga_cam_search(&s) != NULL, "a read that fails");
		}
		f.fail_at = 0;
		s.want = &lga_cam_table_front;
		CHECK(IS(lga_cam_search(&s), "a sensor's settings are not in the phone's camera package"), "another list is not there");
		s.want = t;
		file[places[i] + bytes - 16]++;
		CHECK(IS(lga_cam_search(&s), "a sensor's settings do not end where they should"), "an update that changed its length");
		file[places[i] + bytes - 16]--;
		file[places[i] + 16 * 1000 + 3] = 1;
		CHECK(IS(lga_cam_search(&s), "a sensor's settings have something else among them"), "something else among them");
	}
	struct file cut = { file, size - 8, 0, 0, 0 };
	struct lga_cam_search s = { .part = part, .ctx = &cut, .want = t, .buffer = buffer, .buffer_bytes = 64 << 10, .align = 4096, .table = found };
	CHECK(IS(lga_cam_search(&s), "a sensor's settings run over the end of the package") && cut.bad == 0, "a file cut short");
	struct lga_cam_pair p;
	uint8_t w[16];
	memset(w, 0xff, 8);
	memset(w + 8, 0, 8);
	CHECK(lga_cam_table_pair(w, &p) && p.reg == LGA_CAM_PAIR_WAIT && p.value == 0, "a wait");
	w[11] = 1;
	CHECK(!lga_cam_table_pair(w, &p), "one that is far too long");
	CHECK(lga_cam_table_gn8.before + lga_cam_table_gn8.pairs == 392 + 5397 && lga_cam_table_tele.pairs == 371 && lga_cam_table_front.pairs == 364, "the lists' lengths");
	free(l);
	free(file);
	free(buffer);
	free(found);
}

static void
map_test(void)
{
	static uint16_t picture[200 * 160];
	uint16_t map[LGA_FE_MAP_Y][LGA_FE_MAP_X];
	for (unsigned y = 0; y < 160; y++) {
		for (unsigned x = 0; x < 200; x++) {
			picture[y * 200 + x] = (uint16_t)((x < 100 ? 10 : 20) << 6);
		}
	}
	lga_fe_map(picture, 400, 192, 160, 6, map);
	CHECK(map[0][0] == 10 && map[5][0] == 10 && map[0][7] == 20 && map[5][7] == 20, "the patches where they are");
}

int
main(void)
{
	link_tests();
	front_end_tests();
	picture_tests();
	camera_tests();
	exposure_tests();
	search_tests();
	map_test();
	printf("lga_cam_raw_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
