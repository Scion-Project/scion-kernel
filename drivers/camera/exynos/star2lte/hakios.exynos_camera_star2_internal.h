/*
 * hakios.exynos_camera_star2_internal.h: what the files of the Galaxy S9+'s camera driver
 * (drivers/camera/exynos/star2lte/; original port by Anan Jaser) share, and nothing else includes.
 * hakios.exynos_camera_star2.c's head comment says what the driver does.
 *
 * The files are named as the S9's driver's (../starlte/: hakios.exynos_camera_<name>.c there,
 * hakios.exynos_camera_star2_<name>.c here), and a function of the same name sits in the file of the same name on both
 * sides, in the same order: the 32 functions whose logic differs between the two phones are diffed file against file
 * (docs/exynos9810-cameras.md lists them). They are kept per phone until both phones can be run. The files, and what
 * each owns (a variable used by one file only is static there):
 *   hakios.exynos_camera_star2.c           what the driver does (the head comment), the log (say), the boot-args read
 *                                          at init (cam_s9_rear, cam_s9_tele, ...), the camera thread and its boot
 *                                          probes in order, quiesce
 *   hakios.exynos_camera_star2_pmic.c      the front camera's supplies on the S2MPB02 (under the flashlight's bus
 *                                          lock: pmic_lock) and CIS_CLK1, the power-down, the look at the supplies
 *   hakios.exynos_camera_star2_sensor.c    a sensor on its I2C (the path's bus and address): register reads and
 *                                          writes, the front's mode table, the exposure and the auto-exposure (meter,
 *                                          step), the bus look and scan, the power-up and ID (sensor_up, per path)
 *   hakios.exynos_camera_star2_link.c      the CSIS link and its D-PHY per path: isolation (shared with the display)
 *                                          and reset, the settle, the link set up and stopped, the test pattern's
 *                                          frame
 *   hakios.exynos_camera_star2_isp.c       the ISP pipe's power and clocks: the ISPPRE domain and its DTZPC calls,
 *                                          CMU_ISPPRE and CMU_TOP's rate, the SysMMU probe, every path's blocks
 *                                          mapped, the bounded register wait
 *   hakios.exynos_camera_star2_buffer.c    the camera's 32 MB (the ring, the still, the picture) and the WDMA writing
 *                                          it: the buffer mapped, the DMA started, stopped, aborted and logged, the
 *                                          frame wait
 *   hakios.exynos_camera_star2_stream.c    the stream's state machine: start and stop, a frame of the sensor, the
 *                                          session (the path chosen per session), the loop (a failed rear or tele
 *                                          marked broken, the front instead), everything down
 *   hakios.exynos_camera_star2_shot.c      camshot (the front camera): a frame demosaiced into a picture (black
 *                                          level, balance, saturation, gamma) and handed to the USB console
 *   hakios.exynos_camera_star2_dev.c       /dev/hakios-camera (open, close, read: the newest frame of the path;
 *                                          write: the commands, the camera asked for)
 *   hakios.exynos_camera_star2_mode.c      what the setfiles made at build time are used for, the one file that
 *                                          includes them (hakios.s5k2l3_setfiles.h, hakios.s5k3m3_setfiles.h): the
 *                                          paths' table (front, rear, tele: CSIS, D-PHY, WDMA, lanes, mode, bus,
 *                                          address; paths_init), the rear's and the telephoto's modes loaded
 *   hakios.exynos_camera_star2_rear.c      the rear camera (S5K2L3): its blocks, pins, bus, rails, CIS_CLK0, power-up
 *                                          and -down, its boot probe; a raw frame looked at
 *   hakios.exynos_camera_star2_tele.c      the telephoto camera (S5K3M3): its pins, power-up and -down, its boot probe
 *   hakios.exynos_camera_star2_lens.c      the front lens's motor (af_*: the bus, its address, a position written, up
 *                                          and down)
 *
 * Included after the kernel's headers. Every symbol one file gives another is linked as hakios_s9pcam_<name>
 * (S9PCAM_SYM), so that the short names take no name of the kernel's. Every function's body and their order are
 * hakios.exynos_camera_star2.c's as it was one file (tools/camera-seq/split-check.py).
 */
