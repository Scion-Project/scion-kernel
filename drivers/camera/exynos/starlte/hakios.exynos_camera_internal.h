/*
 * hakios.exynos_camera_internal.h: what the files of the Galaxy S9's camera driver (drivers/camera/exynos/starlte/)
 * share, and nothing else includes. hakios.exynos_camera.c's head comment says what the driver does.
 *
 * The files, and what each owns (its functions, and its state: a variable used by one file only is static there):
 *   hakios.exynos_camera.c         what the driver does (the head comment: stages, boot-args, the switch, the
 *                                  limits), the log (say), the boot-args read at init, the camera thread and its
 *                                  stages in order, quiesce
 *   hakios.exynos_camera_pmic.c    the supplies and the sensor clock: the S2MPB02 LDOs and BUCKs of the front camera
 *                                  and the rear one's share (only the registers and values allowed, each read back),
 *                                  CIS_CLK1, the power-down in the module's order, the look at the supplies
 *   hakios.exynos_camera_sensor.c  the front sensor (S5K3H1) on its I2C: register reads and writes, the mode table,
 *                                  the exposure and the auto-exposure (meter, step), the bus look and scan, the
 *                                  power-up and ID (sensor_up)
 *   hakios.exynos_camera_link.c    the CSIS link and its D-PHY: isolation and reset, the settle, the link set up and
 *                                  stopped, the test pattern's frame
 *   hakios.exynos_camera_isp.c     the ISP pipe's power and clocks: the ISPPRE domain and its DTZPC calls, CMU_ISPPRE
 *                                  and CMU_TOP's rate, the SysMMU probe, the blocks mapped, the bounded register wait
 *   hakios.exynos_camera_buffer.c  the camera's 32 MB (the ring, the still, the picture) and the WDMA writing it: the
 *                                  buffer mapped and checked, the DMA started, stopped, aborted and logged, the frame
 *                                  wait
 *   hakios.exynos_camera_stream.c  the stream's state machine: start and stop, a frame of the sensor, the switch
 *                                  between the cameras (and kern.hakios.camera_switch), the session, the loop,
 *                                  everything down
 *   hakios.exynos_camera_shot.c    camshot: a frame demosaiced into a picture (black level, balance, saturation,
 *                                  gamma) and handed to the USB console
 *   hakios.exynos_camera_dev.c     /dev/hakios-camera (open, close, read: the newest frame; write: the commands) and
 *                                  selfread, the kernel's own reader for tests
 *   hakios.exynos_camera_side.c    the front and rear cameras' numbers (CSIS, D-PHY, WDMA, lanes, mode, bus, address)
 *                                  and side_set(), which puts one camera's in
 *
 * The rear camera (hakios.exynos_camera_rear*.c) and the lens (hakios.ak737x.c) are drivers of their own, called
 * through hakios_s9rear_*() and hakios_ak737x_*() below.
 * Included after the kernel's headers. Every symbol one file gives another is linked as hakios_s9cam_<name>
 * (S9CAM_SYM), so that the short names (say, rd, csis, buffer) take no name of the kernel's: a new one gets S9CAM_SYM
 * too. The order of the files' functions, and every function's body, are hakios.exynos_camera.c's as it was one file
 * (tools/camera-seq/split-check.py); the S9+'s driver (../star2lte/) has the same files.
 */
#ifndef HAKIOS_EXYNOS_CAMERA_INTERNAL_H
#define HAKIOS_EXYNOS_CAMERA_INTERNAL_H

#define S9CAM_SYM_STR2(x)	#x
#define S9CAM_SYM_STR(x)	S9CAM_SYM_STR2(x)
#define S9CAM_SYM(name)	__asm__(S9CAM_SYM_STR(__USER_LABEL_PREFIX__) "hakios_s9cam_" #name)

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
#define NLDOS           (sizeof(ldos) / sizeof(ldos[0]))

/* ---- the sensor's bus ---- */

