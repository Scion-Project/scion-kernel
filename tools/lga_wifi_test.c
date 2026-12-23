// SPDX-License-Identifier: MIT-0
/*
 * What the Pixel 10's Wi-Fi decides before it touches anything (tools/lga-wifi-test.sh, under the sanitizers): how far each step
 * goes, what the SMMU's three registers mean, the phone's address and Android's half of the partitions from the boot loader's
 * tree (hakios.lga_wifi_plan.h), a property of that tree by its path (hakios.fdt_ro.h) from trees made here and every damaged
 * form of one, and the addresses taken out of the log (hakios.mac_scrub.h). The addresses here are made up.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.fdt_ro.h"
#include "hakios.lga_abl_text.h"
#include "hakios.lga_pcie_smmu.h"
#include "hakios.lga_wifi_plan.h"
#include "hakios.mac_scrub.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- a tree ---- */
static uint8_t tree[1024];
static uint32_t put_at, names_at, name_word;
static char names[128];

static void
be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void
word(uint32_t v)
{
	be32(tree + put_at, v);
	put_at += 4;
}

static void
node(const char *name)
{
	word(1);
	strcpy((char *)tree + put_at, name);
	put_at = (put_at + (uint32_t)strlen(name) + 1 + 3) & ~3u;
}

static void
prop(const char *name, const void *value, uint32_t n)
{
	uint32_t at = 0;

	while (at < names_at && strcmp(names + at, name) != 0) {
		at += (uint32_t)strlen(names + at) + 1;
	}
	if (at == names_at) {
		strcpy(names + at, name);
		names_at += (uint32_t)strlen(name) + 1;
	}
	word(3);
	word(n);
	name_word = put_at;
	word(at);
	memcpy(tree + put_at, value, n);
	put_at = (put_at + n + 3) & ~3u;
}

static uint32_t
make_tree(void)
{
	uint32_t size;

	memset(tree, 0, sizeof(tree));
	put_at = 56;
	names_at = 0;
	node("");
	prop("compatible", "google,lga", 11);
	node("config");                         /* not the one meant: it is the root's */
	prop("wlan_mac1", "AA", 3);
	word(2);
	node("other");
	node("config");                         /* nor this: another's */
	prop("wlan_mac1", "GG", 3);
	word(2);
	word(2);
	node("chosen");
	prop("bootargs", "x", 2);
	word(4);
	node("config-old");
	prop("wlan_mac1", "BB", 3);
	node("config");                         /* nor this: too deep */
	prop("wlan_mac1", "CC", 3);
	word(2);
	word(2);
	node("config");
	prop("wlan_mac", "DD", 3);
	node("under");
	prop("wlan_mac1", "EE", 3);
	word(2);
	prop("wlan_mac1", "00:11:22:33:44:55", 18);
	word(2);
	word(2);
	node("late");
	prop("bt_addr", "FF", 3);
	node("cousin");
	prop("wlan_mac1", "HH", 3);
	word(2);
	word(2);
	word(2);
	word(9);
	size = put_at;
	memcpy(tree + size, names, names_at);
	be32(tree, 0xd00dfeed);
	be32(tree + 4, size + names_at);
	be32(tree + 8, 56);
	be32(tree + 12, size);
	be32(tree + 16, 40);
	be32(tree + 20, 17);
	be32(tree + 24, 16);
	be32(tree + 32, names_at);
	be32(tree + 36, size - 56);
	return size + names_at;
}

static bool
mac(const char *text, uint8_t out[6])
{
	memset(out, 0xee, 6);
	return lga_abl_mac((const uint8_t *)text, strlen(text), out);
}

static char
slot(const char *line)
{
	return lga_abl_slot_of((const uint8_t *)line, strlen(line) + 1);
}