#ifndef HAKIOS_EXYNOS_CAMERA_STAR2_INTERNAL_H
#define HAKIOS_EXYNOS_CAMERA_STAR2_INTERNAL_H

#define S9PCAM_SYM_STR2(x)	#x
#define S9PCAM_SYM_STR(x)	S9PCAM_SYM_STR2(x)
#define S9PCAM_SYM(name)	__asm__(S9PCAM_SYM_STR(__USER_LABEL_PREFIX__) "hakios_s9pcam_" #name)

#define LDO_ON          0x80
#define LDO_VSEL        0x7f
#define BUCK_ON         0xC0
#define BUCK2_VSEL      0x90            /* 1.3 V */
struct ldo {
	const char *name;
	uint8_t reg, vsel;
	bool switched;          /* by this driver */
};
#define VDDD            0
#define VDDIO           1
#define VDDA            2
#define VDDAF           3

/*
 * ---- the two sensors' paths ----
 *
 * The front camera (S5K3H1 on CSIS1, everything above and below) and, on Star2 with cam_s9_rear=1, the primary rear
 * camera (S5K2L3 on CSIS0). The stream has one of them at a time (`cur'): the one the frames' reader asked for with
 * HAKIOS_CAMERA_SENSOR. What differs between them is here; what they share (the ISPPRE domain, its clocks, the DMA
 * common, the ring, the auto-exposure, /dev/hakios-camera) is the same code for both.
 */
struct cam_path {
	const char *name;
	uint32_t sensor;                /* the frames' sensor (hakios.camera.h): 2 the front, 1 the wide (rear), 4 the tele */
	struct hakios_hsi2c *bus;
	uint8_t *addr;
	uint64_t csis_pa, phy_pa, wdma_pa;
	uint32_t phy_size;
	uint32_t phy_off;               /* the D-PHY's slave registers from the M0S4S2 (CSIS1) layout: 0x1400 on M4S4 */
	uint32_t iso_off;               /* its isolation in the PMU */
	uint32_t reset_bit;             /* its reset in SYSREG_ISPPRE 0x500 */
	bool iso_shared;                /* the isolation is the display's DSI's too: set if need be, never cleared */
	bool bias;                      /* BIAS_CTRL_01/03/05/06 as csi_hw_s_phy_default_value has them for CSI_ID_A */
	uint32_t lanes, settle, interleave;
	uint32_t w, h, slot_bytes;
	uint32_t mode_lines, margin, line_ns;
	uint32_t bayer;                 /* the order the sensor sends: 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR */
	bool turn;                      /* the frames turned half round for user space */
	uint32_t exp, gain;             /* the first exposure (lines) and analog gain of a stream */
	vm_offset_t csis, dphy, wdma;   /* mapped */
};
enum { FRONT, REAR, TELE, NPATHS };
#define TELE_SENSOR             4       /* the telephoto's number in the frames' header and HAKIOS_CAMERA_SENSOR */

/* ---- pins and the clock ---- */