#define SENSOR          0x35            /* the device tree's (fimc-is-3h1@35, reg = <53>): 7 bits */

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
void hakios_ak737x_up(void);
void hakios_ak737x_shot(vm_offset_t raw, uint32_t stride, uint32_t width, uint32_t height);
#define PMU_DPHY_ISO_CSIS1      iso_off         /* (CSIS1 and CSIS3's M0S4S2: 0x730; CSIS0's M4S4, the display's too: 0x70C) */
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
#define FRAME_W                 frame_w         /* 1632 x 1224, the front camera's mode; 2016 x 1512, the rear's */
#define FRAME_H                 frame_h
#define MAX_W                   2016            /* the widest frame: the line buffers' size */
#define LINE_BYTES              (FRAME_W * 2)   /* the WDMA's RAW10 (PACK12 off): a pixel in 16 bits, little-endian, [9:0] */
#define BUF_BYTES               slot_bytes      /* 4 MB (the front's); the rear camera's frame takes 6098944 */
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
#define RING_SLOTS              4u
#define SLOT_BYTES              BUF_BYTES       /* a raw frame's place: 3264 x 1224 = 3995136 bytes, in 4 MB */
#define STILL_OFF               (RING_SLOTS * SLOT_BYTES)       /* camshot's copy of a frame of the stream */
#define RGB_OFF                 (STILL_OFF + SLOT_BYTES)        /* camshot's picture */
#define MODE_LINES      mode_lines      /* 0x04F2: 0x0340 as the front's table leaves it */
#define MODE_MARGIN     mode_margin     /* 4: SENSOR_3H1_COARSE_INTEGRATION_TIME_MAX_MARGIN */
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
	uint32_t sensor;                /* the camera that took it (cam_switch=1: the frames' header says this one) */
};

