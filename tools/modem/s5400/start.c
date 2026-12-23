// SPDX-License-Identifier: MIT-0
/*
 * What the modem is started with: the steps and the lines (hakios.s5400_plan.h), the image's table and the download's words
 * (hakios.s5400_image.h), the board and the hand-over block (hakios.s5400_board.h), the row of the radio list
 * (hakios.s5400_row.h). Every byte here is made up; the fields that are a phone's own hold a pattern no phone has. Part of
 * tools/modem/s5400-codec-test.sh.
 */
#include "check.h"
#include "hakios.s5400_plan.h"
#include "hakios.s5400_image.h"
#include "hakios.s5400_row.h"

static void
plan(void)
{
	struct s5400_plan p;
	bool now[S5400_LINES] = { false };

	CHECK(!s5400_plan(0, &p) && !s5400_plan(9, &p), "no step 0, no step 9");
	CHECK(s5400_plan(1, &p) && !p.files && !p.power && !p.image && !p.load && !p.stay && !p.gnss && !p.radio, "1 looks");
	CHECK(s5400_plan(2, &p) && p.files && !p.power, "2 reads the files and drives nothing");
	CHECK(s5400_plan(3, &p) && p.power && !p.image, "3 gives power and no code");
	CHECK(s5400_plan(7, &p) && p.gnss && !p.radio, "7 is without the radio");
	CHECK(s5400_plan(8, &p) && p.radio && p.stay, "8 is everything");
	/* off: every reset held and no power; on: power before the resets go, and the modem's last */
	for (uint32_t i = 0; i < S5400_OFF_STEPS; i++) {
		now[s5400_lines_off[i].line] = s5400_lines_off[i].high;
		CHECK(s5400_lines_off[i].line < S5400_LINES_DRIVEN, "a line of ours");
		CHECK(s5400_lines_off[i].line != S5400_CP_PWR_ON || (!now[S5400_NRESET] && !now[S5400_CP_WRST_N]), "in reset before its power goes");
	}
	CHECK(!now[S5400_CP_PWR_ON] && !now[S5400_NRESET] && !now[S5400_CP_WRST_N] && !now[S5400_PM_WRST_N] && !now[S5400_AP_WAKES_CP], "off is off");
	for (uint32_t i = 0; i < S5400_ON_STEPS; i++) {
		CHECK(s5400_lines_on[i].high && !now[s5400_lines_on[i].line], "each line once");
		now[s5400_lines_on[i].line] = true;
		CHECK(s5400_lines_on[i].line != S5400_NRESET || now[S5400_CP_PWR_ON], "power before its reset ends");
	}
	CHECK(now[S5400_CP_PWR_ON] && now[S5400_NRESET] && now[S5400_CP_WRST_N] && now[S5400_PM_WRST_N], "on is on");
}

static uint8_t head[S5400_TABLE_READ];

static void
entry(uint32_t i, const char *name, uint32_t at, uint32_t size, uint32_t crc, uint32_t number)
{
	uint8_t *e = head + 32 * i;

	memset(e, 0, 32);
	memcpy(e, name, strlen(name));
	put32(e + 12, at);
	put32(e + 20, size);
	put32(e + 24, crc);
	put32(e + 28, number);
}

static void
table(void)
{
	memset(head, 0, sizeof(head));
	entry(0, "TOC", 0, 512, 0x11, 7);
	entry(1, "BOOT", 0x200, 0x15000, 0x22, 1);
	entry(2, "MAIN", 0x16000, 0x100000, 0x33, 2);
	entry(3, "PSP", 0x120000, 0x1000, 0x44, 3);
	entry(4, "NV_NORM", 0, 0x2000, 0, 4);
	entry(5, "NV_PROT", 0, 0x1000, 0, 5);
	entry(6, "RF_CFG", 0, 0x3000, 0, 9);            /* (one entry's own number is wrong in the phone's too) */
	entry(7, "REPLAY", 0, 0x800, 0, 7);
	entry(8, "BUILD", 0x130000, 100, 0x55, 8);
}