#define GPIO_PERIC0_PA  EXYNOS_GPIO_PERIC0_PA
#define GPIO_PERIC1_PA  EXYNOS_GPIO_PERIC1_PA
#define GPG2            0x0C0           /* PERIC0: the reset, pin 5 */
#define GPC1            0x080           /* PERIC1: MCLK1, pin 5 */
#define GPP5            0x020           /* PERIC1: the sensor's bus, pins 2 and 3 */
#define RESET_PIN       5
#define MCLK_PIN        5
#define CIS1_MUX        EXYNOS_CAM_CIS1_MUX          /* [0]: 0 OSCCLK, 1 DIV_PLL_SHARED2_DIV2 */
#define CIS1_DIV        EXYNOS_CAM_CIS1_DIV          /* [4:0]: the ratio less one */
#define CIS1_GATE       EXYNOS_CAM_CIS1_GATE          /* bit 20 manual, bit 21 on */
#define CIS1_QCH        EXYNOS_CAM_CIS1_QCH          /* DMYQCH_CON_DFTMUX_TOP_QCH_CIS_CLK1: [0] enable, [1] clock request */
#define GATE_MANUAL     (1u << 20)
#define GATE_ON         (1u << 21)
#define DPHY_RESET              0x0500          /* the MIPI PHYs' resets: bit 2 CSIS1's M0S4S2 (1: running) */
#define CSIS_CMN_CTRL           0x004
#define CSIS_INT_SRC0           0x014
#define CSIS_INT_SRC1           0x01C
#define CSIS_FRM_CNT_CH0        0x100
#define CSIS_PHY_STATUS         0x700
#define CSIS_PHY_CMN_CTRL       0x704
#define CMN_CSI_EN              (1u << 0)
#define CMN_UPDATE_SHADOW       (0xfu << 16)
#define CMN_QCHANNEL_EN         (1u << 20)
#define CMN_PHY_SEL             (1u << 21)
#define PHY_ENABLE_CLK          (1u << 0)
#define DMA_CTRL                0x000
#define DMA_FMT                 0x004
#define DMA_ADDR(n)             (0x010 + 4 * (n))
#define DMA_ACT_CTRL            0x030
#define DMA_ON                  (1u << 0)       /* the BSP's DMA_N_DISABLE field, which its code sets to switch it on */
#define DMA_UPDT_PTR_EN         (1u << 1)
#define DMA_FRAMEPTR_MASK       (7u << 2)
#define VCMN                    0x400           /* the DMA common of this CSIS: */
#define VCMN_INT_MASK           0x04
#define VCMN_INT_SRC            0x08
#define VCMN_CMN_CTRL           0x14            /* DMA_CMN_CTRL: bit 0 DMA_ABORT_REQ */
#define VCMN_ERR_CODE           0x18
#define VCMN_IRQ_MASK           0x00F11F00u
#define DMA_FRM_START0          (1u << 4)
#define DMA_FRM_END0            (1u << 8)
#define CDMA_ARB_PRI            0x00
#define CDMA_CTRL               0x08
#define CDMA_SRAM_SPLIT         0x0C
#define CDMA_MATRIX             0x10
#define TP_ENABLE               0x20
#define TP_ON                   (1u << 31)
#define MMU_CTRL                0x000
#define MMU_CFG                 0x004
#define MMU_STATUS              0x008
#define FRAME_W                 (cur->w)        /* the stream's sensor's: 1632 x 1224 front, 2016 x 1512 rear */
#define FRAME_H                 (cur->h)
#define FRAME_W_MAX             2016
#define LINE_BYTES              (FRAME_W * 2)   /* the WDMA's RAW10 (PACK12 off): a pixel in 16 bits, little-endian, [9:0] */
#define LINE_BYTES_MAX          (FRAME_W_MAX * 2)
#define BUF_BYTES               (4u << 20)
/*
 * The frame's memory: none of XNU's own is below 4 GB on the S9 (its RAM is the bank from 0x880000000), so it is
 * physical memory of the lower bank that XNU does not manage: the camera's range, EXYNOS9810_MEM_CAMERA_* in
 * sys/hakios.exynos9810_mem.h, 32 MB (from 0xD8000000 in the UEFI loader's table, 0xDE000000 in the iOS 27 path's own
 * table in xnu; the display's buffers below it in both): a ring of four raw frames of 4 MB each (the WDMA's eight frame
 * pointers take them in turn, pointer i slot i % 4), then camshot's still (a raw frame copied out of the ring while the
 * sensor streams on, cam_s9=7), then its RGB picture (1632 x 1224 x 3). Mapped once, write-combined, through IOKit
 * (hakios_physmap_wc(), sys/hakios.physmap.h), never ml_io_map(). Nothing at or above 0xF0000000 (the modem's and
 * ABOX's memory) is ever given to the DMA.
 */