/* the state one file keeps and others read or write (each defined in the file named) */
/* hakios.exynos_camera.c */
extern bool leaving S9CAM_SYM(leaving);
/* hakios.exynos_camera_pmic.c */
extern const struct ldo ldos[4] S9CAM_SYM(ldos);
extern struct hakios_hsi2c pmic_bus S9CAM_SYM(pmic_bus);
extern uint8_t sensor_addr S9CAM_SYM(sensor_addr);
extern uint8_t sensor_addr_given S9CAM_SYM(sensor_addr_given);
extern struct hakios_hsi2c sensor_bus S9CAM_SYM(sensor_bus);
extern struct hakios_hsi2c *sbus S9CAM_SYM(sbus);
extern vm_offset_t peric0 S9CAM_SYM(peric0);
extern vm_offset_t peric1 S9CAM_SYM(peric1);
extern vm_offset_t cmu_top S9CAM_SYM(cmu_top);
extern uint8_t found[NLDOS] S9CAM_SYM(found);
extern uint8_t b2ctrl1_found S9CAM_SYM(b2ctrl1_found);
extern uint8_t b2ctrl2_found S9CAM_SYM(b2ctrl2_found);
extern bool broken S9CAM_SYM(broken);
extern bool powered S9CAM_SYM(powered);
extern uint32_t cam_af S9CAM_SYM(cam_af);
extern uint32_t cam_rear S9CAM_SYM(cam_rear);
extern uint32_t cam_switch S9CAM_SYM(cam_switch);
extern struct camsw camsw S9CAM_SYM(camsw);
/* hakios.exynos_camera_isp.c */
extern uint64_t csis_pa S9CAM_SYM(csis_pa);
extern uint64_t phy_pa S9CAM_SYM(phy_pa);
extern uint64_t wdma_pa S9CAM_SYM(wdma_pa);
extern uint32_t phy_bytes S9CAM_SYM(phy_bytes);
extern uint32_t iso_off S9CAM_SYM(iso_off);
extern uint32_t dphy_reset_bit S9CAM_SYM(dphy_reset_bit);
extern uint32_t dphy_base S9CAM_SYM(dphy_base);
extern bool dphy_bias S9CAM_SYM(dphy_bias);
extern uint32_t cam_lanes S9CAM_SYM(cam_lanes);
extern uint32_t cam_settle S9CAM_SYM(cam_settle);
extern uint32_t cam_interleave S9CAM_SYM(cam_interleave);
extern uint32_t ch_format[4] S9CAM_SYM(ch_format);
extern uint32_t ch_vc[4] S9CAM_SYM(ch_vc);
extern uint32_t frame_w S9CAM_SYM(frame_w);
extern uint32_t frame_h S9CAM_SYM(frame_h);
extern uint32_t slot_bytes S9CAM_SYM(slot_bytes);
extern uint32_t mode_lines S9CAM_SYM(mode_lines);
extern uint32_t mode_margin S9CAM_SYM(mode_margin);
extern uint32_t line_ns S9CAM_SYM(line_ns);
extern uint32_t dma_mux_off S9CAM_SYM(dma_mux_off);
extern uint32_t dma_mux_found S9CAM_SYM(dma_mux_found);
extern bool dma_mux_mine S9CAM_SYM(dma_mux_mine);
extern bool sensor_hold S9CAM_SYM(sensor_hold);
extern uint32_t frame_xform S9CAM_SYM(frame_xform);
extern uint32_t cam_rear_turn S9CAM_SYM(cam_rear_turn);
extern uint32_t cam_front_xform S9CAM_SYM(cam_front_xform);
extern uint32_t cam_rear_xform S9CAM_SYM(cam_rear_xform);
extern const char *csis_name S9CAM_SYM(csis_name);
extern const char *cam_name S9CAM_SYM(cam_name);
extern vm_offset_t pmu S9CAM_SYM(pmu);
extern vm_offset_t cmu_isppre S9CAM_SYM(cmu_isppre);
extern vm_offset_t sysreg_isppre S9CAM_SYM(sysreg_isppre);
extern vm_offset_t csis S9CAM_SYM(csis);
extern vm_offset_t dphy S9CAM_SYM(dphy);
extern vm_offset_t wdma S9CAM_SYM(wdma);
extern vm_offset_t cdma S9CAM_SYM(cdma);
extern vm_offset_t mmu S9CAM_SYM(mmu);
extern vm_offset_t other_cmn[3] S9CAM_SYM(other_cmn);
extern bool domain_mine S9CAM_SYM(domain_mine);
extern bool domain_up S9CAM_SYM(domain_up);
extern bool phy_mine S9CAM_SYM(phy_mine);
extern bool link_on S9CAM_SYM(link_on);
extern bool dma_on S9CAM_SYM(dma_on);
extern bool pattern_on S9CAM_SYM(pattern_on);
extern bool streaming S9CAM_SYM(streaming);
extern uint32_t iso_found S9CAM_SYM(iso_found);
extern uint32_t dphy_reset_found S9CAM_SYM(dphy_reset_found);
extern uint32_t top_gate_found S9CAM_SYM(top_gate_found);
extern uint32_t cdma_found[4] S9CAM_SYM(cdma_found);
extern bool top_gate_mine S9CAM_SYM(top_gate_mine);
extern bool cdma_mine S9CAM_SYM(cdma_mine);
extern bool clocks_mine S9CAM_SYM(clocks_mine);
extern uint32_t cam_ispdiv S9CAM_SYM(cam_ispdiv);
extern vm_offset_t buffer S9CAM_SYM(buffer);
extern vm_offset_t frame S9CAM_SYM(frame);
extern uint64_t buffer_pa S9CAM_SYM(buffer_pa);
extern bool buffer_busy S9CAM_SYM(buffer_busy);
extern uint32_t frame_last S9CAM_SYM(frame_last);
extern uint32_t frame_ends S9CAM_SYM(frame_ends);
extern uint32_t cam_exp S9CAM_SYM(cam_exp);
extern uint32_t cam_gain S9CAM_SYM(cam_gain);
extern uint32_t cam_pack12 S9CAM_SYM(cam_pack12);
extern uint32_t cam_probe S9CAM_SYM(cam_probe);
extern uint32_t cam_mmu_probe S9CAM_SYM(cam_mmu_probe);
extern uint32_t cam_cached S9CAM_SYM(cam_cached);
extern vm_offset_t buffer_cached S9CAM_SYM(buffer_cached);
/* hakios.exynos_camera_sensor.c */
extern bool sensor_broken S9CAM_SYM(sensor_broken);
/* hakios.exynos_camera_buffer.c */
extern bool others_watched S9CAM_SYM(others_watched);
extern struct snap snap S9CAM_SYM(snap);
/* hakios.exynos_camera_sensor.c */
extern uint32_t ae_lines S9CAM_SYM(ae_lines);
extern uint32_t ae_again S9CAM_SYM(ae_again);
extern uint32_t ae_dgain S9CAM_SYM(ae_dgain);
extern uint32_t again_min S9CAM_SYM(again_min);
extern uint32_t again_max S9CAM_SYM(again_max);
extern uint32_t dgain_max S9CAM_SYM(dgain_max);
extern uint32_t cam_ae S9CAM_SYM(cam_ae);
extern uint32_t cam_ae_frames S9CAM_SYM(cam_ae_frames);
extern uint32_t cam_dgain S9CAM_SYM(cam_dgain);
extern uint32_t dma_errors S9CAM_SYM(dma_errors);
extern uint32_t slot_fix S9CAM_SYM(slot_fix);
extern uint32_t ring_written S9CAM_SYM(ring_written);
extern uint32_t ring_checks S9CAM_SYM(ring_checks);
extern uint32_t cam_bayer S9CAM_SYM(cam_bayer);
extern uint32_t cam_stride S9CAM_SYM(cam_stride);
extern const uint8_t bayer_place[4][4] S9CAM_SYM(bayer_place);
/* hakios.exynos_camera.c */
extern volatile uint32_t shot_ready S9CAM_SYM(shot_ready);
extern volatile uint32_t shot_asked S9CAM_SYM(shot_asked);
extern volatile uint32_t shots_closed S9CAM_SYM(shots_closed);
extern volatile uint32_t stream_live S9CAM_SYM(stream_live);
extern volatile uint32_t stream_done S9CAM_SYM(stream_done);
extern uint32_t shot_n S9CAM_SYM(shot_n);
extern uint32_t shot_pattern S9CAM_SYM(shot_pattern);
extern uint32_t n_camshots S9CAM_SYM(n_camshots);
extern bool shots_enabled S9CAM_SYM(shots_enabled);
/* hakios.exynos_camera_shot.c */
extern uint32_t cam_sat S9CAM_SYM(cam_sat);
/* hakios.exynos_camera_stream.c */
extern lck_grp_t s9cam_grp S9CAM_SYM(s9cam_grp);
extern lck_mtx_t s9cam_lock S9CAM_SYM(s9cam_lock);
extern struct slot_info slot_info[RING_SLOTS] S9CAM_SYM(slot_info);
extern uint64_t stream_newest S9CAM_SYM(stream_newest);
extern int32_t stream_newest_slot S9CAM_SYM(stream_newest_slot);
extern bool stream_running S9CAM_SYM(stream_running);
extern bool stream_failed S9CAM_SYM(stream_failed);
extern uint32_t asked_sensor S9CAM_SYM(asked_sensor);
extern uint32_t manual_lines S9CAM_SYM(manual_lines);
extern uint32_t manual_again S9CAM_SYM(manual_again);
extern bool manual S9CAM_SYM(manual);
extern bool manual_pending S9CAM_SYM(manual_pending);
extern uint64_t manual_until S9CAM_SYM(manual_until);
extern uint32_t stream_readers S9CAM_SYM(stream_readers);
extern uint32_t cam_always S9CAM_SYM(cam_always);
extern volatile bool cam_open S9CAM_SYM(cam_open);
extern uint64_t last_read S9CAM_SYM(last_read);
/* hakios.exynos_camera_dev.c */
extern uint32_t selfread_focus S9CAM_SYM(selfread_focus);
extern uint32_t selfread_x S9CAM_SYM(selfread_x);
extern uint32_t selfread_y S9CAM_SYM(selfread_y);
extern uint32_t selfread_switch S9CAM_SYM(selfread_switch);
/* hakios.exynos_camera_side.c */
extern uint32_t side_exp[2] S9CAM_SYM(side_exp);
extern uint32_t side_ispdiv[2] S9CAM_SYM(side_ispdiv);
extern struct hakios_hsi2c *side_bus[2] S9CAM_SYM(side_bus);
extern uint8_t side_addr[2] S9CAM_SYM(side_addr);
extern uint8_t side_addr_given[2] S9CAM_SYM(side_addr_given);