static void
image(void)
{
	static const enum s5400_from from[] = { 0, S5400_FROM_IMAGE, S5400_FROM_IMAGE, S5400_FROM_IMAGE, S5400_FROM_NV, S5400_FROM_NV_PROTECTED,
		S5400_FROM_RF, S5400_FROM_ZEROS };
	struct s5400_image im;
	struct s5400_part p;
	uint8_t h[S5400_DATA_HEAD];
	bool right = true;

	table();
	CHECK(s5400_image_read(head, 0x140000, &im) == NULL && im.entries == 8 && im.last == 7 && im.boot_at == 0x200 && im.boot_size == 0x15000, "the table");
	for (uint32_t n = 1; n <= 7; n++) {
		right = right && s5400_image_part(&im, n, &p) == NULL && p.from == from[n] && p.sum == (n == 2);
	}
	CHECK(right, "each part from its place, a checksum after MAIN alone");
	CHECK(s5400_image_part(&im, 1, &p) == NULL && p.at == 0 && p.size == 512, "the first is the table itself, not the boot loader again");
	CHECK(s5400_image_part(&im, 2, &p) == NULL && p.at == 0x16000 && p.size == 0x100000 && p.crc == 0x33, "MAIN, its checksum as it is");
	CHECK(s5400_image_part(&im, 0, &p) != NULL && s5400_image_part(&im, 8, &p) != NULL, "what the count does not name is not sent");
#define BENT(line, what) do { \
		table(); \
		line; \
		CHECK(s5400_image_read(head, 0x140000, &im) != NULL, what); \
	} while (0)
	BENT(put32(head + 28, 9), "a count past the table");
	BENT(put32(head + 28, 30), "far past it");
	BENT(put32(head + 28, 0xffffffff), "a count that runs over");
	BENT(put32(head + 64 + 20, 0), "an empty part");
	BENT(head[0] = 'X', "no table");
	BENT(head[32] = 'X', "another modem's");
	BENT(put32(head + 32 + 20, 0xb400), "a boot loader of one piece");
	BENT(put32(head + 32 + 20, 0x50000), "too large a boot loader");
	BENT(put32(head + 64 + 12, 0x100000), "a part past the file's end");
	BENT(put32(head + 64 + 12, 0xffffffff), "one that runs over");
	BENT(put32(head + 128 + 20, 0x8000001), "an own-file part too large");
	CHECK(s5400_word(S5400_SAY_BEGIN, 1) == 0xa110 && s5400_word(S5400_SAY_DATA, 3) == 0xa13b && s5400_word(S5400_SAY_SUM, 2) == 0xa321 &&
	    s5400_word(S5400_SAY_END, 7) == 0xa17d && s5400_word(S5400_SAY_ALL, 7) == 0xa400, "the download's words");
	CHECK(s5400_answer(S5400_SAY_BEGIN, 1) == 0xc110 && s5400_answer(S5400_SAY_DATA, 3) == 0xc13b && s5400_answer(S5400_SAY_SUM, 2) == 0xc320 &&
	    s5400_answer(S5400_SAY_END, 7) == 0xc17d && s5400_answer(S5400_SAY_ALL, 7) == 0xc400, "and its answers");
	s5400_data_head(h, 3, 0x100000, 0xc000, 0xc000);
	CHECK(memcmp(h, (const uint8_t[]){ 0x3b, 0xa1, 0x08, 0xc0, 0, 0, 0x10, 0, 0, 0xc0, 0, 0 }, 12) == 0, "a piece's head");
}

/* the bytes a phone has here are its own: these are a pattern no phone has */
static uint8_t id1[16], id2[16], sign[64];

static void
board(void)
{
	static const char text[] = "0x0005030600010002010a00070000abcd\" more";
	struct s5400_board b;
	struct s5400_opaque o = { .id = { id1, id2 }, .id_length = { 16, 16 }, .signature = sign, .signature_length = 64 };
	uint8_t block[S5400_HANDOVER_SIZE + 1];
	static const uint8_t zeros[64];
	static const uint32_t want[16] = { 1, 5, 0x1041, 1, 0, 1, 10, 0, 0, 3, 7, 0x615, 3, 6, 2, 0 };

	memset(id1, 0xA1, 15);
	memset(id2, 0xB2, 15);
	memset(sign, 0xC3, sizeof(sign));
	CHECK(s5400_board_of(text, 34, &b) && b.platform == 5 && b.product == 3 && b.stage == 6 && b.major == 1 && b.minor == 0 && b.variant == 2 &&
	    b.rf_sku == 1 && b.modem_hw == 10 && b.rf_sub == 7 && b.rf_cfg == 0xabcd, "the boot loader's number by its places");
	CHECK(!s5400_board_of(text, 33, &b) && !s5400_board_of("5x0005030600010002010a00070000abcd", 34, &b) &&
	    !s5400_board_of("0x0005030600010002010a0007000Gabcd", 34, &b), "too short, no 0x, no hex");
	(void)s5400_board_of(text, 34, &b);
	block[S5400_HANDOVER_SIZE] = 0x77;
	CHECK(s5400_handover(&b, 3, 0x615, 0x1041, &o, block) == NULL && memcmp(block, want, 64) == 0, "the block's words");
	CHECK(memcmp(block + 0x40, id1, 16) == 0 && memcmp(block + 0x50, id2, 16) == 0 && memcmp(block + 0x60, sign, 64) == 0 && block[0xa0] == 0 &&
	    block[S5400_HANDOVER_SIZE] == 0x77, "the phone's own bytes through unchanged, each in its place, and not a byte past the block");
#define MISSING(field, value, length_field, length, what) do { \
		struct s5400_opaque m = o; \
		const char *why; \
		m.field = value; \
		m.length_field = length; \
		why = s5400_handover(&b, 3, 0x615, 0x1041, &m, block); \
		CHECK(why != NULL && s5400_given(block, S5400_HANDOVER_SIZE) == false, what); \
	} while (0)
	MISSING(id[0], NULL, id_length[0], 16, "the first missing: no block, not one with zeros");
	MISSING(id[1], NULL, id_length[1], 0, "the second");
	MISSING(id[1], zeros, id_length[1], 16, "one that is all zeros is missing too");
	MISSING(signature, NULL, signature_length, 64, "no signature");
	MISSING(signature, zeros, signature_length, 64, "one of zeros");
	/* a shorter one is what it is, a longer one its beginning, as Android has it */
	o.id_length[0] = 4;
	CHECK(s5400_handover(&b, 3, 0x615, 0x1041, &o, block) == NULL && memcmp(block + 0x40, id1, 4) == 0 && !s5400_given(block + 0x44, 12), "a short one");
}