#define MEM_PA                  EXYNOS9810_MEM_CAMERA_PA
#define MEM_BYTES               ((uint32_t)EXYNOS9810_MEM_SIZE(CAMERA))
#define RING_SLOTS              4
#define SLOT_BYTES              (cur->slot_bytes) /* a raw frame's place: 3264 x 1224 in 4 MB front, 4032 x 1512 in 6 MB rear */
#define STILL_OFF               (RING_SLOTS * SLOT_BYTES)       /* camshot's copy of a frame of the stream */
#define MODE_LINES      (cur->mode_lines) /* 0x0340 as the mode table leaves it (3H1 0x04F2, 2L3 0x9F00) */
#define MODE_MARGIN     (cur->margin)   /* SENSOR_3H1_ / SENSOR_2L3_COARSE_INTEGRATION_TIME_MAX_MARGIN */
#define GPC0                    0x060           /* PERIC1: the rear sensor's bus, gpc0-0 SCL, gpc0-1 SDA */
#define REAR_MCLK_PIN           4               /* gpc1-4: MCLK0 */
struct snap {
	bool taken;
	uint32_t src0, src1, frm, phy, ctrl, act, fcnt, isrc, err;
};

/*
 * ---- the exposure: the 3H1's coarse integration time, analog gain and digital gain over I2C ----
 *
 * Registers (fimc-is-cis-3h1.c, as facts): 0x0202 the coarse integration time in lines (at least 2, at most the frame's
 * length 0x0340 less 4), 0x0204 the analog gain (0x20 is 1x; the sensor's own least and most at 0x0084 and 0x0086),
 * 0x020E the digital gain (0x100 is 1x, 8.8; its most at 0x1086), 0x0104 the grouped parameter hold around them. The
 * mode's frame stays 1266 lines (30 frames a second): the exposure is at most 1262 lines of 26.3 us, 33.2 ms.
 *
 * The meter: the mean of the green of every 16th 2 x 2 cell across and down the middle half of the frame (about 1900
 * cells), the black level off; the aim 18 % of the range above it (173 of 959). The exposure asked is the one before
 * times aim / mean (a step of at most 8x either way, half the step while streaming), spent on time first, then on
 * analog gain, then on digital gain (at most cam_s9_dgain, 4x unless said). A change written after frame N's end
 * shows in frame N + 3 (the sensor latches it at a frame start, and the next frame has
 * begun integrating already), so each one is measured on the third frame after it.
 */
#define AE_AIM                  ((1023 - BLACK_LEVEL) * 18 / 100)
#define BLACK_LEVEL             64

struct meter {
	uint32_t mean[3];       /* R, G, B less the black level */
	uint32_t clipped;       /* per mille of the green samples */
	uint32_t cells;
};
struct slot_info {
	uint64_t sequence, time;
	uint32_t lines, again, dgain;
};

