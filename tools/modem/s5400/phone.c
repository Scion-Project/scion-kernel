// SPDX-License-Identifier: MIT-0
/*
 * The rest of the kernel and of the phone, for the Pixel 10's modem driver on a computer: phone.h. The partitions are real file
 * systems (tools/modem/s5400-test.sh makes them, every byte in them made up) read through the driver's own readers.
 */
#include <setjmp.h>
#include <stdarg.h>
#include "phone.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_pcie.h"
#include "hakios.lga_pcie_phy_table.h"
#include "hakios.cpm_msg.h"
#include "hakios.s5400_map.h"
#include "hakios.vendor_file.h"
#include "hakios.cell_info.h"
#include "hakios.cell_pdp.h"

struct setting set;
uint64_t now_ms = 5000;
uint8_t *shared, *packets, *bootinfo;
bool link_up, mastering, message_interrupts;
uint8_t link_speed;
uint32_t reads_of_storage, drives, powers, link_ups, link_downs, wrongs;
char logged[1 << 18];
static size_t logged_n;
static jmp_buf ends;
static uint64_t end_ms;

void
wrong(const char *what)
{
	wrongs++;
	printf("%s: at %llu ms: %s\n", set.name, (unsigned long long)now_ms, what);
}

/* ---- the kernel ---- */

int
say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(logged + logged_n, sizeof(logged) - logged_n, fmt, ap);
	va_end(ap);
	logged_n += (size_t)n < sizeof(logged) - logged_n ? (size_t)n : 0;
	return n;
}

uint32_t
times_said(const char *text)
{
	uint32_t n = 0;

	for (const char *at = logged; (at = strstr(at, text)) != NULL; at++) {
		n++;
	}
	return n;
}

bool
said(const char *text)
{
	return strstr(logged, text) != NULL;
}

static const char *
argument(const char *name)
{
	size_t n = strlen(name);

	for (const char *at = set.args; (at = strstr(at, name)) != NULL; at++) {
		if ((at == set.args || at[-1] == ' ') && at[n] == '=') {
			return at + n + 1;
		}
	}
	return NULL;
}

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	const char *at = argument(name);

	if (at == NULL) {
		return false;
	}
	if (size != 4) {
		wrong("a number that is not a word");
	}
	*(uint32_t *)value = (uint32_t)strtoul(at, NULL, 0);
	return true;
}

bool
PE_parse_boot_arg_str(const char *name, char *value, int size)
{
	const char *at = argument(name);

	if (at == NULL) {
		return false;
	}
	(snprintf)(value, (size_t)size, "%.*s", (int)strcspn(at, " "), at);
	return true;
}

static struct {
	void *at;
	size_t size;
} blocks[256];

void *
kalloc_data(vm_size_t size, int flags)
{
	uint8_t *at = malloc(size);

	memset(at, (flags & Z_ZERO) != 0 ? 0 : 0xDB, size);
	for (size_t i = 0; i < 256; i++) {
		if (blocks[i].at == NULL) {
			blocks[i].at = at;
			blocks[i].size = size;
			return at;
		}
	}
	wrong("memory that is never given back");
	return at;
}

void
kfree_data(void *at, vm_size_t size)
{
	for (size_t i = 0; i < 256; i++) {
		if (blocks[i].at == at) {
			if (blocks[i].size != size) {
				wrong("memory given back with another size");
			}
			blocks[i].at = NULL;
			free(at);
			return;
		}
	}
	wrong("memory given back that is not there");
}

static void (*call)(thread_call_param_t, thread_call_param_t);

thread_call_t
thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg)
{
	call = f;
	return arg == NULL ? (void *)1 : arg;
}

void
thread_call_enter_delayed(__unused thread_call_t c, uint64_t deadline)
{
	now_ms = deadline;
	call(NULL, NULL);
}

void
clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline)
{
	*deadline = now_ms + n * unit / NSEC_PER_MSEC;
}

void
clock_get_system_nanotime(clock_sec_t *s, clock_nsec_t *ns)
{
	*s = now_ms / 1000;
	*ns = (clock_nsec_t)(now_ms % 1000 * NSEC_PER_MSEC);
}

void
delay_for_interval(uint32_t n, uint64_t unit)
{
	for (uint64_t ms = n * unit / NSEC_PER_MSEC; ms > 0; ms--) {
		now_ms++;
		modem_runs();
		program_runs();
	}
	if (now_ms > end_ms) {
		longjmp(ends, 1);
	}
}