static const char list[] =
	"{ \"version\": [1, {\"x\": \"} ] \\\" \"}], \"configurations\": [\n"
	" {\"platform\": 4, \"product\": 3, \"config_table\": [ {\"stage\":6,\"major\":1,\"minor\":0,\"rf_sku\":1,\"rf_sub\":7,\"modem_hw\":10,"
	"\"rfid\":1,\"hwinfo\":1,\"config_file\":\"wrong_platform\"} ]},\n"
	" {\"platform\": 5, \"product\": 3, \"config_table\": [ {\"stage\":6,\"major\":1,\"minor\":0,\"rf_sku\":0,\"rf_sub\":7,\"modem_hw\":10,"
	"\"rfid\":615,\"hwinfo\":1041,\"config_file\":\"a/b/wrong_sku.bin\"} ]},\n"
	" {\"config_table\": [ {\"stage\":6,\"major\":1,\"minor\":0,\"rf_sku\":9,\"rf_sub\":7,\"modem_hw\":10,\"rfid\":2,\"hwinfo\":2,\"config_file\":\"x\"},"
	" {\"stage\":6,\"major\":1,\"minor\":0,\"rf_sku\":6,\"rf_sub\":7,\"modem_hw\":10,\"rfid\":4,\"hwinfo\":4,\"config_file\":\""
	"0123456789012345678901234567890123456789012345678901234567890123\"},"
	" {\"stage\":6,\"major\":1,\"minor\":0,\"note\":[1,[2,{}]],\"rf_sku\":1,\"rf_sub\":7,\"modem_hw\":10,\"rfid\":616,\"hwinfo\":1042,"
	"\"config_file\":\"rf/set/right.bin\"},"
	" {\"stage\":6,\"major\":1,\"minor\":0,\"rf_sku\":1,\"rf_sub\":7,\"modem_hw\":10,\"rfid\":3,\"hwinfo\":3,\"config_file\":\"second\"} ],"
	" \"platform\": 5, \"product\": 3}\n ] }";

static void
row(void)
{
	struct s5400_board b;
	struct s5400_row r = { 0 };
	size_t size = strlen(list);

	(void)s5400_board_of("0x0005030600010002010a00070000abcd", 34, &b);
	CHECK(s5400_row_find(list, size, &b, &r) == NULL && strcmp(r.file, "right.bin") == 0 && r.rfid == 616 && r.hwinfo == 1042,
	    "the first row of the phone's six numbers, in the second table of its product");
	b.rf_sku = 6;
	CHECK(s5400_row_find(list, size, &b, &r) != NULL, "a name longer than its place");
	b.rf_sku = 5;
	CHECK(s5400_row_find(list, size, &b, &r) != NULL, "a phone that is not in it");
	b.rf_sku = 1;
	for (size_t cut = 0; cut < size - 200; cut++) {
		char *part = malloc(cut + 1);

		memcpy(part, list, cut);
		CHECK(s5400_row_find(part, cut, &b, &r) != NULL, "a list cut short has no such row");
		free(part);
	}
	for (uint32_t i = 0; i < 100000; i++) {
		static const char with[] = "{}[],:\"\\0 9x";
		char *bent = malloc(size);

		memcpy(bent, list, size);
		for (uint32_t k = 0; k < 3; k++) {
			bent[rnd() % size] = with[rnd() % (sizeof(with) - 1)];
		}
		if (s5400_row_find(bent, size, &b, &r) == NULL && memchr(r.file, 0, sizeof(r.file)) == NULL) {
			CHECK(false, "a name without an end");
		}
		free(bent);
	}
}

int
main(void)
{
	plan();
	image();
	board();
	row();
	return report("start");
}
