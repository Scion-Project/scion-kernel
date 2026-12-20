/*
 * Samsung Galaxy S8 (SM-G950F, dreamlte), Exynos 8895.
 * Memory banks and reserved regions from the device's own FDT (/sys/firmware/fdt, G950FXXUCDUK1):
 *   memory@80000000:   0x80000000 + 0x3c800000 (0x80000000..0xBC800000)
 *   memory@C0000000:   0xC0000000 + 0x40000000 (0xC0000000..0x100000000)
 *   memory@880000000:  0x880000000 + 0x80000000 (2 GB high bank)
 * Reserved in low bank:
 *   0x80002000 + 0x2000       dram_test
 *   0x91200000 - 0x92400000   ess_setup / sec_debug / tima / logs
 *   0xB1000000 + 0x200000     tima_region
 *   0xC0000000 + 0x10000      seclog_mem
 *   0xC0400000 + 0xE400000    camera (ION recyclable)
 *   0xCC000000                s3cfb.bootloaderfb (GOP panel buffer)
 *   0xD0000000 + 0x1400000    secure_camera
 *   0xE0000000 + 0x1900000    /memreserve/
 *   0xE3C00000 + 0x3800000    video_stream (secure)
 *   0xE7400000 + 0x3400000    tui
 *   0xEA800000 + 0x400000     abox_rmem (keep_out)
 *   0xF3400000 + 0x1800000    crypto
 *   0xF4C00000 + 0xB400000    modem_if + cp_ram_logging + gnss_if (keep_out)
 */
static const uint64_t exynos8895_extra_ram[][2] = {
	{ 0x80200000, 0x91000000 }, { 0x93000000, 0xB1000000 }, { 0xB1200000, 0xBC800000 },
	{ 0xC0010000, 0xCC000000 }, { 0xEE000000, 0xF3400000 },
	{ 0x880000000, 0x900000000 }, { 0, 0 },
};

static const struct platform platform_dreamlte = {
	.name = "dreamlte", .io_base = 0x10000000, .io_size = 0x10000000,
	.gic_dist = 0x10201000, .gic_cpu = 0x10202000, .uart = 0,
	/*
	 * Exynos 8895 cluster numbering (dreamlte FDT):
	 *   0x100..0x103: Cortex-A53 (small_cores, boot cluster)
	 *   0x000..0x003: Exynos M2 (mongoose, big cluster)
	 */
	.cores = 8, .core_mpidr = (const uint32_t[]){ 0x100, 0x101, 0x102, 0x103, 0x000, 0x001, 0x002, 0x003 },
	.small_cores = 0x0f,
	.timer_hz = 26000000,
	.fb_base = 0xCC000000,
	/* ALIVE pinctrl@164B0000 GPA0 DAT (+0x24), bit 4: KEY_VOLUMEDOWN */
	.vol_down_reg = 0x164B0000 + 0x020 + 0x04, .vol_down_bit = 4,
	.log_other_cpu = 1,
	.recovery_pmu = 0x16480000,
	.pmu_swreset = 0x400,
	.data_part = "USERDATA",
	.exynos_wdt = 0x10060000,
	.affinity_unreliable = 1,
	.payload_home = 0xD2000000,
	.keep_out = {
		{ 0xF4C00000, 0x0B400000, "CP: modem_if, cp_ram_logging, gnss_if" },
		{ 0xEA800000, 0x00400000, "ABOX: abox_rmem" },
	},
	.extra_ram = exynos8895_extra_ram,
	.sibling_of = &platform_starlte,
};