uint64_t
kvtophys(vm_offset_t va)
{
	return 0x880000000ull + (va & 0xffffff);
}

boolean_t
pmap_valid_page(ppnum_t page)
{
	return set.memory_used && page == 0xe9c04000u >> PAGE_SHIFT;
}

vm_offset_t
hakios_physmap_wc(uint64_t pa, uint64_t bytes)
{
	if (pa == S5400_SHARED && bytes == S5400_SHARED_SIZE) {
		return (vm_offset_t)shared;
	}
	if (pa == S5400_PACKETS && bytes == S5400_PACKETS_SIZE) {
		return (vm_offset_t)packets;
	}
	if (pa == S5400_BOOTINFO && bytes == S5400_BOOTINFO_SIZE) {
		return (vm_offset_t)bootinfo;
	}
	wrong("memory mapped that is not the modem's");
	return 0;
}

bool
lga_board_is_phone(void)
{
	return !set.not_phone;
}

/* ---- pads and power ---- */

static bool levels[LGA_GPIO_BANKS][64], driven[LGA_GPIO_BANKS][64], plain[LGA_GPIO_BANKS][64], powered[64];
static bool domains[8];

static bool
bank_has_power(enum lga_gpio_bank bank)
{
	return bank == LGA_GPIO_CPM || (bank == LGA_GPIO_HSIOS && powered[CPM_SS_HSIO_S]) ||
	       (bank == LGA_GPIO_LSIOE && powered[CPM_SS_LSIO_E] && domains[CPM_PD_LSIO_E]) ||
	       (bank == LGA_GPIO_LSIOS && powered[CPM_SS_LSIO_S] && domains[CPM_PD_LSIO_S]);
}

bool
level(enum lga_gpio_bank bank, uint32_t pad)
{
	return levels[bank][pad];
}

void
set_level(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	levels[bank][pad] = high;
}

static bool
is_ours(enum lga_gpio_bank bank, uint32_t pad)
{
	return bank == LGA_GPIO_HSIOS ? pad >= 2 && pad <= 7 : bank == LGA_GPIO_LSIOE ? pad == 14 : bank == LGA_GPIO_LSIOS ? pad == 38 :
	       bank == LGA_GPIO_CPM && (pad == 25 || pad == 11 || pad == 26);
}

const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state)
{
	if (!bank_has_power(bank)) {
		wrong("a pad read in a part that has no power: that read never ends");
		return "no power";
	}
	if (!is_ours(bank, pad)) {
		wrong("somebody else's pad");
	}
	*state = (struct lga_pad_state){ .level = levels[bank][pad], .driven = driven[bank][pad], .out_level = levels[bank][pad] };
	return NULL;
}

const char *
hakios_lga_gpio_drive(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	if (!bank_has_power(bank) || !is_ours(bank, pad) || bank == LGA_GPIO_CPM || (!plain[bank][pad] && !driven[bank][pad])) {
		wrong("a pad driven that may not be");
	}
	drives++;
	driven[bank][pad] = true;
	levels[bank][pad] = high;
	return NULL;
}

const char *
hakios_lga_gpio_function(enum lga_gpio_bank bank, uint32_t pad, uint32_t function)
{
	if (!bank_has_power(bank) || !is_ours(bank, pad) || function != LGA_PAD_PLAIN || driven[bank][pad]) {
		wrong("a pad's function set that may not be");
	}
	drives++;
	plain[bank][pad] = true;
	return NULL;
}

const char *
hakios_lga_gpio_input(enum lga_gpio_bank bank, uint32_t pad)
{
	if (bank != LGA_GPIO_CPM || !is_ours(bank, pad)) {
		wrong("a pad let in that may not be");
	}
	drives++;
	return NULL;
}

const char *
hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state)
{
	*state = powered[subsystem];
	return NULL;
}

const char *
hakios_lga_cpm_power_set(uint8_t subsystem, bool on)
{
	if (!on || (subsystem != CPM_SS_HSIO_S && subsystem != CPM_SS_LSIO_E && subsystem != CPM_SS_LSIO_S)) {
		wrong("another part's power");
	}
	powers++;
	powered[subsystem] = on;
	return NULL;
}

const char *
hakios_lga_cpm_domain(uint8_t group, uint8_t id, bool on)
{
	if (!on || id != CPM_PD_LSIO_CLI || (group != CPM_PD_LSIO_E && group != CPM_PD_LSIO_S)) {
		wrong("another part's domain");
	}
	powers++;
	domains[group] = on;
	return NULL;
}