/* the state one file keeps and others read or write (each defined in the file named) */
/* hakios.exynos_camera_star2.c */
extern bool leaving S9PCAM_SYM(leaving);
/* hakios.exynos_camera_star2_pmic.c */
extern const struct ldo ldos[11] S9PCAM_SYM(ldos);
extern struct hakios_hsi2c pmic_bus S9PCAM_SYM(pmic_bus);
extern uint8_t sensor_addr S9PCAM_SYM(sensor_addr);
extern uint8_t sensor_addr_given S9PCAM_SYM(sensor_addr_given);
extern uint32_t rear_probe S9PCAM_SYM(rear_probe);
extern struct hakios_hsi2c sensor_bus S9PCAM_SYM(sensor_bus);
extern struct hakios_hsi2c rear_bus S9PCAM_SYM(rear_bus);
extern uint8_t rear_addr S9PCAM_SYM(rear_addr);
extern struct hakios_hsi2c tele_bus S9PCAM_SYM(tele_bus);
extern uint8_t tele_addr S9PCAM_SYM(tele_addr);
extern struct cam_path paths[NPATHS] S9PCAM_SYM(paths);
extern struct cam_path *cur S9PCAM_SYM(cur);
extern uint32_t cam_rear S9PCAM_SYM(cam_rear);
extern bool rear_broken S9PCAM_SYM(rear_broken);
extern uint32_t cam_tele S9PCAM_SYM(cam_tele);
extern uint32_t tele_probe S9PCAM_SYM(tele_probe);
extern bool tele_broken S9PCAM_SYM(tele_broken);
extern uint32_t tele_state S9PCAM_SYM(tele_state);
extern vm_offset_t peric0 S9PCAM_SYM(peric0);
extern vm_offset_t peric1 S9PCAM_SYM(peric1);
extern vm_offset_t cmu_top S9PCAM_SYM(cmu_top);
extern uint8_t found[] S9PCAM_SYM(found);
extern bool mine[] S9PCAM_SYM(mine);
extern uint8_t b2ctrl1_found S9PCAM_SYM(b2ctrl1_found);
extern uint8_t b2ctrl2_found S9PCAM_SYM(b2ctrl2_found);
extern bool buck2_mine S9PCAM_SYM(buck2_mine);
extern bool broken S9PCAM_SYM(broken);
extern bool powered S9PCAM_SYM(powered);
/* hakios.exynos_camera_star2_isp.c */
extern vm_offset_t pmu S9PCAM_SYM(pmu);
extern vm_offset_t cmu_isppre S9PCAM_SYM(cmu_isppre);
extern vm_offset_t sysreg_isppre S9PCAM_SYM(sysreg_isppre);
extern vm_offset_t csis S9PCAM_SYM(csis);
extern vm_offset_t dphy S9PCAM_SYM(dphy);
extern vm_offset_t wdma S9PCAM_SYM(wdma);
extern vm_offset_t cdma S9PCAM_SYM(cdma);
extern vm_offset_t mmu S9PCAM_SYM(mmu);
extern vm_offset_t other_cmn[3] S9PCAM_SYM(other_cmn);
extern bool domain_mine S9PCAM_SYM(domain_mine);
extern bool domain_up S9PCAM_SYM(domain_up);
extern bool phy_mine S9PCAM_SYM(phy_mine);
extern bool link_on S9PCAM_SYM(link_on);
extern bool dma_on S9PCAM_SYM(dma_on);
extern bool pattern_on S9PCAM_SYM(pattern_on);
extern bool streaming S9PCAM_SYM(streaming);
extern uint32_t iso_found S9PCAM_SYM(iso_found);
extern uint32_t dphy_reset_found S9PCAM_SYM(dphy_reset_found);
extern uint32_t top_gate_found S9PCAM_SYM(top_gate_found);
extern uint32_t cdma_found[4] S9PCAM_SYM(cdma_found);
extern bool top_gate_mine S9PCAM_SYM(top_gate_mine);
extern bool cdma_mine S9PCAM_SYM(cdma_mine);
extern bool clocks_mine S9PCAM_SYM(clocks_mine);
extern uint32_t cam_ispdiv S9PCAM_SYM(cam_ispdiv);
extern vm_offset_t buffer S9PCAM_SYM(buffer);
extern vm_offset_t frame S9PCAM_SYM(frame);
extern uint64_t buffer_pa S9PCAM_SYM(buffer_pa);
extern bool buffer_busy S9PCAM_SYM(buffer_busy);
extern uint32_t frame_last S9PCAM_SYM(frame_last);
extern uint32_t frame_ends S9PCAM_SYM(frame_ends);
extern uint32_t cam_exp S9PCAM_SYM(cam_exp);
extern uint32_t cam_gain S9PCAM_SYM(cam_gain);
extern uint32_t cam_pack12 S9PCAM_SYM(cam_pack12);
extern uint32_t cam_probe S9PCAM_SYM(cam_probe);
extern uint32_t cam_mmu_probe S9PCAM_SYM(cam_mmu_probe);
/* hakios.exynos_camera_star2_sensor.c */
extern bool sensor_broken S9PCAM_SYM(sensor_broken);
/* hakios.exynos_camera_star2_rear.c */
extern uint32_t rear_ispdiv S9PCAM_SYM(rear_ispdiv);
extern uint32_t rear_tp S9PCAM_SYM(rear_tp);
extern uint32_t rear_rev S9PCAM_SYM(rear_rev);
/* hakios.exynos_camera_star2_tele.c */
extern uint32_t tele_tp S9PCAM_SYM(tele_tp);
/* hakios.exynos_camera_star2_lens.c */
extern uint32_t cam_af S9PCAM_SYM(cam_af);
extern bool af_ok S9PCAM_SYM(af_ok);
extern uint32_t af_at S9PCAM_SYM(af_at);
extern uint32_t af_pending S9PCAM_SYM(af_pending);
/* hakios.exynos_camera_star2_buffer.c */
extern bool others_watched S9PCAM_SYM(others_watched);
extern struct snap snap S9PCAM_SYM(snap);
/* hakios.exynos_camera_star2_sensor.c */
extern uint32_t ae_lines S9PCAM_SYM(ae_lines);
extern uint32_t ae_again S9PCAM_SYM(ae_again);
extern uint32_t ae_dgain S9PCAM_SYM(ae_dgain);
extern uint32_t again_min S9PCAM_SYM(again_min);
extern uint32_t again_max S9PCAM_SYM(again_max);
extern uint32_t dgain_max S9PCAM_SYM(dgain_max);
extern uint32_t cam_ae S9PCAM_SYM(cam_ae);
extern uint32_t cam_ae_frames S9PCAM_SYM(cam_ae_frames);
extern uint32_t cam_dgain S9PCAM_SYM(cam_dgain);
extern uint32_t dma_errors S9PCAM_SYM(dma_errors);
extern uint32_t slot_fix S9PCAM_SYM(slot_fix);
extern uint32_t ring_written S9PCAM_SYM(ring_written);
extern uint32_t ring_checks S9PCAM_SYM(ring_checks);
extern uint32_t cam_bayer S9PCAM_SYM(cam_bayer);
extern uint32_t cam_stride S9PCAM_SYM(cam_stride);
extern const uint8_t bayer_place[4][4] S9PCAM_SYM(bayer_place);
/* hakios.exynos_camera_star2.c */
extern volatile uint32_t shot_ready S9PCAM_SYM(shot_ready);
extern volatile uint32_t shot_asked S9PCAM_SYM(shot_asked);
extern volatile uint32_t shots_closed S9PCAM_SYM(shots_closed);
extern volatile uint32_t stream_done S9PCAM_SYM(stream_done);
extern uint32_t shot_n S9PCAM_SYM(shot_n);
extern uint32_t shot_pattern S9PCAM_SYM(shot_pattern);
extern uint32_t n_camshots S9PCAM_SYM(n_camshots);
extern bool shots_enabled S9PCAM_SYM(shots_enabled);
/* hakios.exynos_camera_star2_shot.c */
extern uint32_t cam_sat S9PCAM_SYM(cam_sat);
/* hakios.exynos_camera_star2_dev.c */
extern lck_mtx_t s9cam_lock S9PCAM_SYM(s9cam_lock);
extern struct slot_info slot_info[RING_SLOTS] S9PCAM_SYM(slot_info);
extern uint64_t stream_newest S9PCAM_SYM(stream_newest);
extern int32_t stream_newest_slot S9PCAM_SYM(stream_newest_slot);
extern bool stream_running S9PCAM_SYM(stream_running);
extern bool stream_failed S9PCAM_SYM(stream_failed);
extern uint32_t asked_sensor S9PCAM_SYM(asked_sensor);
extern uint32_t manual_lines S9PCAM_SYM(manual_lines);
extern uint32_t manual_again S9PCAM_SYM(manual_again);
extern bool manual S9PCAM_SYM(manual);
extern bool manual_pending S9PCAM_SYM(manual_pending);
extern uint64_t manual_until S9PCAM_SYM(manual_until);
extern uint32_t stream_readers S9PCAM_SYM(stream_readers);
extern uint32_t cam_always S9PCAM_SYM(cam_always);
extern volatile bool cam_open S9PCAM_SYM(cam_open);
extern uint64_t last_read S9PCAM_SYM(last_read);