/* the functions one file calls in another */
/* hakios.exynos_camera.c */
int say(const char *format, ...) S9CAM_SYM(say) __printflike(1, 2);
/* hakios.exynos_camera_pmic.c */
bool buck2_on(void) S9CAM_SYM(buck2_on);
bool ldo_on(uint32_t i) S9CAM_SYM(ldo_on);
bool rear_sensor_up(void) S9CAM_SYM(rear_sensor_up);
void clock_on(void) S9CAM_SYM(clock_on);
void power_down(void) S9CAM_SYM(power_down);
/* hakios.exynos_camera_sensor.c */
uint32_t sensor_get(uint16_t reg, uint8_t *buf, uint32_t len) S9CAM_SYM(sensor_get);
void look_pins(const char *when) S9CAM_SYM(look_pins);
/* hakios.exynos_camera_isp.c */
bool mmu_translating(void) S9CAM_SYM(mmu_translating);
bool wait_for(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want, uint32_t us, bool may_sleep) S9CAM_SYM(wait_for);
/* hakios.exynos_camera_sensor.c */
bool sensor_put(uint16_t reg, uint16_t value, uint32_t bytes) S9CAM_SYM(sensor_put);
/* hakios.exynos_camera_buffer.c */
void dma_stop(void) S9CAM_SYM(dma_stop);
bool dma_quiet(void) S9CAM_SYM(dma_quiet);
void dma_abort(void) S9CAM_SYM(dma_abort);
/* hakios.exynos_camera_stream.c */
void stream_stop(void) S9CAM_SYM(stream_stop);
/* hakios.exynos_camera_link.c */
void link_stop(void) S9CAM_SYM(link_stop);
void phy_off(void) S9CAM_SYM(phy_off);
/* hakios.exynos_camera_isp.c */
void isp_down(void) S9CAM_SYM(isp_down);
void isp_status(const char *step) S9CAM_SYM(isp_status);
bool isp_up(void) S9CAM_SYM(isp_up);
/* hakios.exynos_camera_buffer.c */
bool buffer_get(void) S9CAM_SYM(buffer_get);
void buffer_fill(void) S9CAM_SYM(buffer_fill);
uint32_t buffer_report(const char *step) S9CAM_SYM(buffer_report);
/* hakios.exynos_camera_link.c */
void phy_on(void) S9CAM_SYM(phy_on);
bool link_setup(void) S9CAM_SYM(link_setup);
/* hakios.exynos_camera_buffer.c */
void dma_start(void) S9CAM_SYM(dma_start);
void dma_common(void) S9CAM_SYM(dma_common);
void snap_take(void) S9CAM_SYM(snap_take);
void dma_log(const char *step) S9CAM_SYM(dma_log);
void others_watch(bool on) S9CAM_SYM(others_watch);
/* hakios.exynos_camera_link.c */
bool pattern_frame(void) S9CAM_SYM(pattern_frame);
void phy_setup(void) S9CAM_SYM(phy_setup);
/* hakios.exynos_camera_buffer.c */
void patch_mean(uint32_t stride) S9CAM_SYM(patch_mean);
/* hakios.exynos_camera_sensor.c */
void meter(vm_offset_t raw, struct meter *m) S9CAM_SYM(meter);
bool exposure_put(uint32_t lines, uint32_t again, uint32_t dgain) S9CAM_SYM(exposure_put);
bool ae_step(const struct meter *m, bool half) S9CAM_SYM(ae_step);
bool mode_load(void) S9CAM_SYM(mode_load);
/* hakios.exynos_camera_buffer.c */
int frame_wait(uint64_t until, uint32_t poll_us) S9CAM_SYM(frame_wait);
/* hakios.exynos_camera_stream.c */
bool sensor_frame(void) S9CAM_SYM(sensor_frame);
/* hakios.exynos_camera_isp.c */
bool map_blocks(void) S9CAM_SYM(map_blocks);
/* hakios.exynos_camera_pmic.c */
bool look_supplies(void) S9CAM_SYM(look_supplies);
/* hakios.exynos_camera_sensor.c */
bool sensor_up(void) S9CAM_SYM(sensor_up);
/* hakios.exynos_camera_stream.c */
void all_down(void) S9CAM_SYM(all_down);
/* hakios.exynos_camera_shot.c */
void shot_failed(const char *why) S9CAM_SYM(shot_failed);
void shot_send(uint32_t n, bool pattern) S9CAM_SYM(shot_send);
void shot_run(uint32_t n, bool pattern) S9CAM_SYM(shot_run);
/* hakios.exynos_camera_stream.c */
void switch_ask(uint32_t which, const char *who) S9CAM_SYM(switch_ask);
/* hakios.exynos_camera_dev.c */
void s9dev_make(void) S9CAM_SYM(s9dev_make);
void selfread_thread(void *arg, __unused wait_result_t result) S9CAM_SYM(selfread_thread);
/* hakios.exynos_camera_stream.c */
void stream_loop(void) S9CAM_SYM(stream_loop);
void shot_loop(void) S9CAM_SYM(shot_loop);
/* hakios.exynos_camera_side.c */
void rear_side(void) S9CAM_SYM(rear_side);
void side_set(bool rear) S9CAM_SYM(side_set);

#endif /* HAKIOS_EXYNOS_CAMERA_INTERNAL_H */