/* ---- the port ---- */

#define BELL_PA 0x40100000ull
#define BELL_VA 0x7000000ull
#define MSI_AT  0x50

static uint32_t config[64];
static uint64_t link_since;

static uint32_t
config_rd(__unused void *ctx, uint16_t off)
{
	if (!link_up) {
		wrong("the configuration space read with the link down");
		return 0xffffffffu;
	}
	/* the ROM's list of capabilities comes a while after the link */
	if (off == PCI_CFG_COMMAND) {
		return config[1] | (!set.no_msi && now_ms - link_since > 30 ? PCI_STATUS_CAP_LIST : 0);
	}
	return config[off / 4];
}

static void
config_wr(__unused void *ctx, uint16_t off, uint32_t v)
{
	if (!link_up || (off != PCI_CFG_COMMAND && (off < MSI_AT || off > MSI_AT + 12))) {
		wrong("a word of the configuration space written that may not be");
	}
	config[off / 4] = v;
	if (off == MSI_AT) {
		message_interrupts = (v & (1u << 16)) != 0 && config[MSI_AT / 4 + 1] == (uint32_t)S5400_BOOTINFO && config[MSI_AT / 4 + 2] == 0 &&
		    config[MSI_AT / 4 + 3] == 0;
		if (((v >> 20) & 7) > ((v >> 17) & 7)) {
			wrong("more interrupts than it offers");
		}
	}
	mastering = off == PCI_CFG_COMMAND ? (v & PCI_COMMAND_MASTER) != 0 : mastering;
}

const char *
hakios_lga_pcie_bring_up(unsigned port, const struct hakios_lga_pcie_want *want)
{
	if (port != 0 || want->step != 5 || want->mastering) {
		wrong("another port, or a chip let at memory before it is looked at");
	}
	if (link_up) {
		wrong("the port started twice");
	}
	if ((want->phy_table == NULL) != (want->phy_table_length == 0)) {
		wrong("corrections without their length");
	}
	memset(config, 0, sizeof(config));
	config[0] = set.other_chip ? 0x12345678u : S5400_PCI_DEVICE << 16 | S5400_PCI_VENDOR;
	config[1] = PCI_COMMAND_MEMORY;
	config[2] = 0xff000000u;
	config[PCI_CFG_CAP_PTR / 4] = MSI_AT;
	config[MSI_AT / 4] = PCI_CAP_MSI | 1u << 23;    /* 64 bits, one vector */
	mastering = message_interrupts = false;
	if (!level(LGA_GPIO_HSIOS, 6)) {
		return "no link";
	}
	link_up = true;
	link_since = now_ms;
	link_speed = want->speed;
	link_ups++;
	modem_link(true);
	return NULL;
}

void
hakios_lga_pcie_down(unsigned port)
{
	if (port != 0 || !link_up) {
		wrong("a port stopped that did not run");
	}
	link_up = false;
	link_downs++;
	modem_link(false);
}

enum lga_pcie_smmu
hakios_lga_pcie_smmu(__unused const char *who, __unused const char *when)
{
	return set.smmu ? LGA_PCIE_SMMU_TRANSLATES : LGA_PCIE_SMMU_BYPASS;
}

bool
hakios_lga_pcie_endpoint(__unused unsigned port, struct hakios_lga_pcie_endpoint *ep)
{
	*ep = (struct hakios_lga_pcie_endpoint){ .cfg = { config_rd, config_wr, NULL }, .speed = 1, .width = 1 };
	ep->ident.vendor = (uint16_t)config[0];
	ep->ident.device = (uint16_t)(config[0] >> 16);
	ep->bars[0] = (struct pci_bar){ .present = true, .is64 = true, .size = 0x10000, .addr = BELL_PA };
	return link_up;
}

vm_offset_t
ml_io_map(uint64_t pa, uint64_t size)
{
	if (pa != BELL_PA || size != PAGE_SIZE) {
		wrong("something else than the doorbell mapped");
	}
	return BELL_VA;
}

uint32_t
ml_io_read32(uintptr_t va)
{
	if (va != BELL_VA || !link_up) {
		wrong("a register read with the link down: that read never ends");
	}
	return set.bell_dead ? 0xffffffffu : 0;
}