/* the functions one file calls in another */
/* hakios.exynos_camera_star2.c */
int say(const char *format, ...) S9PCAM_SYM(say) __printflike(1, 2);
/* hakios.exynos_camera_star2_pmic.c */
bool buck2_on(void) S9PCAM_SYM(buck2_on);
void buck2_off(void) S9PCAM_SYM(buck2_off);
bool ldo_on(uint32_t i) S9PCAM_SYM(ldo_on);
void ldo_off(uint32_t i) S9PCAM_SYM(ldo_off);
void clock_on(void) S9PCAM_SYM(clock_on);
void power_down(void) S9PCAM_SYM(power_down);
/* hakios.exynos_camera_star2_sensor.c */
uint32_t sensor_get(uint16_t reg, uint8_t *buf, uint32_t len) S9PCAM_SYM(sensor_get);
void look_pins(const char *when) S9PCAM_SYM(look_pins);
/* hakios.exynos_camera_star2_mode.c */
void paths_init(void) S9PCAM_SYM(paths_init);
/* hakios.exynos_camera_star2_isp.c */
bool mmu_translating(void) S9PCAM_SYM(mmu_translating);
bool wait_for(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want, uint32_t us, bool may_sleep) S9PCAM_SYM(wait_for);
/* hakios.exynos_camera_star2_sensor.c */
bool sensor_put(uint16_t reg, uint16_t value, uint32_t bytes) S9PCAM_SYM(sensor_put);
/* hakios.exynos_camera_star2_rear.c */
void rear_bus_look(struct hakios_hsi2c *b) S9PCAM_SYM(rear_bus_look);
void clock0_on(void) S9PCAM_SYM(clock0_on);
void clock0_off(void) S9PCAM_SYM(clock0_off);
void rear_down(void) S9PCAM_SYM(rear_down);
bool rear_up(void) S9PCAM_SYM(rear_up);
/* hakios.exynos_camera_star2_mode.c */
struct s2l3_reg;                        /* hakios.s5k2l3_setfiles.h, made at build time */
bool rear_table(const struct s2l3_reg *t, uint32_t n, const char *what) S9PCAM_SYM(rear_table);
bool rear_mode_load(void) S9PCAM_SYM(rear_mode_load);
/* hakios.exynos_camera_star2_tele.c */
void tele_down(void) S9PCAM_SYM(tele_down);
bool tele_up(void) S9PCAM_SYM(tele_up);
/* hakios.exynos_camera_star2_mode.c */
bool tele_mode_load(void) S9PCAM_SYM(tele_mode_load);
/* hakios.exynos_camera_star2_lens.c */
bool af_move(uint32_t at) S9PCAM_SYM(af_move);
void af_up(void) S9PCAM_SYM(af_up);
void af_down(void) S9PCAM_SYM(af_down);
/* hakios.exynos_camera_star2_buffer.c */
void dma_stop(void) S9PCAM_SYM(dma_stop);
bool dma_quiet(void) S9PCAM_SYM(dma_quiet);
void dma_abort(void) S9PCAM_SYM(dma_abort);
/* hakios.exynos_camera_star2_stream.c */
void stream_stop(void) S9PCAM_SYM(stream_stop);
/* hakios.exynos_camera_star2_link.c */
void link_stop(void) S9PCAM_SYM(link_stop);
void phy_off(void) S9PCAM_SYM(phy_off);
/* hakios.exynos_camera_star2_isp.c */
void isp_down(void) S9PCAM_SYM(isp_down);
void isp_status(const char *step) S9PCAM_SYM(isp_status);
bool isp_up(void) S9PCAM_SYM(isp_up);
/* hakios.exynos_camera_star2_buffer.c */
bool buffer_get(void) S9PCAM_SYM(buffer_get);
void buffer_fill(void) S9PCAM_SYM(buffer_fill);
uint32_t buffer_report(const char *step) S9PCAM_SYM(buffer_report);
/* hakios.exynos_camera_star2_link.c */
void phy_on(void) S9PCAM_SYM(phy_on);
bool link_setup(void) S9PCAM_SYM(link_setup);
/* hakios.exynos_camera_star2_buffer.c */
void dma_start(void) S9PCAM_SYM(dma_start);
void dma_common(void) S9PCAM_SYM(dma_common);
void snap_take(void) S9PCAM_SYM(snap_take);
void dma_log(const char *step) S9PCAM_SYM(dma_log);
void others_watch(bool on) S9PCAM_SYM(others_watch);
/* hakios.exynos_camera_star2_link.c */
bool pattern_frame(void) S9PCAM_SYM(pattern_frame);
/* hakios.exynos_camera_star2_sensor.c */
uint32_t sensor_get16(uint16_t reg) S9PCAM_SYM(sensor_get16);
/* hakios.exynos_camera_star2_link.c */
void phy_setup(void) S9PCAM_SYM(phy_setup);
/* hakios.exynos_camera_star2_buffer.c */
void patch_mean(uint32_t stride) S9PCAM_SYM(patch_mean);
/* hakios.exynos_camera_star2_sensor.c */
void meter(vm_offset_t raw, struct meter *m) S9PCAM_SYM(meter);
bool exposure_put(uint32_t lines, uint32_t again, uint32_t dgain) S9PCAM_SYM(exposure_put);
bool ae_step(const struct meter *m, bool half) S9PCAM_SYM(ae_step);
void gains_read(void) S9PCAM_SYM(gains_read);
bool mode_load(void) S9PCAM_SYM(mode_load);
/* hakios.exynos_camera_star2_buffer.c */
int frame_wait(uint64_t until, uint32_t poll_us) S9PCAM_SYM(frame_wait);
/* hakios.exynos_camera_star2_stream.c */
bool sensor_frame(void) S9PCAM_SYM(sensor_frame);
/* hakios.exynos_camera_star2_isp.c */
bool map_blocks(void) S9PCAM_SYM(map_blocks);
/* hakios.exynos_camera_star2_pmic.c */
bool look_supplies(void) S9PCAM_SYM(look_supplies);
/* hakios.exynos_camera_star2_sensor.c */
bool sensor_up(void) S9PCAM_SYM(sensor_up);
/* hakios.exynos_camera_star2_stream.c */
void all_down(void) S9PCAM_SYM(all_down);
/* hakios.exynos_camera_star2_shot.c */
void shot_failed(const char *why) S9PCAM_SYM(shot_failed);
void shot_send(uint32_t n, bool pattern) S9PCAM_SYM(shot_send);
void shot_run(uint32_t n, bool pattern) S9PCAM_SYM(shot_run);
/* hakios.exynos_camera_star2_dev.c */
void s9dev_make(void) S9PCAM_SYM(s9dev_make);
/* hakios.exynos_camera_star2_rear.c */
void raw_look(int slot, uint64_t frame_no) S9PCAM_SYM(raw_look);
/* hakios.exynos_camera_star2_stream.c */
void stream_loop(void) S9PCAM_SYM(stream_loop);
void shot_loop(void) S9PCAM_SYM(shot_loop);
/* hakios.exynos_camera_star2_rear.c */
void rear_boot_probe(void) S9PCAM_SYM(rear_boot_probe);
/* hakios.exynos_camera_star2_tele.c */
void tele_boot_probe(void) S9PCAM_SYM(tele_boot_probe);

/* XNU's (osfmk/arm/pmap.c), which no header a driver may include declares: a page the VM manages (buffer_get) */
extern boolean_t pmap_valid_page(ppnum_t pn);

#endif /* HAKIOS_EXYNOS_CAMERA_STAR2_INTERNAL_H */