int
main(void)
{
	static const uint8_t right[6] = { 0x00, 0x11, 0x22, 0xab, 0xcd, 0xef }, untouched[6] = { 0xee, 0xee, 0xee, 0xee, 0xee, 0xee };
	struct lga_wifi_plan plan;
	const uint8_t *value = NULL;
	uint8_t out[6], *copy;
	uint32_t length = 0, size;
	char line[128];

	/* the steps */
	CHECK(!lga_wifi_plan(0, &plan) && !lga_wifi_plan(6, &plan) && !lga_wifi_plan(0xffffffff, &plan), "no step 0 and no step 6");
	CHECK(lga_wifi_plan(1, &plan) && plan.pcie == 1 && plan.driver == 0 && !plan.files && !plan.dma && !plan.station && !plan.ios, "1: a look, nothing switched");
	CHECK(lga_wifi_plan(2, &plan) && plan.pcie == 5 && plan.driver == 1 && !plan.files && !plan.dma && !plan.station && !plan.ios, "2: the chip's ID, no memory for it");
	CHECK(lga_wifi_plan(3, &plan) && plan.pcie == 5 && plan.driver == 3 && plan.files && plan.dma && !plan.station && !plan.ios, "3: the firmware");
	CHECK(lga_wifi_plan(4, &plan) && plan.pcie == 5 && plan.driver == 7 && plan.files && plan.dma && plan.station && !plan.ios, "4: a station, not iOS's yet");
	CHECK(lga_wifi_plan(5, &plan) && plan.pcie == 5 && plan.driver == 8 && plan.files && plan.dma && plan.station && plan.ios, "5: iOS's");
	CHECK(LGA_WIFI_PORT == 1, "the port");

	/* the SMMU: a Pixel 10 Pro's registers were 0, 0, 0x2e1f */
	CHECK(LGA_PCIE_SMMU_PA == 0x35100000ull && LGA_PCIE_SMMU_CR0 == 0x20 && LGA_PCIE_SMMU_CR0ACK == 0x24 && LGA_PCIE_SMMU_GBPA == 0x44, "where it is");
	CHECK(lga_pcie_smmu_does(0, 0, 0x2e1f) == LGA_PCIE_SMMU_BYPASS && lga_pcie_smmu_ok(LGA_PCIE_SMMU_BYPASS), "off, and all goes through");
	CHECK(lga_pcie_smmu_does(0, 0, 0x102e1f) == LGA_PCIE_SMMU_REFUSES && !lga_pcie_smmu_ok(LGA_PCIE_SMMU_REFUSES), "off, and all is refused");
	CHECK(lga_pcie_smmu_does(0xd, 0xd, 0x2e1f) == LGA_PCIE_SMMU_TRANSLATES && !lga_pcie_smmu_ok(LGA_PCIE_SMMU_TRANSLATES), "on");
	CHECK(lga_pcie_smmu_does(1, 0, 0) == LGA_PCIE_SMMU_CHANGING && lga_pcie_smmu_does(0, 1, 0) == LGA_PCIE_SMMU_CHANGING &&
	    lga_pcie_smmu_does(0, 0, 0x80002e1f) == LGA_PCIE_SMMU_CHANGING && !lga_pcie_smmu_ok(LGA_PCIE_SMMU_CHANGING), "being switched");
	CHECK(lga_pcie_smmu_does(0xc, 0, 0x2e1f) == LGA_PCIE_SMMU_BYPASS, "its queues alone do not translate");

	/* the address */
	CHECK(mac("00:11:22:ab:CD:eF", out) && memcmp(out, right, 6) == 0, "with colons");
	CHECK(mac("001122abCDeF", out) && memcmp(out, right, 6) == 0, "without");
	CHECK(lga_abl_mac((const uint8_t *)"00:11:22:ab:cd:ef\0\0", 19, out) && memcmp(out, right, 6) == 0, "zero bytes after it");
	static const char *const wrong[] = { "", "00:11:22:ab:cd", "00:11:22:ab:cd:ef:01", "001122abcdef0", "00-11-22-ab-cd-ef", "0:11:22:ab:cd:ef0",
		"00:11:22:ab:cd:eg", "00:11:22:ab:cd:e:", "02:11:22:ab:cd:ef", "01:11:22:ab:cd:ef", "03:11:22:ab:cd:ef", "00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff",
		"000000000000", "025244570001", "00:11:22:ab:cd ef", " 0:11:22:ab:cd:ef" };
	for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		CHECK(!mac(wrong[i], out) && memcmp(out, untouched, 6) == 0, "no address of a maker's");
	}
	CHECK(!lga_abl_mac((const uint8_t *)"00:11\0002:ab:cd:ef", 17, out), "a zero byte in the middle");

	/* Android's half */
	CHECK(slot("androidboot.slot_suffix=_a") == 'a' && slot("quiet androidboot.slot_suffix=_b androidboot.x=1") == 'b', "a slot");
	CHECK(slot("") == 0 && slot("androidboot.slot_suffix=") == 0 && slot("androidboot.slot_suffix=_") == 0 && slot("androidboot.slot_suffix=_c") == 0 &&
	    slot("androidboot.slot_suffix=_ab") == 0 && slot("xandroidboot.slot_suffix=_a") == 0 && slot("androidboot.slot=_a") == 0, "none");
	CHECK(lga_abl_slot_of((const uint8_t *)"androidboot.slot_suffix=_a", 26) == 'a' && lga_abl_slot_of((const uint8_t *)"androidboot.slot_suffix=_a", 25) == 0, "a line that just ends");
	/* any other word of that line */
	{
		static const char line[] = "quiet androidboot.x_hwid=no androidboot.hwid=0x12 last=";
		const uint8_t *at;
		size_t n;

		CHECK(lga_abl_word((const uint8_t *)line, sizeof(line), "androidboot.hwid=", &at, &n) && n == 4 && memcmp(at, "0x12", 4) == 0, "a word");
		CHECK(lga_abl_word((const uint8_t *)line, sizeof(line), "last=", &at, &n) && n == 0, "a word that says nothing");
		CHECK(!lga_abl_word((const uint8_t *)line, sizeof(line), "hwid=", &at, &n), "a word's end is not a word");
		CHECK(!lga_abl_word((const uint8_t *)line, 30, "androidboot.hwid=", &at, &n), "a word past the line's end");
	}

	/* the tree */
	size = make_tree();
	CHECK(fdt_ro_size(tree) == size, "its size");
	CHECK(fdt_ro_property(tree, size, "/chosen/config", "wlan_mac1", &value, &length) && length == 18 && strcmp((const char *)value, "00:11:22:33:44:55") == 0, "the property meant");
	CHECK(fdt_ro_property(tree, size, "/chosen", "bootargs", &value, &length) && length == 2, "the command line");
	CHECK(fdt_ro_property(tree, size, "/", "compatible", &value, &length) && length == 11, "the root's");
	CHECK(fdt_ro_property(tree, size, "/config", "wlan_mac1", &value, &length) && value[0] == 'A', "another node of the same name");
	CHECK(fdt_ro_property(tree, size, "/chosen/config-old/config", "wlan_mac1", &value, &length) && value[0] == 'C', "a deep one");
	CHECK(!fdt_ro_property(tree, size, "/chosen/config", "bt_addr", &value, &length), "a later node's is not this one's");
	CHECK(!fdt_ro_property(tree, size, "/chosen", "wlan_mac1", &value, &length), "nor a child's");
	CHECK(!fdt_ro_property(tree, size, "/chosen/cousin", "wlan_mac1", &value, &length), "nor one below the next node");
	CHECK(!fdt_ro_property(tree, size, "/chosen/conf", "wlan_mac1", &value, &length) && !fdt_ro_property(tree, size, "/chosen/config", "wlan_mac11", &value, &length), "names whole");
	CHECK(!fdt_ro_property(tree, size - 1, "/chosen/config", "wlan_mac1", &value, &length) && !fdt_ro_property(tree, 39, "/", "compatible", &value, &length), "a tree larger than its room");
	CHECK(!fdt_ro_property(tree, size, "/a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q", "x", &value, &length), "a path too deep");
	/* cut short and damaged: whatever it says, it stays inside (the sanitizers look: a copy of just its size) */
	copy = malloc(size);
	for (uint32_t at = 0; at < size; at++) {
		for (unsigned bit = 0; bit < 9; bit++) {
			memcpy(copy, tree, size);
			copy[at] ^= bit < 8 ? (uint8_t)(1u << bit) : 0xff;
			if (fdt_ro_property(copy, size, "/chosen/config", "wlan_mac1", &value, &length)) {
				CHECK(value >= copy && value <= copy + size && length <= (size_t)(copy + size - value), "a value inside the tree");
			}
			(void)fdt_ro_property(copy, size, "/chosen/config/none", "none", &value, &length);
		}
	}
	/* the names said to go on past the tree, and the last property's just there */
	memcpy(copy, tree, size);
	be32(copy + 32, 0x1000);
	be32(copy + name_word, names_at);
	CHECK(!fdt_ro_property(copy, size, "/late/cousin", "wlan_mac1", &value, &length), "a name past the end");
	free(copy);
	/* and the nodes: a tree with its names first, whose last word is only a NOP and whose nodes are said to go on */
	copy = malloc(40 + 4 + 8 + 4);
	memset(copy, 0, 56);
	be32(copy, 0xd00dfeed);
	be32(copy + 4, 56);
	be32(copy + 8, 44);
	be32(copy + 12, 40);
	be32(copy + 32, 4);
	be32(copy + 36, 0x1000);
	be32(copy + 44, 1);
	be32(copy + 52, 4);
	CHECK(!fdt_ro_property(copy, 56, "/", "x", &value, &length), "a node past the end");
	be32(copy + 36, 12);
	CHECK(!fdt_ro_property(copy, 56, "/", "x", &value, &length), "a tree that just ends");
	free(copy);

	/* the log */
	strcpy(line, "wl0: 00:11:22:aB:Cd:EF, then 66-77-88-99-aa-bb.");
	CHECK(mac_scrub(line) == 2 && strcmp(line, "wl0: xx:xx:xx:xx:xx:xx, then xx-xx-xx-xx-xx-xx.") == 0, "two addresses");
	strcpy(line, "at 12:34:56:78:9a, chip 14e4:4449, 0x4383/2, 00:11:22:33:44:5");
	CHECK(mac_scrub(line) == 0 && strcmp(line, "at 12:34:56:78:9a, chip 14e4:4449, 0x4383/2, 00:11:22:33:44:5") == 0, "what is none stays");
	strcpy(line, "f00:11:22:33:44:55");
	CHECK(mac_scrub(line) == 1 && strcmp(line, "fxx:xx:xx:xx:xx:xx") == 0, "one behind another digit");
	strcpy(line, "00:11:22:33:44:55");
	CHECK(mac_scrub(line) == 1 && strcmp(line, "xx:xx:xx:xx:xx:xx") == 0, "one alone");
	strcpy(line, "etheraddr 0011223344eF ok, 00112233445, ffffff8012345678, 001122334455");
	CHECK(mac_scrub(line) == 2 && strcmp(line, "etheraddr xxxxxxxxxxxx ok, 00112233445, ffffff8012345678, xxxxxxxxxxxx") == 0,
	    "twelve digits together, and neither eleven nor sixteen");
	mac_scrub_copy(line, sizeof(line), "own 00:11:22:33:44:55\n");
	CHECK(strcmp(line, "own xx:xx:xx:xx:xx:xx\n") == 0, "a copy");
	for (unsigned room = 0; room < 34; room++) {
		char *small = malloc(room + 1);

		small[room] = '#';
		mac_scrub_copy(small, room, "wl0: the address 00:11:22:33:44:55\n");
		CHECK(small[room] == '#' && (room == 0 || (strlen(small) < room && strstr(small, "00") == NULL)), "a copy cut anywhere");
		CHECK(room < 18 || room > 33 || strcmp(small, "wl0: the address\n") == 0, "cut at the last whole word");
		free(small);
	}
	mac_scrub_copy(line, 7, "a:b:c:d:e:f:0:1:2");
	CHECK(strcmp(line, "\n") == 0, "one word that does not fit is not begun");

	printf("lga-wifi-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