void
ml_io_write32(uintptr_t va, uint32_t v)
{
	if (va != BELL_VA || !link_up) {
		wrong("a register written with the link down");
		return;
	}
	modem_rung(v);
}

/* ---- the boot loader's tree and the storage ---- */

/* made up; nobody's */
static uint8_t ids[2][2][16] = { { "made-up-one-001", "made-up-two-002" }, { "q7zx4-9kvjw-201", "w5pqz-7xjkv-832" } };
static uint8_t signatures[2][64], zeros[64];
const uint8_t *tree_id[2], *tree_signature;

bool
hakios_lga_abl_property(const char *node, const char *name, const uint8_t **value, uint32_t *length)
{
	bool config_node = strcmp(node, "/chosen/config") == 0;

	if (config_node && strcmp(name, "imei1") == 0 && !set.no_id) {
		*value = set.zero_id ? zeros : tree_id[0];
		*length = 16;
	} else if (config_node && strcmp(name, "imei2") == 0 && !set.no_id2) {
		*value = tree_id[1];
		*length = 16;
	} else if (strcmp(node, "/chosen/plat") == 0 && strcmp(name, "cpsha") == 0 && !set.no_signature) {
		*value = tree_signature;
		*length = 64;
	} else if (config_node && strcmp(name, "modem_flag") == 0) {
		*value = (const uint8_t *)"0x3";
		*length = 4;
	} else {
		return false;
	}
	return true;
}

bool
hakios_lga_abl_word(const char *key, const uint8_t **value, size_t *n)
{
	if (strcmp(key, "androidboot.cdt_hwid=") != 0 || set.no_hwid) {
		return false;
	}
	*value = (const uint8_t *)(set.bad_row ? "0x0005030600010002090a00070000abcd" : "0x0005030600010002010a00070000abcd");
	*n = 34;
	return true;
}

char
hakios_lga_abl_slot(void)
{
	return 'b';
}

int hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, uint64_t *bytes);

/* the EFS partition as it is with what this run has wrong with it */
static void
efs_as_set(uint64_t offset, uint8_t *dst, uint64_t len)
{
	static const char name[] = "nv_normal.bin";

	if (set.open_efs && offset < 0x600000 && offset >= 0x200000) {
		memset(dst, 0, len);
	}
	for (uint64_t i = 0; set.no_nv && i + sizeof(name) - 1 <= len; i++) {
		if (memcmp(dst + i, name, sizeof(name) - 1) == 0) {
			dst[i + 4] = 'x';
		}
	}
	for (uint64_t i = 0; set.other_owner && i + 64 <= len; i += 4096) {
		if (memcmp(dst + i + 8, file_nv[0] + 8, 56) == 0) {
			memcpy(dst + i, file_nv[0], 8);
		}
	}
}

int
hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, __unused uint64_t *bytes)
{
	static FILE *files[2];
	bool efs = strcmp(name, "efs") == 0;

	reads_of_storage++;
	if (set.no_storage) {
		return ENXIO;
	}
	if (!efs && strcmp(name, "modem_b") != 0) {
		wrong("a partition nobody has to do with the modem");
		return ENOENT;
	}
	if (files[efs] == NULL) {
		files[efs] = fopen(efs ? "efs.img" : "modem.img", "rb");
	}
	if (len == 0) {
		return 0;
	}
	if (fseek(files[efs], (long)offset, SEEK_SET) != 0 || fread(dst, 1, len, files[efs]) != len) {
		return EIO;
	}
	if (efs) {
		efs_as_set(offset, dst, len);
	}
	return 0;
}

/* the kernel's one way of writing a partition: nothing of the modem's may come near it */
int hakios_ufs_write_partition(const char *name, uint64_t offset, const uint8_t *src, uint64_t len);

int
hakios_ufs_write_partition(__unused const char *name, __unused uint64_t offset, __unused const uint8_t *src, __unused uint64_t len)
{
	wrong("THE PHONE'S STORAGE WRITTEN");
	return 0;
}

uint8_t file_modem[1 << 21], file_rf[0x3000], file_nv[2][0x80000], file_kepler[1 << 20];
uint32_t size_modem, size_rf, size_kepler;
static uint8_t phy[LGA_PCIE_PHY_FILE];
static uint32_t vendor_open;

static uint32_t
load(const char *path, uint8_t *to, size_t most)
{
	FILE *f = fopen(path, "rb");
	size_t n = fread(to, 1, most, f);

	fclose(f);
	return (uint32_t)n;
}

int
hakios_vendor_open(char slot, struct hakios_vendor **vendor)
{
	if (slot != 'b') {
		wrong("the other half's /vendor");
	}
	*vendor = (struct hakios_vendor *)&vendor_open;
	vendor_open += !set.no_vendor;
	return set.no_vendor ? ENOENT : 0;
}

int
hakios_vendor_file(__unused struct hakios_vendor *vendor, const char *path, uint64_t most, const uint8_t **data, uint64_t *size)
{
	bool kepler = strcmp(path, "/firmware/kepler.bin") == 0;

	if ((kepler && set.no_kepler) || (!kepler && strcmp(path, "/firmware/laguna_pcie_phy_fw.bin") != 0)) {
		return ENOENT;
	}
	*data = kepler ? file_kepler : phy;
	*size = kepler ? size_kepler : sizeof(phy);
	return *size <= most ? 0 : EFBIG;
}

void
hakios_vendor_close(__unused struct hakios_vendor *vendor)
{
	vendor_open--;
}

/* ---- pdp_ip0 and user space ---- */

bool interface_up;
uint8_t interface_address[4], came[2048];
uint32_t came_length, came_count;
static uint8_t goes[2048];
static uint32_t goes_length;
static void (*viewer)(struct cell_view *);

void
hakios_cell_info_from(void (*view)(struct cell_view *view))
{
	viewer = view;
}

void view_now(struct cell_view *v);

void
view_now(struct cell_view *v)
{
	memset(v, 0, sizeof(*v));
	viewer(v);
}

void
stack_sends(const uint8_t *packet, uint32_t n)
{
	memcpy(goes, packet, n);
	goes_length = n;
}

bool
hakios_cell_pdp_attach(struct cell_pdp *pdp, const uint8_t address[4], bool route)
{
	pdp->addressed = interface_up = true;
	pdp->routed = route;
	memcpy(pdp->address, address, 4);
	memcpy(interface_address, address, 4);
	return true;
}

void
hakios_cell_pdp_detach(struct cell_pdp *pdp)
{
	pdp->addressed = interface_up = false;
}

void
hakios_cell_pdp_drain(struct cell_pdp *pdp)
{
	if (goes_length != 0 && (!set.packet_asleep || !link_up)) {
		pdp->out += pdp->send(goes, goes_length);
		goes_length = 0;
	}
}

void
hakios_cell_pdp_input(__unused struct cell_pdp *pdp, const uint8_t *packet, uint32_t n)
{
	memcpy(came, packet, n);
	came_length = n;
	came_count++;
}

/* ---- a run ---- */

void test_starts(void);

void
phone_make(void)
{
	shared = calloc(1, S5400_SHARED_SIZE);
	packets = calloc(1, S5400_PACKETS_SIZE);
	bootinfo = calloc(1, S5400_BOOTINFO_SIZE);
	/* what the last run left there is not to be believed */
	memset(shared, 0x5A, 0x3000);
	memset(bootinfo, 0xff, 0x44);
	size_modem = load("tree/images/laguna-made-up/modem.bin", file_modem, sizeof(file_modem));
	size_rf = load("right.bin", file_rf, sizeof(file_rf));
	size_kepler = load("kepler.bin", file_kepler, sizeof(file_kepler));
	(void)load("nv0.bin", file_nv[0], sizeof(file_nv[0]));
	for (uint32_t i = 0; set.other_owner && i < 8; i++) {
		file_nv[0][i] ^= 0x91;
	}
	(void)load("nv1.bin", file_nv[1], sizeof(file_nv[1]));
	for (uint32_t i = 0; i < 64; i++) {
		signatures[0][i] = (uint8_t)(0xC1 + i);
		signatures[1][i] = (uint8_t)(0x31 + 3 * i);
	}
	tree_id[0] = ids[set.other_owner][0];
	tree_id[1] = ids[set.other_owner][1];
	tree_signature = signatures[set.other_owner];
	powered[CPM_SS_HSIO_N] = true;
	set_level(LGA_GPIO_LSIOE, 14, false);           /* the boot loader leaves its partial reset held */
}

bool
phone_runs(void)
{
	end_ms = now_ms + 3000 + (set.ms != 0 ? set.ms : 200000);
	if (setjmp(ends) != 0) {
		return false;
	}
	test_starts();
	if (vendor_open != 0) {
		wrong("/vendor left open");
	}
	return true;
}
