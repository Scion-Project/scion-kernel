#define HAKIOS_SOC_FIXED
/*
 * The Galaxy S9's cameras (starlte, Exynos 9810): the front camera, a Samsung S5K3H1 (Android's camera 1,
 * "fimc-is_sensor_3h1"), from its supplies to one raw frame in memory, without the ISP's libraries. Only with boot-arg
 * cam_s9=N on this phone; nothing is written at cam_s9=0 (the default). Every address and number below belongs to this
 * phone, from its device tree and the S9 kernel's camera driver (fimc-is2), read as data.
 *
 * STAGE 1, THE SENSOR (cam_s9=1, 2)
 *   the sensor     0x35 (7 bits; 0x6A as Samsung's node name writes it) on hsi2c@108F0000, the second I2C of USI08
 *                  of PERIC1 ("USI08_I2C"), 400 kHz; its pins gpp5-2 (SCL) and gpp5-3 (SDA), function 3 ("on_i2c"),
 *                  function 0, inputs, when it is off ("off_i2c"). 16-bit register addresses, MIPI CCS's map: the
 *                  model ID at 0x0000 (16 bits), the revision at 0x0002, the frame count at 0x0005 (0xff: not
 *                  streaming), mode_select at 0x0100
 *   reset          gpg2-5 of PERIC0's GPIO (0x104300C0), an output, high = running
 *   MCLK           CIS_CLK1 of CMU_TOP (0x1A240000): MUX_CLKCMU_CIS_CLK1 0x101C [0] (0: OSCCLK, 26 MHz), the divider
 *                  0x1818 [4:0], the gate 0x201C (bit 20 manual, 21 on), its Q-channel 0x3008; Android asks 26 MHz
 *                  (exynos9810_fimc_is_sensor_mclk_on), which is OSCCLK undivided. Out on gpc1-5 of PERIC1's GPIO
 *                  (0x10830080), function 2 ("fimc_is_mclk1_fn"); output low (function 1) when off
 *   the supplies   all five on the S2MPB02 (0x59 on hsi2c@10920000, USI10 of PERIC1: the flashlight's chip, see
 *                  hakios.s2mpb02_torch.c). An LDO's control register: bit 7 on, [6:0] the voltage, 600 mV + n steps
 *                  (12.5 mV for LDOs 1-5, 25 mV for 6-18):
 *                    VDDD_1.05V_VT   LDO5,  L5CTRL  0x22, 1.05 V = 36 (0x24)
 *                    VDDIO_1.8V_VT   LDO6,  L6CTRL  0x23, 1.8 V  = 48 (0x30)
 *                    VDDA_2.8V_VT    LDO13, L13CTRL 0x2A, 2.8 V  = 88 (0x58)
 *                    VDDAF_2.8V_VT   LDO16, L16CTRL 0x2D, 2.8 V  = 88 (0x58)
 *                  and BUCK2, VDD_EXT_1P3_PB02, 1.3 V: B2CTRL1 0x0D [7:6] the enable (3 on, the regulator's enable
 *                  mask 0xC0), B2CTRL2 0x0E the voltage, 400 mV + 6.25 mV n: 1.3 V = 144 (0x90); enable time 100 us.
 *                  The star boards define USE_BUCK2_REGULATOR_CONTROL (fimc-is-vendor-config_star.h), and the 3H1's
 *                  module file then switches BUCK2 on first and off last: the 1.3 V the low-voltage LDOs (VDDD's
 *                  LDO5 among them) are made from. Without it VDDD is "on" with nothing behind it, and the sensor does
 *                  not answer (the first phone run, 2 November: 0x35 NACKed, INT_STAT's no-device bit, 0x400)
 *   power-up       (the module file's, fimc-is-device-module-3h1.c, star's): CIS_CLK1 on at 26 MHz; reset low; BUCK2
 *                  at 1.3 V and on; VDDAF on; VDDA on; VDDIO on; VDDD at 1.05 V and on, 1 ms; the bus pins to I2C, 10
 *                  us; reset high; MCLK out on its pin, 9 ms. Each supply is given 200 us (the regulator's enable
 *                  times are 100 us for a buck, 180 us for an LDO). If the model ID is not read: 20 ms more and again,
 *                  then the bus's and the pins' registers logged and the bus scanned (below)
 *   power-down     MCLK's pin to an output, low; reset low; the bus pins back to inputs; VDDAF, VDDD, VDDA, VDDIO off,
 *                  BUCK2 off (the module file's order); CIS_CLK1's gate, Q-channel, mux and divider as found. BUCK2's
 *                  voltage register stays at 1.3 V, the value Linux's regulator core gives it at boot (min = max)
 *   the scan       only when the sensor does not answer at 0x35: a one-byte READ at every 7-bit address 0x08-0x77
 *                  (nothing is written to anyone), the addresses that acknowledge listed; then, of those, only the
 *                  other addresses a 3H1 can be strapped to (0x10, 0x1A, 0x20, 0x2D, 0x36, 0x5A: never 0x50-0x57, an
 *                  EEPROM's) are asked for the model ID (a 16-bit register address written, two bytes read), and
 *                  one that gives an ID other than 0 and 0xffff is used for the run. cam_s9_addr=A forces one
 *
 * STAGE 2, CSIS1 AND ITS DMA (cam_s9=3, 4)
 *   the domain     ISPPRE (pd-isppre@14064048): the PMU's ISPPRE_CONFIGURATION 0x14064048 [3:0] = 0xF, its STATUS
 *                  0x1406404C [3:0] waited for 0xF (pmucal isppre_on); off: [3:0] = 0, STATUS 0. Its parent in the
 *                  device tree is pd-dpu (DPU_STATUS 0x14064024), which the display keeps on: checked, never touched.
 *                  need_smc = 0x16210004: after the power comes, SMC 0x82000410 (1, 0x16210004, 0), the DTZPC
 *                  restore (exynos_pd_tz_restore; without it the bus refuses the first access, an SError, as the G3D
 *                  did in hakios.mali.c); before it goes, the low-power setting of pmucal_lpm_init for it,
 *                  MEMORY_ISPPRE_OPTION 0x14064730 [1:0] = 2, then SMC 0x82000410 (0, 0x16210004, 0), the DTZPC save.
 *                  A domain found on is used as it is: no SMC, and it is left on.
 *   its clocks     CMU_ISPPRE 0x16200000: PLL_CON0_MUX_CLKCMU_ISPPRE_BUS_USER +0x100 (bit 4: CMU_TOP's
 *                  CLKCMU_ISPPRE_BUS rather than OSCCLK, bit 7 busy), DIV_CLK_ISPPRE_BUSP +0x1804; the Q-channels
 *                  (GATE_IS_ISPPRE_CSISn in the clock driver are Q-channels: bit 0 hardware gating, bit 1 the clock
 *                  requested) of the four CSISs +0x3020-0x302C (Linux's sensor path asks all four on), the PDP's
 *                  DMA +0x3038 and the SysMMU +0x305C: bit 1 set (put back as found when the domain was found on).
 *                  CMU_TOP's CLKCMU_ISPPRE_BUS: mux 0x1094 [1:0], divider 0x1890 [3:0], gate 0x209C (bit 20 manual,
 *                  21 on): the gate held on for the run and put back as found
 *   CSIS1          the link, 0x16240000 (fimc-is-hw-csi-v5_1.h): CSIS_VERSION 0x0, CSIS_CMN_CTRL 0x4 (bit 0 CSI_EN, 1
 *                  SW_RESET, [9:8] the lanes less one, [11:10] INTERLEAVE_MODE, [19:16] UPDATE_SHADOW, 20 QCHANNEL_EN,
 *                  21 PHY_SEL: 0 D-PHY), INT_MSK0/SRC0 0x10/0x14 (FRAMESTART [27:24], FRAMEEND [23:20], ERR_SOT_HS
 *                  [19:16], LOST_FS [15:12], LOST_FE [11:8], OVER 4, WRONG_CFG 3, ECC 2, CRC 1, ID 0), INT_MSK1/SRC1
 *                  0x18/0x1C (VRESOL [15:12], HRESOL [11:8] mismatches), ISP_CONFIG_CHn 0x40 + 0x10 n (VC [1:0],
 *                  DATAFORMAT [7:2], PIXEL_MODE [13:12]: 1 dual), ISP_RESOL_CHn 0x44 + 0x10 n (height [31:16],
 *                  width [15:0]), FRM_CNT_CH0 0x100, PHY_STATUS 0x700, PHY_CMN_CTRL 0x704 (bit 0 the clock lane,
 *                  [4:1] the data lanes). The reset: SW_RESET set and waited for to clear, 10 x 10 us.
 *   its WDMA       VC0's at 0x162C0000: DMA0_CTRL 0x0 (bit 0 the output on, 1 UPDT_PTR_EN, [4:2] UPDT_FRAMEPTR),
 *                  DMA0_FMT 0x4 ([1:0] 0 RAW10, 3 PACK12, 4 the storage: 0 legacy, 5 the dimension: 0 2D),
 *                  DMA0_ADDR1-8 0x10-0x2C (32-bit addresses: all eight given the one buffer, as csi_hw_s_dma_addr
 *                  does), DMA0_ACT_CTRL 0x30, DMA0_RESOL 0x40 [13:0] the width, DMA0_FCNTSEQ_STAT 0x54; its DMA
 *                  common at +0x400: DMA_DATA_CTRL 0x0 (bit 0 the input: 0 OTF), DMA_INT_MASK 0x4 (0x00F11F00, the
 *                  BSP's), DMA_INT_SRC 0x8 (write 1 to clear: FRM_START bit 4, FRM_END 8, DMA_ERROR 12, ABORT_DONE
 *                  16, OTF_OVERLAP 20, for VC0), DMA_ERR_CODE 0x18, OTF_FORMAT 0x1C (0 RAW10). The other CSISs' DMA
 *                  commons (0x162B0400, 0x162D0400, 0x162E0400) are read, never written, for the log
 *   the DMA common 0x162F0000, of all four CSISs (fimc_is@16290000's first region): COMMON_DMA_ARB_PRI 0x0 ([3:2] 1,
 *                  [1:0] 2), COMMON_DMA_CTRL 0x8 (bit 1 IP_PROCESSING), COMMON_DMA_SRAM_SPLIT 0xC (0x140 each),
 *                  COMMON_DMA_MATRIX 0x10 (0), as csi_hw_s_dma_common sets them; its test pattern generator:
 *                  TEST_PATTERN_ENABLE 0x20 (bit 31 on, 30 two pixels a clock, [29:0] the vertical blank in clocks),
 *                  TEST_PATTERN_CTRL 0x24 (V-to-H blank [23:16] 16, H blank [15:8] 8, H-to-V blank [7:0] 2),
 *                  TEST_PATTERN_RESOL 0x28 (height [29:16], width [13:0]). With the pattern on, Android does not
 *                  enable the link (csi_stream_on): the pattern stands in for it
 *   the D-PHY      M0S4S2's slave 0 (CSIS1): its isolation in the PMU at 0x14060730 (bit 0: 1 bypassed, the PHY in
 *                  use; shared with CSIS3), its reset bit 2 of SYSREG_ISPPRE's 0x16210500 (cleared, then set: running)
 *                  (phy-exynos8895-mipi.c, the device tree's dphy_m0s4s2_csis1). Its registers at 0x16180000 (the
 *                  CSIS1 node's second region): DPHY_ACTRL_SC_06 +0x1018 = 2, DPHY_DCTRL_SC_02 +0x1084 [7:0] = 1
 *                  (CLKSETTLECTL), and for each of the two lanes (lane n at +0x400 n): DPHY_ACTRL_SDn_08 +0x143C
 *                  [6:5] = 0 (the skew delay), DPHY_DCTRL_SDn_05 +0x14AC bit 2 = 1 (HS_MODE_SEL, below 1.5 Gb/s),
 *                  DPHY_DCTRL_SDn_06 +0x14B0 [7:0] = the settle, DPHY_DCTRL_SDn_13 +0x14E0 bit 0 = 0 (no skew
 *                  calibration below 1.5 Gb/s) (csi_hw_s_phy_default_value, csi_hw_s_phy_config)
 *   the SysMMU     sysmmu@16310000 ("3AAM, 3AA, PDP": the CSIS nodes' iommus): MMU_CTRL 0x0 (bit 0 on), MMU_CFG 0x4,
 *                  MMU_STATUS 0x8, MMU_VERSION 0x34, read only and only with cam_s9_mmu_probe=1. Off (its reset
 *                  state after the domain's power-on), it passes the DMA's addresses through: the buffer's physical
 *                  address is the DMA's. Found on, there is no frame: this driver gives it no table. Unprobed (the
 *                  default), it is taken as off and never touched
 *   the buffer     4 MB below 4 GB (the WDMA's addresses are 32 bits). XNU has no memory there on the S9 (its RAM is
 *                  the bank from 0x880000000: kmem's "below 4 GB" never succeeds), so it is physical memory XNU does
 *                  not manage: the camera's 32 MB, EXYNOS9810_MEM_CAMERA_* in sys/hakios.exynos9810_mem.h (the raw
 *                  frames, then camshot's picture; 0xD8000000 on the UEFI loader's table, 0xDE000000 on the iOS 27
 *                  path's own table in xnu), above the display's buffers; never 0xF0000000 and above (the modem's, ABOX's).
 *                  Mapped once through IOKit, write-combined (hakios_physmap_wc()), never with ml_io_map()
 *                  (io_submap is 8 MB); filled with 0xA5 first, so that what the DMA wrote shows
 *
 * STAGE 3, A FRAME (cam_s9=5)
 *   the mode       1632 x 1224 RAW10 at 30 frames a second, two lanes at 719 Mb/s, VC0 (module-3h1's mode 5, with the
 *                  embedded data on CH2 as its CSI_MODE_VC_DT config gives it): setfile A's (the device tree's
 *                  "default") table sensor_3h1_setfile_A_1632x1224_30fps, 86 16-bit writes taken as given, after 3 ms
 *                  (sensor_cis_set_registers); then 0x3092 = 0 (no companion chip: sensor_3h1_cis_mode_change). The
 *                  table leaves 0x0340 (frame length) 0x04F2 lines, 0x0342 (line length) 0x2970 pixel clocks of
 *                  403.6 MHz: 26.3 us a line, 33.3 ms a frame. The exposure: coarse integration 0x0202 (cam_s9_exp,
 *                  1000 lines unless said; at most the frame's less 4) and analog gain 0x0204 (cam_s9_gain, 0x40:
 *                  32 is 1x, sensor_cis_calc_again_code)
 *   the settle     36 (fimc-is-hw-settle-10nm-lpp.h at 720 Mb/s, the table fimc-is-v6_0_0's chain takes)
 *   stream on      0x0104 = 0 (group hold off), 8 ms, 0x6028 = 0x4000, 0x0100 = 1, 0x0216 = 0 (no WDR)
 *                  (sensor_3h1_cis_stream_on); the frame count 0x0005 leaves 0xff
 *   the link       csi_hw_enable: UPDATE_SHADOW 0xF, PHY_SEL 0, the clock lane on, QCHANNEL_EN 0, CSI_EN 1
 *   stream off     0x0104 = 0, 0x6028 = 0x4000, 0x0100 = 0; the frame count back to 0xff. The link: lanes off,
 *                  CSI_EN 0, QCHANNEL_EN 1 (csi_hw_disable), the reset; the WDMA's output off
 *
 * THE STEPS. cam_s9=N makes the first N and stops; each is said before it is taken:
 *   1  reads   the pins, CMU_TOP's CIS_CLK1, the two buses as found, the S2MPB02's ID and the four LDOs' registers
 *   2  writes  the sensor powered up, its model ID, revision, frame count and mode read; powered down again (at 5:
 *              kept up for step 5)
 *   3  writes  the ISPPRE domain on (and its DTZPC restore), its clocks; reads CSIS1's version, its WDMA, the DMA
 *              common (the SysMMU's state with cam_s9_mmu_probe=1)
 *   4  writes  the D-PHY's isolation off and its reset released, CSIS1 reset and set up for 1632 x 1224 RAW10, the
 *              buffer given to VC0's WDMA (a stale DMA abort request in its DMA_CMN_CTRL cleared first), the test
 *              pattern generator on: first as Android has it, CSIS1's link left off (csi_stream_on with pattern_en),
 *              500 ms; if no frame has started on CSIS1's WDMA by then, the pattern off and on again with the link
 *              enabled as csi_hw_enable does (no clock lane: no sensor), 1.5 s; then the WDMA and the pattern off. The
 *              other three CSISs' DMA interrupts are unmasked for the while (put back after), so the log says which
 *              WDMA the pattern reached if not CSIS1's. The buffer's checksum, its first bytes, how much of it changed
 *   5  writes  the sensor's mode table, the D-PHY's settle for 719 Mb/s, the link on, the ring (four 4 MB slots)
 *              given to VC0's WDMA's eight frame pointers, streaming; the auto-exposure: the green of the frame's middle
 *              metered on every third frame and the exposure stepped towards 18 % grey (coarse integration time, then
 *              analog gain, then digital gain, within the mode's 1266-line frame) until it is there or
 *              cam_s9_ae_frames frames have passed (15 unless said); that frame is the one taken: the WDMA off, streaming off; the
 *              counters, the link's errors, the checksum and the mean of a 64 x 64 patch in the middle (a black frame
 *              reads about 64 in 10 bits)
 *   6  camshot: steps 1 to 5 as above at the start, then the thread stays for the USB console's "camshot [N] [tp]"
 *              (hakios.dwc3.c, usb_gadget=5): each one makes steps 2 to 5 again (with "tp", 3 and 4: the test pattern),
 *              everything off again, then the frame demosaiced on the processor (bilinear, the whole 1632 x 1224 at
 *              N = 1, every Nth pixel at N; the black level off, a grey-world balance kept to sane gains, a saturation,
 *              a gamma of about 1/2.2) and handed to the USB link, which sends it as it sends a shot of the panel. A
 *              capture that fails says "usb: camshot failed: ..." with CSIS1's and the WDMA's status.
 *              tools/usb-shot.py --cam
 *   7  the stream: after step 1's look (nothing is powered), the sensor streams into the ring while something wants
 *              the frames, with the auto-exposure running all along; /dev/hakios-camera gives the newest frame to user
 *              space (the POCO's protocol, bsd/sys/hakios.camera.h: libhakios.media's capture device and camera_test
 *              read it). The first read after an open brings the camera up; it goes down again (the sensor, its
 *              supplies, the link, the domain) at the last close, or after STREAM_IDLE_MS without a read. camshot
 *              wakes it too, and takes its frame once the auto-exposure has had cam_s9_ae_frames frames. The log says
 *              the frame rate every ten seconds of a stream
 * Whatever a run switched on is switched off again in the reverse order, also when a step fails, and at the run's end
 * (loader_return(), a panic's way out too): the WDMA and the pattern first, then the sensor, the link, the PHY, the
 * domain (if this run switched it on). A WDMA not seen to stop: no more DMA into the buffer for the run.
 *
 * Boot-args:
 *   cam_s9=N           the front camera's first N steps: 1 a look, 2 the sensor's ID, 3 the ISPPRE domain and CSIS1,
 *                      4 one frame of the test pattern into memory, 5 one frame of the sensor's, 6 that and then the
 *                      USB console's camshot, 7 the stream and /dev/hakios-camera (0 or none: nothing)
 *   cam_s9_always=1    with 7: the stream from the boot to the run's end, wanted or not (the old behaviour, for debugging)
 *   cam_s9_addr=A      the sensor's 7-bit I2C address, if not 0x35 (the device tree's) and not found by the scan
 *   cam_s9_ipclk=MHZ   the two HSI2Cs' input clock in MHz (default 400, as the phone showed for the other buses on 1
 *                      November: a wrong guess on the high side only makes the bus slower)
 *   cam_s9_exp=LINES   the first exposure of step 5's frame in lines of 26.3 us (default 1000, at most 1262)
 *   cam_s9_gain=CODE   the first analog gain of step 5's frame, 0x20 being 1x (default 0x40, at most 0x200)
 *   cam_s9_ae=0        no auto-exposure: the frames as cam_s9_exp and cam_s9_gain have them (default 1: on)
 *   cam_s9_ae_frames=N the auto-exposure's frames at most before a camshot's frame is taken (2 to 30, default 15)
 *   cam_s9_dgain=CODE  the most digital gain the auto-exposure may use, 0x100 being 1x (default 0x400, at most 0x1000)
 *   cam_s9_sat=PCT     camshot's colour saturation in per cent (default 140; 100: none; at most 300)
 *   cam_s9_pack12=1    the WDMA's PACK12 layout rather than RAW10 as it comes (the BSP sets PACK12 for its V4L2
 *                      SBGGR10 buffers). Without it the WDMA writes each RAW10 pixel in 16 bits, little-endian, the
 *                      value in [9:0] (the phone, 3 November): camshot's debayer reads only that)
 *   cam_s9_bayer=N     camshot's Bayer order: 0 RGGB, 1 GRBG (the default, the sensor's), 2 GBRG, 3 BGGR
 *   cam_s9_rear_turn=0 the rear camera's frames as the sensor sends them; by default (1, since 28 November 2026) read()
 *                      turns them half a turn, as it does the front camera's, so that iOS's preview is the right way up
 *   cam_s9_front_xform=N, cam_s9_rear_xform=N  how read() gives that camera's frames: 0 as the sensor sends them, 1 the
 *                      columns reversed, 2 the rows reversed, 3 both (half a turn: the front's default, and the rear's
 *                      unless cam_s9_rear_turn=0). For the phone test of the pictures' orientation (frame_xform below)
 *   cam_s9_stride=B    camshot's bytes a line of the frame (default 3264: the WDMA's RAW10 is a pixel in 16 bits)
 *   cam_s9_ispdiv=D    CLKCMU_ISPPRE_BUS (CSIS1's and its WDMA's clock) = SHARED1_DIV4, 466 MHz, / (D + 1); default
 *                      1, 233 MHz (Android's own is 466 MHz, D = 0). The boot leaves it at about 50 MHz, too slow:
 *                      CSIS1 overflows and the WDMA's FIFO fills a few lines into the frame
 *   cam_s9_probe=1     the risky reads too, for the log: CMU_ISPPRE's whole Q-channel sweep with each DBG_NFO (+0x4000),
 *                      and the other three CSISs' DMA commons (read, and their interrupt masks for the pattern's while).
 *                      Off by default: on 3 November the sweep's read of CMU_ISPPRE 0x303C took a synchronous external
 *                      abort (isp_status(), the phone's cam-fix.img)
 *   cam_s9_selfread=N  with 7: thirty seconds after the boot, /dev/hakios-camera opened and N frames read from inside the
 *                      kernel, through the file system as a program reads them (a kernel without a program that reads
 *                      the device shows the whole way so: the node, open, the stream woken by the first read, the frames
 *                      packed, the close that ends it); each thirtieth frame's header in the log, then the rate. With it,
 *                      sysctl kern.hakios.camera_selfread=N (the USB console's too) reads N more
 *   cam_s9_selfread_focus=1  the reader also writes HAKIOS_CAMERA_FOCUS, as a capture device would (cam_af=4): after its
 *                      150th frame a position (600 of 1023), after its 200th a search on a window whose middle is
 *                      cam_s9_selfread_x, cam_s9_selfread_y (1024ths of the picture as read; 512, 512 unless said)
 *   cam_s9_selfread_switch=N  with cam_switch=1: the reader writes HAKIOS_CAMERA_SENSOR for the other camera after every
 *                      N frames (30 to 3000), as the Camera app's button would, and checks every frame's header against
 *                      the camera asked for: a frame of the other one after the ask, or of the wrong size, is counted
 *                      and said ("selfread: WRONG ...")
 *   cam_s9_cached=1    read() copies the frame through a second, cached mapping of the ring (see cam_cached below):
 *                      off by default
 *   cam_rear=1         the camera of the run is the rear one, a Samsung S5K2L3 on CSIS0 (hakios.exynos_camera_rear.c,
 *                      which reads the cam_rear_* ones; rear_side() below): 2016 x 1512 RAW10 at 30 frames a second
 *   cam_switch=1       with 7: both cameras in one run, one streaming at a time, switched by the reader's SENSOR command.
 *                      HAKIOS_CAMERA_SENSOR (1 the rear camera, 2 the front) ends the stream of the one and starts the
 *                      other's (THE SWITCH, below). The run begins with the camera cam_rear names. NOT RUN ON A PHONE
 *                      YET. Off (0, the default): one camera per run, and SENSOR only changes the number the frames
 *                      carry, as before
 *   cam_af=N           the lens (hakios.ak737x.c, which reads the cam_af_* ones): 1 its chip and the EEPROM looked at, 2
 *                      the lens held at a position, 3 the autofocus, 4 that and HAKIOS_CAMERA_FOCUS. None or 0: no
 *                      lens, as before (VDDAF is switched with the sensor's supplies either way: Android's order)
 *   cam_s9_mmu_probe=1 the SysMMU (0x16310000) mapped and read: MMU_CTRL/CFG/STATUS/VERSION in the log, and a SysMMU
 *                      found translating stops the DMA. Off by default (its clock or Q-channel may be off, and a read
 *                      then aborts, as the PCIe SysMMU's did): the SysMMU is taken as off, pass-through, and the DMA
 *                      starts without asking it
 *
 * THE SWITCH (cam_s9=7 cam_switch=1; not run on a phone yet). A change of camera is the end of one stream and the start of
 * another, each exactly as a stream that nobody reads any more ends and as the next read starts one; between the two, with
 * nothing powered and no reader holding a frame, the numbers of the other camera's way in are put in (side_set(): the
 * CSIS, its D-PHY and WDMA, the lanes, the mode, the sensor's bus and address, the lens). In order, each said in the log
 * as "exynos_camera: switch: N: ...":
 *   1  asked       write()'s HAKIOS_CAMERA_SENSOR (or kern.hakios.camera_switch.sensor): the ring's newest frame dropped,
 *                  so no frame of the old camera is given after the ask; a reader copying one out gets EAGAIN
 *   2  stopped     the stream's thread sees it at its next frame end (or within 300 ms): no more frames put in the ring,
 *                  the sensor stopped and seen to stop, the WDMA's frame aborted, the link down (frames_halt())
 *   3  down        the old camera powered down in its own order (power_down(): the lens parked, MCLK and reset low, the
 *                  supplies off, its clock as found; for the rear one the iris back at F1.5 and the OIS's servo off first),
 *                  then the D-PHY's reset and isolation, the WDMA's input mux, the DMA common, the ISPPRE domain and
 *                  CMU_TOP's rate as found (isp_down())
 *   4  readers out no reader holds a frame of the old camera
 *   5  the side    the other camera's numbers put in (side_set()); its CSIS, D-PHY and WDMA mapped the first time
 *   6  up          its power-up and ID (sensor_up()), the domain and its clocks (isp_up()), the D-PHY (phy_on())
 *   7  streaming   its mode (mode_load()), the link and the ring (stream_start())
 *   8  done        its first frame in the ring, labelled with its number: the time from the ask in the log
 * A change that fails on the way (the new sensor does not answer, the domain does not come on, no frame comes) ends as any
 * failed stream does: everything down again (all_down()), BOTH cameras off, and readers get EIO ("switch: FAILED at step
 * N"); the next open tries the camera asked for again. Two changes in quick succession are taken in turn; one asked back
 * before the stream saw the first is no change (the frames already given stay correctly labelled). The frames' header
 * always says the camera that took the frame and its size: the capture device (camera_device.c) makes its buffer again on
 * a new size, as it does for the S9+'s cameras. Counters: kern.hakios.camera_switch.*.
 *
 * Limits, whatever asks. The S2MPB02 makes other supplies too (the flash LED, the rear camera's lens motor, the grip
 * sensor, the proximity LED): every write to it goes through one function that takes only the four LDO registers and
 * BUCK2's two above, only the values above (Android's voltages, on or off; BUCK2's control register only in its enable
 * bits), and reads each back; a write that does not read back, or a byte
 * nobody acknowledges, and everything is powered down in the power-down's order and nothing more is done for the run.
 * A supply found on is left as it is and left on at the end; one found on at another voltage stops the run before
 * anything is written (someone else has it). No other PMIC register is written. The flashlight's driver stays off in a
 * run with cam_s9=N (the same bus, one driver per bus). Nothing of the ISPPRE block is read before its domain is seen
 * on. The DMA is given only the buffer's address, checked to lie below 4 GB, and with the SysMMU taken as off (seen off, with cam_s9_mmu_probe=1). Every
 * wait is bounded by the clock.
 *
 * Not written yet (docs/devices/starlte-camera.md): the CSIS's frame-end interrupt (the stream polls every millisecond),
 * a colour matrix and lens shading of the module's own.
 *
 * Sources: the phone's device tree (exynos9810-starlte_eur_open_26.dts of the BSP: hsi2c@108F0000 and fimc-is-3h1@35,
 * fimc-is_sensor_3h1@6A, s2mpb02_pmic@59 and its regulators (s2mpb02-buck2: VDD_EXT_1P3_PB02), the fimc_is_mclk1 pin states, hsi2c21-bus, usi@1081102C,
 * pd-isppre@14064048 and pd-dpu, fimc_is_sensor@16240000, fimc_is@16290000, dphy_m0s4s2_csis1, sysmmu@16310000);
 * the S9 kernel's fimc-is-device-module-3h1.c (and vendor/mcd/fimc-is-vendor-config_star.h: USE_BUCK2_REGULATOR_CONTROL), fimc-is-cis-3h1.c/.h (and its bayer_order, GR_BG, for camshot), fimc-is-cis-3h1-setA.h, fimc-is-cis.c,
 * ischain/fimc-is-v6_0_0/setup-fimc-is-sensor.c, fimc-is-config.h and fimc-is-hw-chain.c/.h,
 * include/fimc-is-hw-settle-10nm-lpp.h, include/fimc-is-hw.h, fimc-is-device-csi_v4.c, sensor/csi2/fimc-is-hw-csi-v5_1.c
 * and .h, drivers/phy/phy-exynos8895-mipi.c, drivers/iommu/exynos-iommu.h, drivers/soc/samsung/exynos-pd.c,
 * cal-if/pmucal_local.c, cal-if/ra.c, cal-if/exynos9810/flexpmu_cal_local_exynos9810.h and
 * flexpmu_cal_system_exynos9810.h, cmucal-sfr.c, cmucal-node.c and cmucal-qch.c, drivers/clk/samsung/clk-exynos9810.c,
 * s2mpb02-regulator.c, s2mpb02-private.h (BUCK2's registers, steps and enable mask),
 * flexpmu_cal_local_exynos9810.h's isppre_save (the CMU_ISPPRE and SYSREG_ISPPRE registers logged at step 3), pinctrl-exynos.c (android_kernel_samsung_exynos9810, lineage-24.0, e5906667;
 * GPL: read for these facts, not copied). The SMC's convention and the lesson of the half-off domain: hakios.mali.c.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <kern/kalloc.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_camera_switch.h"
#include "hakios.exynos_gpio.h"

/*
 * Two camera drivers share the configuration symbol EXYNOS_CAMERA and the kernel's three entry points: this one (with
 * hakios.ak737x.c and hakios.exynos_camera_rear.c), run on the Galaxy S9, and hakios.exynos_camera_star2.c, Anan Jaser's, run
 * on the Galaxy S9+. A kernel has one of them: the S9+'s configuration (HAKIOS_DEVICE_IS_STAR2LTE, written into
 * dev/hakios.drivers.h by tools/hakios-config.py) compiles this file to nothing, every other one compiles that file to
 * nothing. Bringing the two into one driver waits until both phones can be run (docs/exynos9810-cameras.md).
 */
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

static bool leaving;

static int say(const char *format, ...) __printflike(1, 2);

static int
say(const char *format, ...)
{
	char line[512];
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
	if (!leaving) {
		printf("%s", line);
	}
	return length;
}

/* ---- the S2MPB02 ---- */

#define PMIC            0x59
#define PMIC_ID         0x00
#define LDO_ON          0x80
#define LDO_VSEL        0x7f
#define B2CTRL1         0x0D            /* BUCK2, VDD_EXT_1P3_PB02: [7:6] the enable (3: on) */
#define B2CTRL2         0x0E            /* BUCK2's voltage: 400 mV + 6.25 mV n */
#define BUCK_ON         0xC0
#define BUCK2_VSEL      0x90            /* 1.3 V */

static const struct ldo {
	const char *name;
	uint8_t reg, vsel;
	bool switched;          /* by this driver */
} ldos[] = {
	{ "VDDD_1.05V_VT (LDO5)", 0x22, 0x24, true },
	{ "VDDIO_1.8V_VT (LDO6)", 0x23, 0x30, true },
	{ "VDDA_2.8V_VT (LDO13)", 0x2A, 0x58, true },
	{ "VDDAF_2.8V_VT (LDO16)", 0x2D, 0x58, true },
};
#define VDDD            0
#define VDDIO           1
#define VDDA            2
#define VDDAF           3
#define NLDOS           (sizeof(ldos) / sizeof(ldos[0]))

static struct hakios_hsi2c pmic_bus = {
	.name = "cam-s2mpb02",
	.regs_pa = EXYNOS_PERIC1_USI10_HSI2C0_PA,                  /* hsi2c@10920000: USI10 of PERIC1 */
	.usi_mode_pa = EXYNOS_PERIC1_USI10_MODE_PA,              /* usi@1081103C: its mode word */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,       /* CMU_PERIC1 */
	.gates = { 0x2048, 0x20AC, 0x2114, 0x2118 }, .ngates = 4,
	.qch = 0x3050, .div = 0x1828, .mux = 0x0120,       /* DIV_CLK_PERIC1_USI10_USI; MUX_CLKCMU_PERIC1_IP_USER */
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x40,                  /* gpp6: SCL pin 0, SDA pin 1, function 2 */
	.pins_mask = 0xffu, .pins_want = 0x22u,
	.ipclk_mhz = 400, .bus_hz = 100000,     /* the device tree gives this bus no speed: Linux's default */
};

/* ---- the sensor's bus ---- */

#define SENSOR          0x35            /* the device tree's (fimc-is-3h1@35, reg = <53>): 7 bits */
static uint8_t sensor_addr = SENSOR;    /* the one used: the scan's or cam_s9_addr's, if not 0x35 */
static uint8_t sensor_addr_given = SENSOR;      /* cam_s9_addr's, or 0x35 */

static struct hakios_hsi2c sensor_bus = {
	.name = "cam-3h1",
	.regs_pa = EXYNOS_PERIC1_USI08_HSI2C1_PA,                  /* hsi2c@108F0000: USI08_I2C of PERIC1 (hsi2c21) */
	.usi_mode_pa = EXYNOS_PERIC1_USI08_MODE_PA,              /* usi@1081102C: USI08's mode word ("i2c" in the device tree) */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,       /* CMU_PERIC1 */
	/* GATE_CLK_PERIC1_USI_I2C, RSTNSYNC_CLK_PERIC1_USI08_I2C, USI08_I2C IPCLK, USI08_I2C PCLK */
	.gates = { 0x2050, 0x2098, 0x20EC, 0x20F0 }, .ngates = 4,
	.qch = 0x303C, .div = 0x1830, .mux = 0x0120,       /* QCH_CON_USI08_I2C_QCH; DIV_CLK_PERIC1_USI_I2C */
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x20,                  /* gpp5: SCL pin 2, SDA pin 3, function 3 */
	.pins_mask = 0xff00u, .pins_want = 0x3300u,
	.ipclk_mhz = 400, .bus_hz = 400000,     /* clock-frequency = <400000> */
};
static struct hakios_hsi2c *sbus = &sensor_bus;        /* the bus of the camera of this run: the rear one's with cam_rear=1 */

/* ---- pins and the clock ---- */

#define GPIO_PERIC0_PA  EXYNOS_GPIO_PERIC0_PA
#define GPIO_PERIC1_PA  EXYNOS_GPIO_PERIC1_PA
#define GPG2            0x0C0           /* PERIC0: the reset, pin 5 */
#define GPC1            0x080           /* PERIC1: MCLK1, pin 5 */
#define GPP5            0x020           /* PERIC1: the sensor's bus, pins 2 and 3 */
#define RESET_PIN       5
#define MCLK_PIN        5

#define CMU_TOP_PA      EXYNOS_CMU_TOP_PA
#define CIS1_MUX        EXYNOS_CAM_CIS1_MUX          /* [0]: 0 OSCCLK, 1 DIV_PLL_SHARED2_DIV2 */
#define CIS1_DIV        EXYNOS_CAM_CIS1_DIV          /* [4:0]: the ratio less one */
#define CIS1_GATE       EXYNOS_CAM_CIS1_GATE          /* bit 20 manual, bit 21 on */
#define CIS1_QCH        EXYNOS_CAM_CIS1_QCH          /* DMYQCH_CON_DFTMUX_TOP_QCH_CIS_CLK1: [0] enable, [1] clock request */
#define GATE_MANUAL     (1u << 20)
#define GATE_ON         (1u << 21)

static vm_offset_t peric0, peric1, cmu_top;
static uint8_t found[NLDOS];            /* each LDO's register as found */
static bool mine[NLDOS];                /* switched on by this run */
static uint8_t b2ctrl1_found, b2ctrl2_found;    /* BUCK2's two registers as found */
static bool buck2_mine;                 /* BUCK2 switched on by this run */
static bool broken;                     /* a write did not read back, or the bus failed: no more writing */
static bool powered;                    /* the sensor's power-up was begun */
static uint32_t gate_found, mux_found, div_found, qch_found;
static bool clock_mine;

/*
 * The lens (hakios.ak737x.c: the AK737x on hsi2c@10900000, the EEPROM, the autofocus), only with boot-arg cam_af=N.
 * Without it cam_af is 0 and none of these is called: the camera is as it was before there was a lens driver.
 */
uint32_t hakios_ak737x_setup(uint32_t ipclk_mhz, int (*say)(const char *, ...));
void hakios_ak737x_up(void);
void hakios_ak737x_down(void);
bool hakios_ak737x_frame(vm_offset_t raw, uint32_t stride, uint32_t width, uint32_t height, uint64_t number, bool settled);
void hakios_ak737x_shot(vm_offset_t raw, uint32_t stride, uint32_t width, uint32_t height);
uint32_t hakios_ak737x_focus(void);
void hakios_ak737x_ask(uint32_t a, uint32_t b, uint32_t c, uint32_t d);
void hakios_ak737x_closed(void);
bool hakios_ak737x_searching(void);
void hakios_ak737x_two(struct hakios_hsi2c *rear_bus, bool rear_first);
void hakios_ak737x_side(bool rear);
static uint32_t cam_af;

/*
 * The rear camera (hakios.exynos_camera_rear.c: the S5K2L3, its supplies on the S2MPB03, its clock, reset and bus), only
 * with boot-arg cam_rear=1. Without it cam_rear is 0, none of these is called and nothing of the rear camera's is read
 * or written. Three of its supplies are on the S2MPB02, the front camera's chip: they go through pmic_put() below, which
 * takes their registers only with cam_rear=1.
 */
uint32_t hakios_s9rear_setup(uint32_t ipclk_mhz, int (*say)(const char *, ...), uint32_t also);
bool hakios_s9rear_map(vm_offset_t peric0, vm_offset_t peric1, vm_offset_t cmu_top);
bool hakios_s9rear_look(void);
bool hakios_s9rear_up(void);
void hakios_s9rear_down(void);
struct hakios_hsi2c *hakios_s9rear_bus(uint8_t *addr);
bool hakios_s9rear_mode(void);
struct hakios_hsi2c *hakios_s9rear_lens_bus(void);
void hakios_s9rear_lens_up(void);
void hakios_s9rear_lens_down(void);
void hakios_s9rear_poll(uint64_t frame);
void hakios_ak737x_rear(struct hakios_hsi2c *bus);
bool hakios_s9cam_pb02_on(uint32_t which);
void hakios_s9cam_pb02_off(uint32_t which);
static uint32_t cam_rear;               /* the camera of the run (with cam_switch=1: of the stream, side_set()) is the rear one */
static uint32_t cam_switch;             /* cam_switch=1: both cameras in the run (THE SWITCH, above) */
static struct camsw camsw;              /* cam_switch=1: which camera, asked and streaming (under s9cam_lock) */
static void side_set(bool rear);
#define B1CTRL1         0x0B            /* BUCK1, VDD_EXT_1P3_PB03 (the S2MPB03's low-voltage input): as BUCK2's two */
#define B1CTRL2         0x0C
static const struct ldo rear_ldos[] = {
	{ "VDDAF_COMMON_CAM (LDO14, 3.3 V)", 0x2B, 0x6C, true },
	{ "VDDD_1.8V_OIS (LDO10, 1.8 V)", 0x27, 0x30, true },
	{ "VDDD_2.8V_OIS (LDO15, 2.8 V)", 0x2C, 0x58, true },
};
#define NREAR           (sizeof(rear_ldos) / sizeof(rear_ldos[0]))
static uint8_t rear_found[NREAR], b1ctrl1_found, b1ctrl2_found;
static bool rear_mine[NREAR], buck1_mine, rear_looked;

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

/* by the clock, never sleeping: also on the run's way out */
static uint64_t
absolutetime_ms(uint64_t t)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(t, &ns);
	return ns / NSEC_PER_MSEC;
}

static void
spin_us(uint32_t us)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

static uint32_t
pmic_get(uint8_t reg, uint8_t *value)
{
	return hakios_hsi2c_read_reg(&pmic_bus, PMIC, reg, value, 1);
}

/* what may be written to the S2MPB02: the four LDOs at Android's voltage, on or off; BUCK2 at 1.3 V, on or off */
static bool
pmic_allowed(uint8_t reg, uint8_t value)
{
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (ldos[i].switched && reg == ldos[i].reg) {
			return value == ldos[i].vsel || value == (LDO_ON | ldos[i].vsel);
		}
	}
	for (uint32_t i = 0; cam_rear && i < NREAR; i++) {
		if (reg == rear_ldos[i].reg) {
			return value == rear_ldos[i].vsel || value == (LDO_ON | rear_ldos[i].vsel);
		}
	}
	if (cam_rear && reg == B1CTRL2) {
		return value == BUCK2_VSEL;     /* 1.3 V, as BUCK2's */
	}
	if (cam_rear && reg == B1CTRL1) {
		return (value & ~BUCK_ON) == (b1ctrl1_found & ~BUCK_ON) && ((value & BUCK_ON) == 0 || (value & BUCK_ON) == BUCK_ON);
	}
	if (reg == B2CTRL2) {
		return value == BUCK2_VSEL;
	}
	if (reg == B2CTRL1) {
		return (value & ~BUCK_ON) == (b2ctrl1_found & ~BUCK_ON) && ((value & BUCK_ON) == 0 || (value & BUCK_ON) == BUCK_ON);
	}
	return false;
}

/* The only way anything reaches the S2MPB02: a register and a value pmic_allowed() takes; read back. */
static bool
pmic_put(uint8_t reg, uint8_t value, const char *name)
{
	uint8_t buf[2], back = 0;
	bool same;

	if (broken || !pmic_allowed(reg, value)) {
		if (!broken) {
			say("exynos_camera: S2MPB02 %#x (%s) = %#x refused: not a value this driver writes\n", reg, name, value);
		}
		return false;
	}
	buf[0] = reg;
	buf[1] = value;
	if (hakios_hsi2c_message(&pmic_bus, PMIC, false, buf, 2, true) != 0 || pmic_get(reg, &back) != 0) {
		same = false;
	} else {
		/* BUCK2's control register: its enable bits read back (the rest is as found and not ours) */
		same = (reg == B2CTRL1 || reg == B1CTRL1) ? (back & BUCK_ON) == (value & BUCK_ON) : back == value;
	}
	if (!same) {
		say("exynos_camera: S2MPB02 %#x (%s): wrote %#x, read back %#x (bus %#x): no more writing for this run\n",
		    reg, name, value, back, pmic_bus.last_error);
		broken = true;
		return false;
	}
	return true;
}

static bool
ldo_put(uint32_t i, bool on)
{
	if (i >= NLDOS || !ldos[i].switched) {
		return false;
	}
	return pmic_put(ldos[i].reg, (uint8_t)((on ? LDO_ON : 0) | ldos[i].vsel), ldos[i].name);
}

/* BUCK2 (VDD_EXT_1P3_PB02) at 1.3 V and on, unless it was found on (then it is left as it is) */
static bool
buck2_on(void)
{
	if ((b2ctrl1_found & BUCK_ON) == BUCK_ON) {
		say("exynos_camera: 2: VDD_EXT_1P3_PB02 (BUCK2) was on already (%#x, voltage %#x): left as it is\n",
		    b2ctrl1_found, b2ctrl2_found);
		return true;
	}
	if (b2ctrl2_found != BUCK2_VSEL && !pmic_put(B2CTRL2, BUCK2_VSEL, "BUCK2's voltage")) {
		return false;
	}
	buck2_mine = true;
	if (!pmic_put(B2CTRL1, (uint8_t)((b2ctrl1_found & ~BUCK_ON) | BUCK_ON), "VDD_EXT_1P3_PB02 (BUCK2)")) {
		return false;
	}
	say("exynos_camera: 2: VDD_EXT_1P3_PB02 (BUCK2) on at 1.3 V (B2CTRL1 %#x, B2CTRL2 %#x)\n",
	    (b2ctrl1_found & ~BUCK_ON) | BUCK_ON, BUCK2_VSEL);
	return true;
}

static void
buck2_off(void)
{
	if (buck2_mine) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (pmic_put(B2CTRL1, (uint8_t)(b2ctrl1_found & ~BUCK_ON), "VDD_EXT_1P3_PB02 (BUCK2)")) {
			buck2_mine = false;
		}
		broken = broken || was_broken;
	}
}

/* an LDO to Android's voltage and on, unless it was found on (then it is left as it is) */
static bool
ldo_on(uint32_t i)
{
	if (found[i] & LDO_ON) {
		say("exynos_camera: 2: %s was on already (%#x): left as it is\n", ldos[i].name, found[i]);
		return true;
	}
	if ((found[i] & LDO_VSEL) != ldos[i].vsel && !ldo_put(i, false)) {
		return false;
	}
	mine[i] = true;
	if (!ldo_put(i, true)) {
		return false;
	}
	say("exynos_camera: 2: %s on (%#x)\n", ldos[i].name, LDO_ON | ldos[i].vsel);
	spin_us(200);
	return true;
}

static void
ldo_off(uint32_t i)
{
	if (mine[i]) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (ldo_put(i, false)) {
			mine[i] = false;
		}
		broken = broken || was_broken;
	}
}

/* ---- the rear camera's part of the S2MPB02 (cam_rear=1): BUCK1 and three LDOs ---- */

/* one of the rear camera's three LDOs to the device tree's voltage and on, unless it was found on; said */
bool
hakios_s9cam_pb02_on(uint32_t i)
{
	if (!cam_rear || !rear_looked || i >= NREAR) {
		return false;
	}
	if (rear_found[i] & LDO_ON) {
		say("exynos_camera: rear: %s was on already (%#x): left as it is\n", rear_ldos[i].name, rear_found[i]);
		return true;
	}
	if ((rear_found[i] & LDO_VSEL) != rear_ldos[i].vsel && !pmic_put(rear_ldos[i].reg, rear_ldos[i].vsel, rear_ldos[i].name)) {
		return false;
	}
	rear_mine[i] = true;
	if (!pmic_put(rear_ldos[i].reg, (uint8_t)(LDO_ON | rear_ldos[i].vsel), rear_ldos[i].name)) {
		return false;
	}
	say("exynos_camera: rear: S2MPB02 write: %#x = %#x (%s on), read back the same\n", rear_ldos[i].reg,
	    LDO_ON | rear_ldos[i].vsel, rear_ldos[i].name);
	spin_us(200);
	return true;
}

void
hakios_s9cam_pb02_off(uint32_t i)
{
	if (cam_rear && i < NREAR && rear_mine[i]) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (pmic_put(rear_ldos[i].reg, rear_ldos[i].vsel, rear_ldos[i].name)) {
			rear_mine[i] = false;
			say("exynos_camera: rear: S2MPB02 write: %#x = %#x (%s off), read back the same\n", rear_ldos[i].reg,
			    rear_ldos[i].vsel, rear_ldos[i].name);
		}
		broken = broken || was_broken;
	}
}

/* BUCK1 (VDD_EXT_1P3_PB03) at 1.3 V and on, unless it was found on (the device tree has it always on) */
static bool
buck1_on(void)
{
	if ((b1ctrl1_found & BUCK_ON) == BUCK_ON) {
		return true;
	}
	if (b1ctrl2_found != BUCK2_VSEL && !pmic_put(B1CTRL2, BUCK2_VSEL, "BUCK1's voltage")) {
		return false;
	}
	buck1_mine = true;
	if (!pmic_put(B1CTRL1, (uint8_t)((b1ctrl1_found & ~BUCK_ON) | BUCK_ON), "VDD_EXT_1P3_PB03 (BUCK1)")) {
		return false;
	}
	say("exynos_camera: rear: S2MPB02 write: VDD_EXT_1P3_PB03 (BUCK1) on at 1.3 V (B1CTRL1 %#x, B1CTRL2 %#x)\n",
	    (b1ctrl1_found & ~BUCK_ON) | BUCK_ON, BUCK2_VSEL);
	spin_us(200);
	return true;
}

static void
buck1_off(void)
{
	if (buck1_mine) {
		bool was_broken = broken;

		broken = false;
		if (pmic_put(B1CTRL1, (uint8_t)(b1ctrl1_found & ~BUCK_ON), "VDD_EXT_1P3_PB03 (BUCK1)")) {
			buck1_mine = false;
			say("exynos_camera: rear: S2MPB02 write: VDD_EXT_1P3_PB03 (BUCK1) off again (B1CTRL1 %#x)\n",
			    b1ctrl1_found & ~BUCK_ON);
		}
		broken = broken || was_broken;
	}
}

/* step 1's reads for the rear camera: BUCK1 and the three LDOs on the S2MPB02 as found, then the S2MPB03 (the rear file) */
static bool
rear_look_supplies(void)
{
	if (pmic_get(B1CTRL1, &b1ctrl1_found) != 0 || pmic_get(B1CTRL2, &b1ctrl2_found) != 0) {
		say("exynos_camera: rear: 1: BUCK1's registers cannot be read (%x)\n", pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: rear: 1: VDD_EXT_1P3_PB03 (BUCK1, the S2MPB03's input): B1CTRL1 %#x (%s), B1CTRL2 %#x (voltage code; "
	    "the device tree's %#x, 1.3 V)\n", b1ctrl1_found, (b1ctrl1_found & BUCK_ON) == BUCK_ON ? "on" :
	    (b1ctrl1_found & BUCK_ON) ? "in another mode" : "off", b1ctrl2_found, BUCK2_VSEL);
	for (uint32_t i = 0; i < NREAR; i++) {
		if (pmic_get(rear_ldos[i].reg, &rear_found[i]) != 0) {
			say("exynos_camera: rear: 1: %s cannot be read (%x)\n", rear_ldos[i].name, pmic_bus.last_error);
			return false;
		}
		say("exynos_camera: rear: 1: %s: %#x (%s, voltage code %#x, the device tree's %#x)\n", rear_ldos[i].name,
		    rear_found[i], (rear_found[i] & LDO_ON) ? "on" : "off", rear_found[i] & LDO_VSEL, rear_ldos[i].vsel);
	}
	rear_looked = true;
	return hakios_s9rear_look();
}

/* step 2 for the rear camera: BUCK1 seen on (or switched on), then the rear file's power-up and ID */
static bool
rear_sensor_up(void)
{
	for (uint32_t i = 0; i < NREAR; i++) {
		if ((rear_found[i] & LDO_ON) && (rear_found[i] & LDO_VSEL) != rear_ldos[i].vsel) {
			say("exynos_camera: rear: 2: %s is on at another voltage: someone else has it; nothing is written\n",
			    rear_ldos[i].name);
			return false;
		}
	}
	if ((b1ctrl1_found & BUCK_ON) != 0 && ((b1ctrl1_found & BUCK_ON) != BUCK_ON || b1ctrl2_found != BUCK2_VSEL)) {
		say("exynos_camera: rear: 2: BUCK1 is on in another mode or at another voltage (%#x, %#x): nothing is written\n",
		    b1ctrl1_found, b1ctrl2_found);
		return false;
	}
	powered = true;
	if (!buck1_on() || !hakios_s9rear_up()) {
		hakios_s9rear_down();
		buck1_off();
		powered = false;
		return false;
	}
	hakios_s9rear_lens_up();        /* the lens's bus; the OIS and the aperture as their boot-args say */
	if (cam_af) {
		hakios_ak737x_up();
	}
	return true;
}

static void
rear_power_down(void)
{
	if (cam_af) {
		hakios_ak737x_down();   /* the lens parked and its chip asleep while VDDAF_COMMON is still there */
	}
	hakios_s9rear_lens_down();
	hakios_s9rear_down();
	buck1_off();
	powered = false;
}

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address): a bank has no set or clear
 * register, the reset's (GPG2) is the torch's and Bluetooth's too, and a private read and write here could undo theirs.
 * The mappings below (peric0, peric1) are for reading the pins back only.
 */
static void
clock_on(void)
{
	gate_found = rd(cmu_top, CIS1_GATE);
	mux_found = rd(cmu_top, CIS1_MUX);
	div_found = rd(cmu_top, CIS1_DIV);
	qch_found = rd(cmu_top, CIS1_QCH);
	if ((mux_found & 1) != 0 || (div_found & 0x1f) != 0) {
		/* the mux on OSCCLK and undivided: 26 MHz, what Android sets; written only when it is not so already */
		wr(cmu_top, CIS1_MUX, mux_found & ~1u);
		wr(cmu_top, CIS1_DIV, div_found & ~0x1fu);
	}
	wr(cmu_top, CIS1_QCH, qch_found | 3);
	wr(cmu_top, CIS1_GATE, gate_found | GATE_MANUAL | GATE_ON);
	clock_mine = true;
	say("exynos_camera: 2: CIS_CLK1: mux %x -> %x, divider %x -> %x, gate %x -> %x (26 MHz from OSCCLK)\n", mux_found,
	    rd(cmu_top, CIS1_MUX), div_found, rd(cmu_top, CIS1_DIV), gate_found, rd(cmu_top, CIS1_GATE));
}

/* The power-down, in the module file's order; only what this run switched on. */
static void
power_down(void)
{
	if (!powered) {
		return;
	}
	if (cam_rear) {
		rear_power_down();
		return;
	}
	if (cam_af) {
		hakios_ak737x_down();   /* the lens parked and its chip asleep while VDDAF is still there */
	}
	(void)hakios_exynos_gpio_out(GPIO_PERIC1_PA + GPC1, MCLK_PIN, false);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	spin_us(1000);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPP5, 2, 0);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPP5, 3, 0);
	ldo_off(VDDAF);
	ldo_off(VDDD);
	ldo_off(VDDA);
	ldo_off(VDDIO);
	buck2_off();
	if (clock_mine) {
		wr(cmu_top, CIS1_GATE, gate_found);
		wr(cmu_top, CIS1_QCH, qch_found);
		wr(cmu_top, CIS1_DIV, div_found);
		wr(cmu_top, CIS1_MUX, mux_found);
		clock_mine = false;
	}
	powered = false;
	say("exynos_camera: powered down: MCLK and reset low, the bus pins inputs, BUCK2 and the LDOs %s; CIS_CLK1's gate "
	    "%x again\n", (mine[VDDD] || mine[VDDA] || mine[VDDIO] || mine[VDDAF] || buck2_mine) ?
	    "NOT ALL OFF (a write failed)" : "off as found", gate_found);
}

/* a register of the sensor: its 16-bit address written, a repeated start, len bytes read */
static uint32_t
sensor_get(uint16_t reg, uint8_t *buf, uint32_t len)
{
	uint8_t address[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	uint32_t error = hakios_hsi2c_message(sbus, sensor_addr, false, address, 2, false);

	return error ? error : hakios_hsi2c_message(sbus, sensor_addr, true, buf, len, true);
}

static void
look_pins(const char *when)
{
	say("exynos_camera: %s: reset gpg2-5 CON %x DAT %u; MCLK1 gpc1-5 CON %x DAT %u; bus gpp5-2/3 CON %x %x\n", when,
	    (rd(peric0 + GPG2, 0) >> (4 * RESET_PIN)) & 0xf, (rd(peric0 + GPG2, 4) >> RESET_PIN) & 1,
	    (rd(peric1 + GPC1, 0) >> (4 * MCLK_PIN)) & 0xf, (rd(peric1 + GPC1, 4) >> MCLK_PIN) & 1,
	    (rd(peric1 + GPP5, 0) >> 8) & 0xf, (rd(peric1 + GPP5, 0) >> 12) & 0xf);
}

/* ---- stage 2: the ISPPRE domain, CSIS1, its D-PHY and its DMA ---- */

#define PMU_PA                  EXYNOS_PMU_PA
#define PMU_SIZE                0x5000
/*
 * What differs between the two cameras' ways in (the front's values here; rear_side() puts in the rear's, cam_rear=1):
 * the CSIS, its D-PHY, its WDMA, the PHY's isolation word in the PMU and its reset bit, the lanes, the frame.
 */
static uint64_t csis_pa = EXYNOS_CSIS1_PA, phy_pa = EXYNOS_CSIS1_PHY_PA, wdma_pa = EXYNOS_CSIS1_WDMA_PA;
static uint32_t phy_bytes = 0x3000;
static uint32_t iso_off = EXYNOS_CAM_PMU_DPHY_ISO_CSIS1;        /* PMU: bit 0, 1 the isolation bypassed */
static uint32_t dphy_reset_bit = 1u << 2;       /* SYSREG_ISPPRE 0x500: CSIS1's M0S4S2 */
static uint32_t dphy_base;                      /* the D-PHY's registers: +0x1400 in CSIS0's block (M4S4 top) */
static bool dphy_bias;                          /* CSIS0's: the bias block's four words too */
static uint32_t cam_lanes = 2, cam_settle = 36, cam_interleave = 3;
static uint32_t ch_format[4] = { 0x2B, 0x3F, 0x12, 0x3F }, ch_vc[4] = { 0, 1, 0, 3 };
static uint32_t frame_w = 1632, frame_h = 1224;
static uint32_t slot_bytes = 4u << 20;
static uint32_t mode_lines = 0x04F2, mode_margin = 4, line_ns = 26283;
static uint32_t dma_mux_off;                    /* SYSREG_ISPPRE: the WDMA's input mux, 0: not written (the front's) */
static uint32_t dma_mux_found;
static bool dma_mux_mine;
static bool sensor_hold = true;                 /* the sensor takes the grouped parameter hold (0x0104) */
/*
 * How read() gives the frame: bit 0 its columns reversed, bit 1 its rows reversed; 3 is half a turn (the front sensor's
 * mounting, and the rear's since 28 November). cam_s9_front_xform=N and cam_s9_rear_xform=N (0 to 3) choose another for
 * a camera, so that a phone test can try each without a new kernel (9 December 2026; NOT RUN ON A PHONE): 0 as the
 * sensor sends it, 1 columns reversed, 2 rows reversed, 3 both. The Bayer order the frame's header gives follows (a
 * reversed column swaps the pattern's columns, bit 0; a reversed row its rows, bit 1). Unset, everything is as before.
 */
static uint32_t frame_xform = 3;
static uint32_t cam_rear_turn = 1;              /* the rear camera's frames turned too (cam_s9_rear_turn=0: as the sensor sends them) */
static uint32_t cam_front_xform = 3;            /* cam_s9_front_xform */
static uint32_t cam_rear_xform = ~0u;           /* cam_s9_rear_xform (unset: cam_s9_rear_turn's 3 or 0) */
static const char *csis_name = "CSIS1", *cam_name = "the front camera";
#define PMU_DPHY_ISO_CSIS1      iso_off         /* (CSIS1 and CSIS3's M0S4S2: 0x730; CSIS0's M4S4, the display's too: 0x70C) */
#define PMU_DPU_STATUS          EXYNOS_CAM_PMU_DPU_STATUS          /* pd-dpu, pd-isppre's parent */
#define PMU_ISPPRE_CONFIG       EXYNOS_CAM_PMU_ISPPRE_CONFIG
#define PMU_ISPPRE_STATUS       EXYNOS_CAM_PMU_ISPPRE_STATUS
#define PMU_ISPPRE_MEMORY       EXYNOS_CAM_PMU_ISPPRE_MEMORY          /* MEMORY_ISPPRE_OPTION: [1:0] = 2 before the power goes */
#define PD_ON                   0xfu
#define PD_WAIT_US              10000u
#define ISO_BYPASS              1u

#define DTZPC_SMC               0x82000410u     /* Samsung's SiP call, SMC_CMD_PREPARE_PD_ONOFF */
#define DTZPC_SAVE              0u
#define DTZPC_RESTORE           1u
#define DTZPC_ISPPRE            EXYNOS_CAM_DTZPC_ISPPRE     /* pd-isppre's need_smc */

#define CMU_ISPPRE_PA           EXYNOS_CMU_ISPPRE_PA
#define ISPPRE_BUS_USER         0x0100          /* bit 4 MUX_SEL (1: CMU_TOP's CLKCMU_ISPPRE_BUS), bit 7 busy */
#define ISPPRE_BUSP_DIV         0x1804
#define QCH_CSIS1               EXYNOS_CAM_QCH_CSIS1
#define QCH_SYSMMU              EXYNOS_CAM_QCH_SYSMMU
/*
 * the Q-channels asked on: the four CSISs' (as setup-fimc-is-sensor.c does), the PDP's DMA's and the SysMMU's, and the
 * way the WDMA's writes leave the block: LHS_AXI_D_ISPPRE (+0x306C, the AXI master to the bus) and BTM_ISPPRE (+0x3010,
 * its traffic monitor), both in pmucal's isppre_save list
 */
static const uint32_t qchs[] = { 0x3020, QCH_CSIS1, 0x3028, 0x302C, 0x3038, QCH_SYSMMU, 0x306C, 0x3010 };
#define NQCHS                   (sizeof(qchs) / sizeof(qchs[0]))
#define QCH_REQ                 (1u << 1)
#define TOP_ISPPRE_MUX          EXYNOS_CAM_TOP_ISPPRE_MUX          /* CMU_TOP: MUX_CLKCMU_ISPPRE_BUS [1:0] */
#define TOP_ISPPRE_DIV          EXYNOS_CAM_TOP_ISPPRE_DIV          /* DIV_CLKCMU_ISPPRE_BUS [3:0] */
#define TOP_ISPPRE_GATE         EXYNOS_CAM_TOP_ISPPRE_GATE          /* GATE_CLKCMU_ISPPRE_BUS: bit 20 manual, 21 on */
#define TOP_BUSY                (1u << 16)      /* the mux's and the divider's busy bit */
#define ISPPRE_MUX_SHARED1_DIV4 1u              /* the mux's parents: 0 SHARED0_DIV4, 1 SHARED1_DIV4, 2 SHARED2_DIV2, 3 */
#define ISPPRE_CTRL_OPTION      0x0800          /* ISPPRE_CMU_ISPPRE_CONTROLLER_OPTION: [29:28] the CMU's power management */
#define QCH_FIRST               EXYNOS_CAM_QCH_FIRST          /* QCH_CON_*: 0x3010 (BTM) to 0x3070 (SYSREG), bit 0 enable, 1 clock request */
#define QCH_LAST                EXYNOS_CAM_QCH_LAST
#define QCH_DBG                 EXYNOS_CAM_QCH_DBG          /* DBG_NFO_QCH_CON_*: each QCH_CON's state at +0x4000 */
#define SYSREG_DRCG_EN          EXYNOS_CAM_SYSREG_DRCG_EN          /* SYSREG_ISPPRE's BUS_COMPONENT_DRCG_EN */

#define SYSREG_ISPPRE_PA        EXYNOS_SYSREG_ISPPRE_PA
#define DPHY_RESET              0x0500          /* the MIPI PHYs' resets: bit 2 CSIS1's M0S4S2 (1: running) */
#define DPHY_RESET_CSIS1        dphy_reset_bit

#define CSIS1_PA                csis_pa
#define CSIS_VERSION            0x000
#define CSIS_CMN_CTRL           0x004
#define CSIS_CLK_CTRL           0x008           /* CLKGATE_TRAIL [31:16], CLKGATE_EN [7:4] (reset 0xF), read only here */
#define CSIS_INT_MSK0           0x010
#define CSIS_INT_SRC0           0x014
#define CSIS_INT_MSK1           0x018
#define CSIS_INT_SRC1           0x01C
#define CSIS_ISP_CONFIG(n)      (0x040 + 0x10 * (n))
#define CSIS_ISP_RESOL(n)       (0x044 + 0x10 * (n))
#define CSIS_FRM_CNT_CH0        0x100
#define CSIS_PHY_STATUS         0x700
#define CSIS_PHY_CMN_CTRL       0x704
#define CMN_CSI_EN              (1u << 0)
#define CMN_SW_RESET            (1u << 1)
#define CMN_LANES_SHIFT         8               /* [9:8] the lanes less one */
#define CMN_INTERLEAVE_SHIFT    10              /* [11:10]: 3 CSI_MODE_VC_DT */
#define CMN_UPDATE_SHADOW       (0xfu << 16)
#define CMN_QCHANNEL_EN         (1u << 20)
#define CMN_PHY_SEL             (1u << 21)
#define PHY_ENABLE_CLK          (1u << 0)
#define PHY_ENABLE_DAT_SHIFT    1               /* [4:1] */
#define CSIS_IRQ_MASK0          0x011FFF1Fu     /* the BSP's default masks */
#define CSIS_IRQ_MASK1          0x0000FFF0u

#define CSIS1_PHY_PA            phy_pa
#define DPHY_BIAS_CTRL(n)       (0x0400 + 4 * (n))      /* BIAS_CTRL_01-06: CSIS0's block only */
#define DPHY_ACTRL_SC_06        (0x1018 + dphy_base)
#define DPHY_DCTRL_SC_02        (0x1084 + dphy_base)
#define DPHY_LANE(n)            (0x400u * (n))
#define DPHY_ACTRL_SD_08        (0x143C + dphy_base)        /* [6:5] SKEW_DLYSEL */
#define DPHY_DCTRL_SD_05        (0x14AC + dphy_base)        /* bit 2 HS_MODE_SEL */
#define DPHY_DCTRL_SD_06        (0x14B0 + dphy_base)        /* [7:0] HSSETTLECTL */
#define DPHY_DCTRL_SD_13        (0x14E0 + dphy_base)        /* bit 0 SKEWCAL_EN */
#define SETTLE_719              cam_settle      /* 36: fimc-is-hw-settle-10nm-lpp.h at 720 */

#define CSIS1_WDMA_PA           wdma_pa    /* VC0's; the DMA common of CSIS1 at +0x400 */
#define DMA_CTRL                0x000
#define DMA_FMT                 0x004
#define DMA_ADDR(n)             (0x010 + 4 * (n))
#define DMA_ACT_CTRL            0x030
#define DMA_RESOL               0x040
#define DMA_FCNTSEQ_STAT        0x054
#define DMA_ON                  (1u << 0)       /* the BSP's DMA_N_DISABLE field, which its code sets to switch it on */
#define DMA_UPDT_PTR_EN         (1u << 1)
#define DMA_FRAMEPTR_MASK       (7u << 2)
#define DMA_PACK12              (1u << 3)
#define VCMN                    0x400           /* the DMA common of this CSIS: */
#define VCMN_DATA_CTRL          0x00
#define VCMN_INT_MASK           0x04
#define VCMN_INT_SRC            0x08
#define VCMN_CRC_RESULT         0x0C
#define VCMN_CMN_CTRL           0x14            /* DMA_CMN_CTRL: bit 0 DMA_ABORT_REQ */
#define VCMN_ERR_CODE           0x18
#define VCMN_OTF_FORMAT         0x1C
#define VCMN_IRQ_MASK           0x00F11F00u
#define DMA_FRM_START0          (1u << 4)
#define DMA_FRM_END0            (1u << 8)
#define DMA_ERROR               (1u << 12)
#define DMA_ABORT_DONE          (1u << 16)
#define DMA_OVERLAP0            (1u << 20)

#define CSIS_DMA_PA             EXYNOS_CSIS_DMA_PA    /* the DMA common of the four */
#define CDMA_ARB_PRI            0x00
#define CDMA_CTRL               0x08
#define CDMA_SRAM_SPLIT         0x0C
#define CDMA_MATRIX             0x10
#define CDMA_CLK_CTRL           0x14            /* COMMON_DMA_CLK_CTRL: bit 0 CLKGATE_OFF, read only here */
#define TP_ENABLE               0x20
#define TP_CTRL                 0x24
#define TP_RESOL                0x28
#define TP_ON                   (1u << 31)
#define TP_DUAL                 (1u << 30)
#define TP_VBLANK               100000u         /* clocks: a short pause before the frame, whatever the clock is */

#define SYSMMU_PA               EXYNOS_CSIS_SYSMMU_PA
#define MMU_CTRL                0x000
#define MMU_CFG                 0x004
#define MMU_STATUS              0x008
#define MMU_VERSION             0x034

#define HW_FORMAT_RAW10         0x2B
#define HW_FORMAT_EMBEDDED      0x12
#define HW_FORMAT_UNKNOWN       0x3F
#define FRAME_W                 frame_w         /* 1632 x 1224, the front camera's mode; 2016 x 1512, the rear's */
#define FRAME_H                 frame_h
#define MAX_W                   2016            /* the widest frame: the line buffers' size */
#define LINE_BYTES              (FRAME_W * 2)   /* the WDMA's RAW10 (PACK12 off): a pixel in 16 bits, little-endian, [9:0] */
#define BUF_BYTES               slot_bytes      /* 4 MB (the front's); the rear camera's frame takes 6098944 */
#define CANARY                  0xA5
#define REAR_SLOT_BYTES         0x5D1000u       /* the rear camera's slot (rear_side()), the larger of the two */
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
#define MEM_FLOOR               EXYNOS9810_MEM_DPU_SCAN_END     /* the display's scan-out buffers end here */
#define MEM_CEILING             EXYNOS9810_MEM_CAMERA_END       /* the camera's range ends here */
#define RING_SLOTS              4u
#define SLOT_BYTES              BUF_BYTES       /* a raw frame's place: 3264 x 1224 = 3995136 bytes, in 4 MB */
#define STILL_OFF               (RING_SLOTS * SLOT_BYTES)       /* camshot's copy of a frame of the stream */
#define RGB_OFF                 (STILL_OFF + SLOT_BYTES)        /* camshot's picture */
#define RGB_BYTES               (FRAME_W * FRAME_H * 3)

extern boolean_t pmap_valid_page(ppnum_t pn);

static const uint64_t other_cmn_pa[3] = { 0x162B0400, 0x162D0400, 0x162E0400 };        /* CSIS0, 2, 3: read only */

static vm_offset_t pmu, cmu_isppre, sysreg_isppre, csis, dphy, wdma, cdma, mmu, other_cmn[3];
static bool domain_mine;                /* this run switched ISPPRE on */
static bool domain_up;                  /* ISPPRE is on and its blocks may be read */
static bool phy_mine, link_on, dma_on, pattern_on, streaming;
static uint32_t iso_found, dphy_reset_found, top_gate_found, cdma_found[4];
static bool top_gate_mine, cdma_mine, clocks_mine;
static uint32_t top_mux_found, top_div_found;
static bool top_rate_mine;              /* CLKCMU_ISPPRE_BUS's mux and divider are this run's */
static uint32_t cam_ispdiv = 1;         /* cam_s9_ispdiv: CLKCMU_ISPPRE_BUS = SHARED1_DIV4 (466 MHz) / (1 + this) */
static uint32_t user_found, isppre_qch_found[NQCHS];
static vm_offset_t buffer;              /* the frame's (write-combined: MEM_PA's mapping) */
static vm_offset_t frame;               /* the frame looked at: the ring's slot of the frame taken, or the still */
static uint64_t buffer_pa;
static bool buffer_busy;                /* the WDMA was not seen to stop: no more DMA into it this run */
static uint32_t frame_last;             /* buffer_report()'s: the bytes up to the last one the DMA changed */
static uint32_t frame_ends;             /* sensor_frame()'s frame ends */
static uint32_t cam_exp = 1000, cam_gain = 0x40, cam_pack12;
static uint32_t cam_probe, cam_mmu_probe;      /* cam_s9_probe, cam_s9_mmu_probe: the risky reads, off by default */

/*
 * cam_s9_cached=1: read() takes the frame through a second, cached mapping of the ring (hakios_physmap_cached()), read
 * only, each frame's cache lines dropped (DC IVAC) before its lines are copied: what the WDMA wrote is fetched again
 * from memory, and nothing is ever written through this mapping, so no line of it is ever dirty. The write-combined
 * mapping stays the one everything else uses (the fill, the meter, the lens's measure, camshot). Without it a read
 * copies the frame out of the uncached mapping at about 60 MB a second: 102 ms for the rear camera's 6.1 MB (the phone,
 * 12 November), longer than the ring's four frames last.
 */
static uint32_t cam_cached;
static vm_offset_t buffer_cached;

/* the SysMMU found translating; never read unless cam_s9_mmu_probe=1 (else taken as off: pass-through) */
static bool
mmu_translating(void)
{
	return cam_mmu_probe && mmu != 0 && (rd(mmu, MMU_CTRL) & 1);
}


/* One SMC to EL3 (through Carbon at EL2): x0 back. */
static uint64_t
smc(uint64_t function, uint64_t first, uint64_t second, uint64_t third)
{
	register uint64_t x0 __asm__("x0") = function;
	register uint64_t x1 __asm__("x1") = first;
	register uint64_t x2 __asm__("x2") = second;
	register uint64_t x3 __asm__("x3") = third;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
            "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

/* (reg & mask) == want within us microseconds, by the clock; sleeping a millisecond at a time when it may */
static bool
wait_for(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want, uint32_t us, bool may_sleep)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	for (;;) {
		if ((rd(base, off) & mask) == want) {
			return true;
		}
		if (mach_absolute_time() > until) {
			return (rd(base, off) & mask) == want;
		}
		if (may_sleep && !leaving) {
			delay_for_interval(1, NSEC_PER_MSEC);
		} else {
			spin_us(10);
		}
	}
}

static void
cache_flush(vm_offset_t start, uint32_t bytes)
{
	for (vm_offset_t line = start; line < start + bytes; line += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (line) : "memory");
	}
	__asm__ volatile ("dsb sy" : : : "memory");
}

/* ---- the sensor's registers, written ---- */

static bool sensor_broken;

static bool
sensor_put(uint16_t reg, uint16_t value, uint32_t bytes)
{
	uint8_t buf[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, 0, 0 };
	uint32_t error;

	if (bytes == 2) {
		buf[2] = (uint8_t)(value >> 8);
		buf[3] = (uint8_t)value;
	} else {
		buf[2] = (uint8_t)value;
	}
	error = hakios_hsi2c_message(sbus, sensor_addr, false, buf, 2 + bytes, true);
	if (error != 0) {
		say("exynos_camera: the sensor did not take %#06x = %#x (%x)\n", reg, value, error);
		sensor_broken = true;
		return false;
	}
	return true;
}

/*
 * Setfile A's 1632 x 1224 at 30 frames a second (fimc-is-cis-3h1-setA.h, sensor_3h1_setfile_A_1632x1224_30fps): the
 * sensor's own register values, as data. Every one is a 16-bit write.
 */
static const uint16_t mode_1632x1224[][2] = {
	{ 0xFCFC, 0x4000 }, { 0x6028, 0x2000 }, { 0x6214, 0x7971 }, { 0x6218, 0x7150 }, { 0x0344, 0x0010 },
	{ 0x0348, 0x0CCF }, { 0x0346, 0x0010 }, { 0x034A, 0x099F }, { 0x034C, 0x0660 }, { 0x034E, 0x04C8 },
	{ 0x0408, 0x0000 }, { 0x040A, 0x0000 }, { 0x0342, 0x2970 }, { 0x0340, 0x04F2 }, { 0x0900, 0x0112 },
	{ 0x0386, 0x0003 }, { 0x0400, 0x0001 }, { 0x0404, 0x0020 }, { 0x379E, 0x0104 }, { 0x31B8, 0x0020 },
	{ 0x37FA, 0x0032 }, { 0xF46C, 0x0010 }, { 0xF414, 0x64C6 }, { 0xF416, 0x002F }, { 0xF462, 0x0000 },
	{ 0xF464, 0x0000 }, { 0xF476, 0x0082 }, { 0x37C2, 0x0804 }, { 0x37C6, 0x0403 }, { 0x37BE, 0x0909 },
	{ 0x37BA, 0x130D }, { 0xF44C, 0x0014 }, { 0xF452, 0x000B }, { 0xF44E, 0x0012 }, { 0x37DE, 0x0000 },
	{ 0x37E0, 0x7FE7 }, { 0x37E2, 0x03FF }, { 0x37F0, 0x007F }, { 0x0200, 0x13B8 }, { 0x021C, 0x13B8 },
	{ 0x3158, 0x0060 }, { 0x3254, 0x0001 }, { 0x3258, 0x0001 }, { 0x325C, 0x0003 }, { 0x3260, 0x0002 },
	{ 0x3298, 0x000A }, { 0x32B8, 0x0002 }, { 0x32BC, 0x0000 }, { 0x31B2, 0x0200 }, { 0x3ACE, 0xFECD },
	{ 0x3B00, 0xFEF6 }, { 0x3B32, 0xFEF6 }, { 0x3E0C, 0x0FF7 }, { 0x3DF8, 0x1008 }, { 0x3E02, 0x1008 },
	{ 0x3AC4, 0xFF29 }, { 0x3AF6, 0xFF3E }, { 0x3B28, 0xFF3E }, { 0x3E0A, 0x0FF7 }, { 0x3DF6, 0x1000 },
	{ 0x3E00, 0x1000 }, { 0x3ABA, 0xFF43 }, { 0x3AEC, 0xFF7B }, { 0x3B1E, 0xFF7B }, { 0x3E08, 0x1000 },
	{ 0x3DF4, 0x0FF7 }, { 0x3DFE, 0x0FF7 }, { 0x3DE4, 0x0001 }, { 0x3AA4, 0x0100 }, { 0xF4A2, 0x000C },
	{ 0x0136, 0x1A00 }, { 0x1130, 0x43CA }, { 0x1132, 0x0000 }, { 0x0304, 0x0007 }, { 0x0306, 0x00A3 },
	{ 0x030C, 0x0003 }, { 0x030E, 0x0053 }, { 0x300A, 0x0001 }, { 0x3092, 0x0000 }, { 0x31AA, 0x0001 },
	{ 0xB134, 0x0000 }, { 0x307C, 0x0340 }, { 0x3052, 0x0104 }, { 0x6214, 0x7970 }, { 0x0216, 0x0000 },
};
#define MODE_ENTRIES    (sizeof(mode_1632x1224) / sizeof(mode_1632x1224[0]))
#define MODE_LINES      mode_lines      /* 0x04F2: 0x0340 as the front's table leaves it */
#define MODE_MARGIN     mode_margin     /* 4: SENSOR_3H1_COARSE_INTEGRATION_TIME_MAX_MARGIN */

/* ---- stopping things (also on the way out: no sleeping, bounded) ---- */

static bool others_watched;             /* the other CSISs' DMA interrupt masks are this run's (step 4) */
static void others_watch(bool on);

static void
dma_stop(void)
{
	if (wdma == 0 || !domain_up) {
		return;
	}
	if (dma_on) {
		wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~(DMA_ON | DMA_UPDT_PTR_EN));
		dma_on = false;
	}
	if (pattern_on) {
		wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) & ~TP_ON);
		pattern_on = false;
	}
}

/* the WDMA seen idle: its active state off, or its domain gone */
static bool
dma_quiet(void)
{
	if (!domain_up) {
		return true;
	}
	return wait_for(wdma, DMA_ACT_CTRL, DMA_ON, 0, 100000, false);
}

/* the WDMA's frame in flight dropped, as the BSP's DMA cancel does it (DMA_ABORT_REQ, then the request taken back) */
static void
dma_abort(void)
{
	if (!domain_up) {
		return;
	}
	wr(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE);
	wr(wdma, VCMN + VCMN_CMN_CTRL, rd(wdma, VCMN + VCMN_CMN_CTRL) | 1u);
	(void)wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE, DMA_ABORT_DONE, 10000, false);
	wr(wdma, VCMN + VCMN_CMN_CTRL, rd(wdma, VCMN + VCMN_CMN_CTRL) & ~1u);
	wr(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE);
}

static void
stream_stop(void)
{
	if (!streaming) {
		return;
	}
	if (!cam_rear) {
		(void)sensor_put(0x0104, 0x00, 1);
		(void)sensor_put(0x6028, 0x4000, 2);
	}
	(void)sensor_put(0x0100, 0x00, 1);
	streaming = false;
	say("exynos_camera: the sensor told to stop streaming (0x0100 = 0)\n");
}

static void
link_stop(void)
{
	if (!link_on || !domain_up) {
		return;
	}
	wr(csis, CSIS_PHY_CMN_CTRL, rd(csis, CSIS_PHY_CMN_CTRL) & ~(PHY_ENABLE_CLK | (0xfu << PHY_ENABLE_DAT_SHIFT)));
	wr(csis, CSIS_CMN_CTRL, (rd(csis, CSIS_CMN_CTRL) & ~CMN_CSI_EN) | CMN_QCHANNEL_EN);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_SW_RESET);
	(void)wait_for(csis, CSIS_CMN_CTRL, CMN_SW_RESET, 0, 100, false);
	wr(csis, CSIS_INT_MSK0, 0);
	wr(csis, CSIS_INT_MSK1, 0);
	link_on = false;
}

/* the PHY's reset held and its isolation back as found */
static void
phy_off(void)
{
	if (!phy_mine) {
		return;
	}
	if (domain_up && (dphy_reset_found & DPHY_RESET_CSIS1) == 0) {
		wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~DPHY_RESET_CSIS1);
	}
	if ((iso_found & ISO_BYPASS) == 0) {
		wr(pmu, PMU_DPHY_ISO_CSIS1, rd(pmu, PMU_DPHY_ISO_CSIS1) & ~ISO_BYPASS);
	}
	phy_mine = false;
}

/*
 * The domain off again, if this run switched it on (hakios.mali.c's lesson: the low-power setting first, the DTZPC
 * save, then the power; one that does not go off is switched on again with its protection restored, and left on).
 */
static void
isp_down(void)
{
	uint64_t answer;
	uint32_t was;

	dma_stop();
	if (others_watched) {
		others_watch(false);
	}
	link_stop();
	phy_off();
	if (dma_mux_mine && domain_up) {
		wr(sysreg_isppre, dma_mux_off, dma_mux_found);
		dma_mux_mine = false;
	}
	if (cdma_mine && domain_up) {
		wr(cdma, CDMA_ARB_PRI, cdma_found[0]);
		wr(cdma, CDMA_CTRL, cdma_found[1]);
		wr(cdma, CDMA_SRAM_SPLIT, cdma_found[2]);
		wr(cdma, CDMA_MATRIX, cdma_found[3]);
		cdma_mine = false;
	}
	if (clocks_mine && !domain_mine && domain_up) {
		/* a domain the boot left on stays on: its clocks as they were found */
		for (uint32_t i = 0; i < NQCHS; i++) {
			wr(cmu_isppre, qchs[i], isppre_qch_found[i]);
		}
		wr(cmu_isppre, ISPPRE_BUS_USER, user_found);
	}
	clocks_mine = false;
	if (domain_mine) {
		was = rd(pmu, PMU_ISPPRE_MEMORY);
		wr(pmu, PMU_ISPPRE_MEMORY, (was & ~3u) | 2u);
		answer = smc(DTZPC_SMC, DTZPC_SAVE, DTZPC_ISPPRE, 0);
		say("exynos_camera: the ISPPRE domain off again: MEMORY_ISPPRE_OPTION %#x -> %#x; SMC %#x (%u, %#x): the DTZPC "
		    "save, returned %#llx\n", was, rd(pmu, PMU_ISPPRE_MEMORY), DTZPC_SMC, DTZPC_SAVE, DTZPC_ISPPRE, answer);
		if ((uint32_t)answer != 0) {
			say("exynos_camera: the protection was not saved: the domain is left ON\n");
		} else {
			domain_up = false;
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			if (!wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, false)) {
				say("exynos_camera: the domain did not go off (status %#x): on again, its protection restored, left on\n",
				    rd(pmu, PMU_ISPPRE_STATUS));
				wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) | PD_ON);
				if (wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, PD_ON, PD_WAIT_US, false)) {
					answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE, 0);
					say("exynos_camera: on again; the DTZPC restore returned %#llx\n", answer);
				} else {
					say("exynos_camera: NOT ON AGAIN EITHER: status %#x\n", rd(pmu, PMU_ISPPRE_STATUS));
				}
			}
		}
		domain_mine = false;
		say("exynos_camera: ISPPRE: configuration %#x, status %#x\n", rd(pmu, PMU_ISPPRE_CONFIG),
		    rd(pmu, PMU_ISPPRE_STATUS));
	}
	if (top_rate_mine) {
		/* the divider first, then the mux: the way back goes through the slower of the two */
		wr(cmu_top, TOP_ISPPRE_DIV, top_div_found);
		(void)wait_for(cmu_top, TOP_ISPPRE_DIV, TOP_BUSY, 0, 1000, false);
		wr(cmu_top, TOP_ISPPRE_MUX, top_mux_found);
		(void)wait_for(cmu_top, TOP_ISPPRE_MUX, TOP_BUSY, 0, 1000, false);
		top_rate_mine = false;
	}
	if (top_gate_mine) {
		wr(cmu_top, TOP_ISPPRE_GATE, top_gate_found);
		top_gate_mine = false;
	}
}

/* ---- step 3: the domain on, its clocks, what is there ---- */

/* the power domain's and CMU_ISPPRE's state, every Q-channel with its debug state, for the log (reads only) */
static void
isp_status(const char *step)
{
	char line[2][300];
	uint32_t len[2] = { 0, 0 };

	say("exynos_camera: %s: PD: ISPPRE configuration %#x, status %#x (0xf: on), DPU status %#x; CMU_TOP CLKCMU_ISPPRE_BUS "
	    "mux %#x, divider %#x, gate %#x; CMU_ISPPRE: BUS_USER %#x, PLL_CON2 %#x, BUSP divider %#x, CONTROLLER_OPTION %#x; "
	    "SYSREG_ISPPRE DRCG_EN %#x, MIPI PHY resets %#x\n", step, rd(pmu, PMU_ISPPRE_CONFIG), rd(pmu, PMU_ISPPRE_STATUS),
	    rd(pmu, PMU_DPU_STATUS), rd(cmu_top, TOP_ISPPRE_MUX), rd(cmu_top, TOP_ISPPRE_DIV), rd(cmu_top, TOP_ISPPRE_GATE),
	    rd(cmu_isppre, ISPPRE_BUS_USER), rd(cmu_isppre, 0x0108), rd(cmu_isppre, ISPPRE_BUSP_DIV),
	    rd(cmu_isppre, ISPPRE_CTRL_OPTION), rd(sysreg_isppre, SYSREG_DRCG_EN), rd(sysreg_isppre, DPHY_RESET));
	if (!cam_probe) {
		return;         /* the Q-channel sweep aborted on CMU_ISPPRE 0x303C: cam_s9_probe=1 only */
	}
	for (uint32_t off = QCH_FIRST; off <= QCH_LAST; off += 4) {
		uint32_t h = off < 0x3040 ? 0 : 1;

		if (len[h] < sizeof(line[h])) {
			len[h] += (uint32_t)snprintf(line[h] + len[h], sizeof(line[h]) - len[h], " %x:%x/%x", off & 0xff,
			    rd(cmu_isppre, off), rd(cmu_isppre, off + QCH_DBG));
		}
	}
	say("exynos_camera: %s: CMU_ISPPRE Q-channels, 0x30XX: QCH_CON/DBG_NFO (10 BTM, 14 CMU, 18 3AA, 1c 3AAM, 20-2c "
	    "CSIS0-3, 30/34 PDP cores, 38 PDP_DMA, 3c PDP_STAT_DMA):%s\n", step, line[0]);
	say("exynos_camera: %s: CMU_ISPPRE Q-channels, 0x30XX (40/44 PGEN, 48 PPMU, 4c-58 QE, 5c SysMMU, 60 AXI_P, 64/68 ATB, "
	    "6c AXI_D, 70 SYSREG):%s\n", step, line[1]);
}

static bool
isp_up(void)
{
	uint64_t answer;
	uint32_t status, user;

	say("exynos_camera: 3: map the PMU; read pd-dpu (the parent) and pd-isppre\n");
	if (pmu == 0) {
		pmu = ml_io_map(PMU_PA, PMU_SIZE);       /* once a run: camshot comes back here (io_submap is 8 MB) */
	}
	if (pmu == 0) {
		say("exynos_camera: 3: the PMU could not be mapped\n");
		return false;
	}
	iso_found = rd(pmu, PMU_DPHY_ISO_CSIS1);
	status = rd(pmu, PMU_ISPPRE_STATUS);
	say("exynos_camera: 3: DPU status %#x; ISPPRE configuration %#x, status %#x; MEMORY_ISPPRE_OPTION %#x; the D-PHY's "
	    "isolation (0x14060730) %#x\n", rd(pmu, PMU_DPU_STATUS), rd(pmu, PMU_ISPPRE_CONFIG), status,
	    rd(pmu, PMU_ISPPRE_MEMORY), iso_found);
	if ((rd(pmu, PMU_DPU_STATUS) & PD_ON) != PD_ON) {
		say("exynos_camera: 3: the parent domain (DPU) is off: ISPPRE is not switched on under it\n");
		return false;
	}
	if ((status & PD_ON) == PD_ON) {
		say("exynos_camera: 3: ISPPRE is on already (the boot left it): used as it is, no SMC, and left on\n");
	} else {
		say("exynos_camera: 3: ISPPRE on: configuration [3:0] = 0xF, status waited for (%u ms at the most)\n",
		    PD_WAIT_US / 1000);
		domain_mine = true;
		wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) | PD_ON);
		if (!wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, PD_ON, PD_WAIT_US, true)) {
			say("exynos_camera: 3: the domain did not come on (status %#x): its configuration back to off\n",
			    rd(pmu, PMU_ISPPRE_STATUS));
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			(void)wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, true);
			domain_mine = false;
			return false;
		}
		say("exynos_camera: 3: the domain is on (status %#x); about to make SMC %#x (%u, %#x, 0): the DTZPC restore; "
		    "Carbon, at EL2, passes it on to EL3\n", rd(pmu, PMU_ISPPRE_STATUS), DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE);
		answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE, 0);
		say("exynos_camera: 3: SMC %#x returned %#llx\n", DTZPC_SMC, answer);
		if ((uint32_t)answer != 0) {
			say("exynos_camera: 3: %s: nothing in the domain is touched; its power goes again (no save: nothing was "
			    "restored)\n", answer == (uint64_t)-1 ? "the call is not known to whoever answered it" : "a refusal");
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			(void)wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, true);
			domain_mine = false;
			return false;
		}
	}
	domain_up = true;

	say("exynos_camera: 3: map CMU_ISPPRE, SYSREG_ISPPRE, CSIS1, its D-PHY, its WDMA and the DMA common%s%s\n",
	    cam_mmu_probe ? ", the SysMMU" : "", cam_probe ? ", the other CSISs' DMA commons" : "");
	if (cmu_isppre == 0) {
		cmu_isppre = ml_io_map(CMU_ISPPRE_PA, 0x8000);    /* the Q-channels' debug states are at +0x7010 */
		sysreg_isppre = ml_io_map(SYSREG_ISPPRE_PA, 0x1000);
		csis = ml_io_map(CSIS1_PA, 0x1000);
		dphy = ml_io_map(CSIS1_PHY_PA, phy_bytes);
		wdma = ml_io_map(CSIS1_WDMA_PA, 0x1000);
		cdma = ml_io_map(CSIS_DMA_PA, 0x1000);
		if (cam_mmu_probe) {
			mmu = ml_io_map(SYSMMU_PA, 0x1000);
		}
		if (cam_probe) {
			for (uint32_t i = 0; i < 3; i++) {
				other_cmn[i] = ml_io_map(other_cmn_pa[i] & ~0xfffULL, 0x1000);
			}
		}
	}
	if (cam_switch && csis == 0) {
		/* the switch's step 5: the other camera's way in, the first time it is brought up in the run (side_set()) */
		csis = ml_io_map(CSIS1_PA, 0x1000);
		dphy = ml_io_map(CSIS1_PHY_PA, phy_bytes);
		wdma = ml_io_map(CSIS1_WDMA_PA, 0x1000);
		say("exynos_camera: switch: 5: %s, its D-PHY and its WDMA mapped (%#llx, %#llx, %#llx)\n", csis_name, CSIS1_PA,
		    CSIS1_PHY_PA, CSIS1_WDMA_PA);
	}
	if (cmu_isppre == 0 || sysreg_isppre == 0 || csis == 0 || dphy == 0 || wdma == 0 || cdma == 0 ||
	    (cam_mmu_probe && mmu == 0) ||
	    (cam_probe && (other_cmn[0] == 0 || other_cmn[1] == 0 || other_cmn[2] == 0))) {
		say("exynos_camera: 3: a block could not be mapped\n");
		return false;
	}

	top_gate_found = rd(cmu_top, TOP_ISPPRE_GATE);
	say("exynos_camera: 3: CMU_TOP's CLKCMU_ISPPRE_BUS: mux %#x, divider %#x, gate %#x; CMU_ISPPRE: BUS_USER %#x, BUSP "
	    "divider %#x, Q-channels CSIS1 %#x, SysMMU %#x\n", rd(cmu_top, TOP_ISPPRE_MUX), rd(cmu_top, TOP_ISPPRE_DIV),
	    top_gate_found, rd(cmu_isppre, ISPPRE_BUS_USER), rd(cmu_isppre, ISPPRE_BUSP_DIV), rd(cmu_isppre, QCH_CSIS1),
	    rd(cmu_isppre, QCH_SYSMMU));
	if ((top_gate_found & (GATE_MANUAL | GATE_ON)) != (GATE_MANUAL | GATE_ON)) {
		wr(cmu_top, TOP_ISPPRE_GATE, top_gate_found | GATE_MANUAL | GATE_ON);
		top_gate_mine = true;
	}
	/*
	 * The bus's rate. The boot leaves CLKCMU_ISPPRE_BUS at its reset setting, mux 2 (SHARED2_DIV2) divided by 16:
	 * about 50 MHz, and at that rate CSIS1 overflowed and VC0's WDMA filled its FIFO (DMA_ERROR) 28 lines into the
	 * frame (cam-fix2, 3 November). Android's INT table (cmucal-vclklut.c, vddi's nm level) has mux 1, SHARED1_DIV4,
	 * undivided: 466 MHz (BUSP, half of it, 233 MHz: blk_isppre). Taken here: mux 1 divided by 1 + cam_s9_ispdiv
	 * (default 1: 233 MHz, half Android's, no voltage asked of INT). Mux first (to the lower rate), then the divider
	 */
	top_mux_found = rd(cmu_top, TOP_ISPPRE_MUX);
	top_div_found = rd(cmu_top, TOP_ISPPRE_DIV);
	if ((top_mux_found & 3u) != ISPPRE_MUX_SHARED1_DIV4 || (top_div_found & 0xfu) != cam_ispdiv) {
		top_rate_mine = true;
		wr(cmu_top, TOP_ISPPRE_MUX, (top_mux_found & ~3u) | ISPPRE_MUX_SHARED1_DIV4);
		if (!wait_for(cmu_top, TOP_ISPPRE_MUX, TOP_BUSY, 0, 1000, true)) {
			say("exynos_camera: 3: CLKCMU_ISPPRE_BUS's mux stays busy (%#x)\n", rd(cmu_top, TOP_ISPPRE_MUX));
		}
		wr(cmu_top, TOP_ISPPRE_DIV, (top_div_found & ~0xfu) | cam_ispdiv);
		if (!wait_for(cmu_top, TOP_ISPPRE_DIV, TOP_BUSY, 0, 1000, true)) {
			say("exynos_camera: 3: CLKCMU_ISPPRE_BUS's divider stays busy (%#x)\n", rd(cmu_top, TOP_ISPPRE_DIV));
		}
	}
	say("exynos_camera: 3: CLKCMU_ISPPRE_BUS: mux %#x -> %#x, divider %#x -> %#x (SHARED1_DIV4, 466 MHz, / %u)\n",
	    top_mux_found, rd(cmu_top, TOP_ISPPRE_MUX), top_div_found, rd(cmu_top, TOP_ISPPRE_DIV), cam_ispdiv + 1);
	user = user_found = rd(cmu_isppre, ISPPRE_BUS_USER);
	for (uint32_t i = 0; i < NQCHS; i++) {
		isppre_qch_found[i] = rd(cmu_isppre, qchs[i]);
	}
	clocks_mine = true;
	if ((user & (1u << 4)) == 0) {
		wr(cmu_isppre, ISPPRE_BUS_USER, user | (1u << 4));
		if (!wait_for(cmu_isppre, ISPPRE_BUS_USER, 1u << 7, 0, 1000, true)) {
			say("exynos_camera: 3: the ISPPRE bus's mux stays busy (%#x)\n", rd(cmu_isppre, ISPPRE_BUS_USER));
		}
	}
	for (uint32_t i = 0; i < NQCHS; i++) {
		wr(cmu_isppre, qchs[i], isppre_qch_found[i] | QCH_REQ);
	}
	say("exynos_camera: 3: clocks: CMU_TOP's gate %#x, BUS_USER %#x (bit 4: CMU_TOP's clock), Q-channels CSIS1 %#x, "
	    "SysMMU %#x (bit 1: requested)\n", rd(cmu_top, TOP_ISPPRE_GATE), rd(cmu_isppre, ISPPRE_BUS_USER),
	    rd(cmu_isppre, QCH_CSIS1), rd(cmu_isppre, QCH_SYSMMU));
	isp_status("3");

	dphy_reset_found = rd(sysreg_isppre, DPHY_RESET);
	say("exynos_camera: 3: CSIS1: version %#x, CMN_CTRL %#x, PHY_STATUS %#x, PHY_CMN_CTRL %#x; the PHYs' resets "
	    "(0x16210500) %#x\n", rd(csis, CSIS_VERSION), rd(csis, CSIS_CMN_CTRL), rd(csis, CSIS_PHY_STATUS),
	    rd(csis, CSIS_PHY_CMN_CTRL), dphy_reset_found);
	say("exynos_camera: 3: VC0's WDMA: CTRL %#x, FMT %#x, ACT_CTRL %#x, ADDR1 %#x; its DMA common: INT_SRC %#x, ERR_CODE "
	    "%#x; the DMA common: ARB_PRI %#x, CTRL %#x, SRAM_SPLIT %#x, MATRIX %#x, TEST_PATTERN %#x\n",
	    rd(wdma, DMA_CTRL), rd(wdma, DMA_FMT), rd(wdma, DMA_ACT_CTRL), rd(wdma, DMA_ADDR(0)),
	    rd(wdma, VCMN + VCMN_INT_SRC),
	    rd(wdma, VCMN + VCMN_ERR_CODE), rd(cdma, CDMA_ARB_PRI), rd(cdma, CDMA_CTRL), rd(cdma, CDMA_SRAM_SPLIT),
	    rd(cdma, CDMA_MATRIX), rd(cdma, TP_ENABLE));
	if (cam_mmu_probe) {
		say("exynos_camera: 3: the SysMMU: MMU_CTRL %#x (bit 0: translating), CFG %#x, STATUS %#x, VERSION %#x\n",
		    rd(mmu, MMU_CTRL), rd(mmu, MMU_CFG), rd(mmu, MMU_STATUS), rd(mmu, MMU_VERSION));
	} else {
		say("exynos_camera: 3: the SysMMU is not read (cam_s9_mmu_probe=1 reads it): taken as off, pass-through\n");
	}
	if ((rd(csis, CSIS_VERSION) == 0 || rd(csis, CSIS_VERSION) == 0xffffffffu)) {
		say("exynos_camera: 3: CSIS1's version reads %#x: is its clock there?\n", rd(csis, CSIS_VERSION));
	}
	return true;
}

/* ---- step 4: the PHY, the link set up, the WDMA, the test pattern ---- */

static bool
buffer_get(void)
{
	if (buffer != 0) {
		return !buffer_busy;
	}
	if (MEM_PA < MEM_FLOOR || MEM_PA + MEM_BYTES > MEM_CEILING || MEM_PA + MEM_BYTES > 0x100000000ULL) {
		say("exynos_camera: the frame's memory %#llx + %u is not in the gap %#llx - %#llx: not used\n", MEM_PA, MEM_BYTES,
		    MEM_FLOOR, MEM_CEILING);
		return false;
	}
	/*
	 * ... and none of it may be memory the VM manages: where a loader's device tree hands the kernel more of the lower
	 * bank (the ios-27 tree's extra RAM), a range that reached into the camera's would be written over by the DMA
	 */
	for (uint64_t pa = MEM_PA; pa < MEM_PA + MEM_BYTES; pa += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)(pa >> PAGE_SHIFT))) {
			say("exynos_camera: the frame's memory: %#llx is the VM's RAM (the loader gave the kernel the camera's range "
			    "%#llx-%#llx): no DMA in this run\n", pa, MEM_PA, MEM_PA + MEM_BYTES - 1);
			buffer_busy = true;
			return false;
		}
	}
	if ((uint64_t)FRAME_W * 2 * FRAME_H > SLOT_BYTES || (uint64_t)RGB_OFF >= MEM_BYTES) {
		say("exynos_camera: the frame's memory: a ring of %u slots of %u bytes and a still do not fit %u bytes\n", RING_SLOTS,
		    SLOT_BYTES, MEM_BYTES);
		return false;
	}
	buffer = hakios_physmap_wc(MEM_PA, MEM_BYTES);
	if (buffer == 0) {
		say("exynos_camera: the frame's memory (%u bytes at %#llx, physical) cannot be mapped\n", MEM_BYTES, MEM_PA);
		return false;
	}
	buffer_pa = MEM_PA;
	if (cam_cached) {
		/* (with cam_switch=1 the ring of the larger frame, the rear camera's: either camera's frames are read through it) */
		buffer_cached = hakios_physmap_cached(MEM_PA, (uint64_t)RING_SLOTS * (cam_switch ? REAR_SLOT_BYTES : SLOT_BYTES));
		say("exynos_camera: cam_s9_cached=1: the ring mapped a second time, cached, for read() (at %#lx)%s\n",
		    (unsigned long)buffer_cached, buffer_cached ? "" : ": NOT mapped, read() uses the uncached mapping");
	}
	say("exynos_camera: the buffer: %u bytes at %#llx (physical, outside XNU's RAM, below 4 GB; mapped write-combined "
	    "at %#lx)\n", BUF_BYTES, buffer_pa, (unsigned long)buffer);
	return true;
}

static void
buffer_fill(void)
{
	memset((void *)buffer, CANARY, RING_SLOTS * SLOT_BYTES);
	cache_flush(buffer, RING_SLOTS * SLOT_BYTES);
	frame = buffer;
}

/* What the DMA wrote: how much, how far, a checksum, the first bytes. Returns the bytes up to the last one changed. */
static uint32_t
buffer_report(const char *step)
{
	const uint8_t *b = (const uint8_t *)frame;
	uint32_t changed = 0, last = 0, sum = 0, fnv = 2166136261u;

	cache_flush(frame, BUF_BYTES);
	/* eight bytes a read: the mapping is not cached, and a byte a read over 4 MB is slow */
	for (uint32_t i = 0; i < BUF_BYTES; i += 8) {
		uint64_t w = *(const volatile uint64_t *)(frame + i);

		if (w == 0xA5A5A5A5A5A5A5A5ULL) {
			continue;
		}
		for (uint32_t k = 0; k < 8; k++) {
			if (((w >> (8 * k)) & 0xff) != CANARY) {
				changed++;
				last = i + k + 1;
			}
		}
	}
	for (uint32_t i = 0; i < last; i += 8) {
		uint64_t w = *(const volatile uint64_t *)(frame + i);

		for (uint32_t k = 0; k < 8 && i + k < last; k++) {
			uint8_t c = (uint8_t)(w >> (8 * k));

			sum += c;
			fnv = (fnv ^ c) * 16777619u;
		}
	}
	frame_last = last;
	say("exynos_camera: %s: the buffer: %u bytes changed, the last at %u (%u a line over %u lines); sum %#x, FNV-1a "
	    "%#x\n", step, changed, last, last / FRAME_H, FRAME_H, sum, fnv);
	say("exynos_camera: %s: its first bytes: %02x %02x %02x %02x %02x %02x %02x %02x  %02x %02x %02x %02x %02x %02x %02x "
	    "%02x; at %u: %02x %02x %02x %02x %02x %02x %02x %02x\n", step, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
	    b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15], LINE_BYTES, b[LINE_BYTES], b[LINE_BYTES + 1],
	    b[LINE_BYTES + 2], b[LINE_BYTES + 3], b[LINE_BYTES + 4], b[LINE_BYTES + 5], b[LINE_BYTES + 6], b[LINE_BYTES + 7]);
	return last;
}

/* the D-PHY's isolation off and its reset released (exynos_mipi_phy_power_on) */
static void
phy_on(void)
{
	say("exynos_camera: 4: the D-PHY of %s: isolation bypass, PMU %#x %#x |= 1; reset bit %#x of 0x16210500 (%#x) cleared, "
	    "then set\n", csis_name, iso_off, iso_found, dphy_reset_bit, rd(sysreg_isppre, DPHY_RESET));
	phy_mine = true;
	wr(pmu, PMU_DPHY_ISO_CSIS1, rd(pmu, PMU_DPHY_ISO_CSIS1) | ISO_BYPASS);
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~DPHY_RESET_CSIS1);
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) | DPHY_RESET_CSIS1);
	say("exynos_camera: 4: the D-PHY: isolation %#x, resets %#x\n", rd(pmu, PMU_DPHY_ISO_CSIS1),
	    rd(sysreg_isppre, DPHY_RESET));
}

/* CSIS1 reset and set up for the mode (csi_hw_reset, csi_hw_s_lane, _s_control, _s_config, _s_config_dma(_cmn)) */
static bool
link_setup(void)
{
	uint32_t v;

	if (dma_mux_off != 0 && !dma_mux_mine) {
		/*
		 * the WDMA's input (fimc_is_hw_camif_cfg's "DMA input MUX"): ISPPRE_SC_CON2, GLUEMUX_PDP_DMA0_OTF_SEL, 1 for
		 * a mode without the phase-detection path (the CSIS itself; 2 and 3 are the PDP cores). As found on the way down
		 */
		dma_mux_found = rd(sysreg_isppre, dma_mux_off);
		dma_mux_mine = true;
		wr(sysreg_isppre, dma_mux_off, 1);
		/* (only this word is read: SC_CON8 and PDP_IN_EN beside it are the secure world's, and reading them aborts) */
		say("exynos_camera: %s's WDMA's input mux (SYSREG_ISPPRE %#x): %#x -> %#x (1: the CSIS itself)\n", csis_name,
		    dma_mux_off, dma_mux_found, rd(sysreg_isppre, dma_mux_off));
	}
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_SW_RESET);
	if (!wait_for(csis, CSIS_CMN_CTRL, CMN_SW_RESET, 0, 100, false)) {
		say("exynos_camera: %s's reset does not finish (CMN_CTRL %#x)\n", csis_name, rd(csis, CSIS_CMN_CTRL));
		return false;
	}
	link_on = true;         /* (from here, the way down resets it again) */
	wr(csis, CSIS_INT_MSK0, CSIS_IRQ_MASK0);
	wr(csis, CSIS_INT_MSK1, CSIS_IRQ_MASK1);
	wr(csis, CSIS_INT_SRC0, rd(csis, CSIS_INT_SRC0));
	wr(csis, CSIS_INT_SRC1, rd(csis, CSIS_INT_SRC1));
	v = rd(csis, CSIS_CMN_CTRL) & ~((3u << CMN_LANES_SHIFT) | (3u << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_CMN_CTRL, v | ((cam_lanes - 1) << CMN_LANES_SHIFT) | (cam_interleave << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_PHY_CMN_CTRL, (rd(csis, CSIS_PHY_CMN_CTRL) & ~(0xfu << PHY_ENABLE_DAT_SHIFT)) |
	    (((1u << cam_lanes) - 1) << PHY_ENABLE_DAT_SHIFT));
	/* VC0 RAW10 1632 x 1224, two pixels a clock; CH1 nothing; CH2 VC0's embedded data (0 x 0); CH3 nothing */
	/* (the rear camera's mode: VC0 RAW10 2016 x 1512; CH1 nothing of VC0, CH2 nothing of VC2, CH3 nothing of VC3) */
	for (uint32_t ch = 0; ch < 4; ch++) {
		wr(csis, CSIS_ISP_CONFIG(ch), (rd(csis, CSIS_ISP_CONFIG(ch)) & ~0x33ffu) | (1u << 12) | (ch_format[ch] << 2) |
		    ch_vc[ch]);
		wr(csis, CSIS_ISP_RESOL(ch), ch == 0 ? (FRAME_H << 16) | FRAME_W : 0);
	}

	/* VC0's WDMA: 2D, legacy storage, RAW10 (or PACK12), the width; its common: OTF in, RAW10 */
	v = rd(wdma, DMA_FMT) & ~0x3fu;
	wr(wdma, DMA_FMT, v | (cam_pack12 ? DMA_PACK12 : 0));
	wr(wdma, DMA_RESOL, (rd(wdma, DMA_RESOL) & ~0x3fffu) | FRAME_W);
	wr(wdma, VCMN + VCMN_OTF_FORMAT, rd(wdma, VCMN + VCMN_OTF_FORMAT) & ~3u);
	wr(wdma, VCMN + VCMN_DATA_CTRL, rd(wdma, VCMN + VCMN_DATA_CTRL) & ~1u);
	wr(wdma, VCMN + VCMN_INT_MASK, VCMN_IRQ_MASK);
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	say("exynos_camera: CSIS1 set up: CMN_CTRL %#x, PHY_CMN_CTRL %#x, CH0 %#x %#x, CH2 %#x; WDMA FMT %#x, RESOL %#x; "
	    "its common: DATA_CTRL %#x, OTF_FORMAT %#x\n", rd(csis, CSIS_CMN_CTRL), rd(csis, CSIS_PHY_CMN_CTRL),
	    rd(csis, CSIS_ISP_CONFIG(0)), rd(csis, CSIS_ISP_RESOL(0)), rd(csis, CSIS_ISP_CONFIG(2)), rd(wdma, DMA_FMT),
	    rd(wdma, DMA_RESOL), rd(wdma, VCMN + VCMN_DATA_CTRL), rd(wdma, VCMN + VCMN_OTF_FORMAT));
	return true;
}

/* the buffer to all eight frame pointers and the output on (csi_hw_s_dma_addr, csi_hw_s_output_dma) */
static void
dma_start(void)
{
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~DMA_FRAMEPTR_MASK);
	for (uint32_t i = 0; i < 8; i++) {
		wr(wdma, DMA_ADDR(i), (uint32_t)buffer_pa);
	}
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	dma_on = true;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) | DMA_ON | DMA_UPDT_PTR_EN);
}

/* the DMA common as csi_hw_s_dma_common leaves it (found values kept, put back on the way down) */
static void
dma_common(void)
{
	if (!cdma_mine) {
		cdma_found[0] = rd(cdma, CDMA_ARB_PRI);
		cdma_found[1] = rd(cdma, CDMA_CTRL);
		cdma_found[2] = rd(cdma, CDMA_SRAM_SPLIT);
		cdma_found[3] = rd(cdma, CDMA_MATRIX);
		cdma_mine = true;
	}
	wr(cdma, CDMA_ARB_PRI, (cdma_found[0] & ~0xfu) | (1u << 2) | 2u);
	wr(cdma, CDMA_CTRL, cdma_found[1] | (1u << 1));
	wr(cdma, CDMA_SRAM_SPLIT, (cdma_found[2] & ~0x03ff03ffu) | (0x140u << 16) | 0x140u);
	wr(cdma, CDMA_MATRIX, cdma_found[3] & ~0x1fu);
}

/* the link's and the WDMA's state as last read (camshot's failure line gives it) */
static struct {
	bool taken;
	uint32_t src0, src1, frm, phy, ctrl, act, fcnt, isrc, err;
} snap;

static void
snap_take(void)
{
	if (!domain_up || csis == 0 || wdma == 0) {
		return;
	}
	snap.src0 = rd(csis, CSIS_INT_SRC0);
	snap.src1 = rd(csis, CSIS_INT_SRC1);
	snap.frm = rd(csis, CSIS_FRM_CNT_CH0);
	snap.phy = rd(csis, CSIS_PHY_STATUS);
	snap.ctrl = rd(wdma, DMA_CTRL);
	snap.act = rd(wdma, DMA_ACT_CTRL);
	snap.fcnt = rd(wdma, DMA_FCNTSEQ_STAT);
	snap.isrc = rd(wdma, VCMN + VCMN_INT_SRC);
	snap.err = rd(wdma, VCMN + VCMN_ERR_CODE);
	snap.taken = true;
}

static void
dma_log(const char *step)
{
	snap_take();
	say("exynos_camera: %s: WDMA CTRL %#x, ACT_CTRL %#x, FCNTSEQ_STAT %#x; its common: INT_SRC %#x (frame start [7:4], "
	    "end [11:8], error 12, abort done 16), ERR_CODE %#x, CRC %#x, CMN_CTRL %#x; the pattern %#x\n", step,
	    rd(wdma, DMA_CTRL), rd(wdma, DMA_ACT_CTRL), rd(wdma, DMA_FCNTSEQ_STAT), rd(wdma, VCMN + VCMN_INT_SRC),
	    rd(wdma, VCMN + VCMN_ERR_CODE), rd(wdma, VCMN + VCMN_CRC_RESULT), rd(wdma, VCMN + VCMN_CMN_CTRL),
	    rd(cdma, TP_ENABLE));
	if (cam_probe) {
		say("exynos_camera: %s: the others' INT_SRC (VC0 ACT_CTRL): CSIS0 %#x (%#x), CSIS2 %#x (%#x), CSIS3 %#x (%#x)\n",
		    step, rd(other_cmn[0], 0x400 + VCMN_INT_SRC), rd(other_cmn[0], DMA_ACT_CTRL),
		    rd(other_cmn[1], 0x400 + VCMN_INT_SRC), rd(other_cmn[1], DMA_ACT_CTRL),
		    rd(other_cmn[2], 0x400 + VCMN_INT_SRC), rd(other_cmn[2], DMA_ACT_CTRL));
	}
	say("exynos_camera: %s: CSIS1 INT_SRC0 %#x (frame start [27:24], end [23:20], SOT [19:16], lost FS [15:12], lost FE "
	    "[11:8], overflow 4, wrong config 3, ECC 2, CRC 1, ID 0), INT_SRC1 %#x (V/H size mismatch [15:12]/[11:8]), "
	    "FRM_CNT_CH0 %u, PHY_STATUS %#x\n", step, rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_INT_SRC1),
	    rd(csis, CSIS_FRM_CNT_CH0), rd(csis, CSIS_PHY_STATUS));
}

/* the other three CSISs' DMA interrupts unmasked for the pattern's while (so a frame that goes there shows), and back */
static uint32_t other_mask_found[3];

static void
others_watch(bool on)
{
	if (!cam_probe) {
		return;         /* the other CSISs are not touched unless cam_s9_probe=1 */
	}
	for (uint32_t i = 0; i < 3; i++) {
		if (on) {
			other_mask_found[i] = rd(other_cmn[i], 0x400 + VCMN_INT_MASK);
			wr(other_cmn[i], 0x400 + VCMN_INT_MASK, VCMN_IRQ_MASK);
			wr(other_cmn[i], 0x400 + VCMN_INT_SRC, rd(other_cmn[i], 0x400 + VCMN_INT_SRC));
		} else if (others_watched && domain_up) {
			wr(other_cmn[i], 0x400 + VCMN_INT_MASK, other_mask_found[i]);
		}
	}
	others_watched = on;
}

static void
pattern_on_now(void)
{
	wr(cdma, TP_CTRL, (rd(cdma, TP_CTRL) & ~0xffffffu) | (16u << 16) | (8u << 8) | 2u);
	wr(cdma, TP_RESOL, (FRAME_H << 16) | FRAME_W);
	wr(cdma, TP_ENABLE, TP_DUAL | TP_VBLANK);
	pattern_on = true;
	wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) | TP_ON);
}

static bool
pattern_frame(void)
{
	uint32_t last, cmn;
	bool ended;

	if (mmu_translating()) {
		say("exynos_camera: 4: the SysMMU is on (MMU_CTRL %#x): the WDMA's addresses would be translated by a table "
		    "this driver did not make; no DMA\n", rd(mmu, MMU_CTRL));
		return false;
	}
	if (!buffer_get()) {
		return false;
	}
	buffer_fill();
	phy_on();
	say("exynos_camera: 4: %s reset and set up for %u x %u RAW10 on VC0 (%s), %u lanes\n", csis_name, FRAME_W, FRAME_H,
	    cam_pack12 ? "PACK12" : "RAW10 as it comes", cam_lanes);
	if (!link_setup()) {
		return false;
	}
	dma_common();
	say("exynos_camera: 4: VC0's WDMA to %#llx, the output on; then the test pattern generator, %u x %u, two pixels a "
	    "clock, vertical blank %u clocks: ONE frame, its end waited for (2 s at the most)\n", buffer_pa, FRAME_W, FRAME_H,
	    TP_VBLANK);
	cmn = rd(wdma, VCMN + VCMN_CMN_CTRL);
	if (cmn & 1) {
		wr(wdma, VCMN + VCMN_CMN_CTRL, cmn & ~1u);
	}
	say("exynos_camera: 4: before: WDMA ACT_CTRL %#x (bit 16: aborted, bit 0: active), DMA_CMN_CTRL %#x -> %#x (bit 0: "
	    "abort request); CSIS1 CLK_CTRL %#x; the DMA common: CTRL %#x, CLK_CTRL %#x\n", rd(wdma, DMA_ACT_CTRL), cmn,
	    rd(wdma, VCMN + VCMN_CMN_CTRL), rd(csis, CSIS_CLK_CTRL), rd(cdma, CDMA_CTRL), rd(cdma, CDMA_CLK_CTRL));
	if (cam_mmu_probe) {
		say("exynos_camera: 4: the SysMMU: CTRL %#x, CFG %#x, STATUS %#x\n", rd(mmu, MMU_CTRL), rd(mmu, MMU_CFG),
		    rd(mmu, MMU_STATUS));
	}
	others_watch(true);
	dma_start();
	pattern_on_now();
	ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 500000, true);
	if (!ended && (rd(wdma, VCMN + VCMN_INT_SRC) & DMA_FRM_START0) == 0) {
		dma_log("4, the link off");
		say("exynos_camera: 4: no frame start on CSIS1's WDMA in 500 ms with the link off (Android's way for the "
		    "pattern): the pattern off, CSIS1's link enabled as csi_hw_enable does (UPDATE_SHADOW, PHY_SEL 0, no "
		    "Q-channel, CSI_EN; no clock lane: no sensor), the pattern on again, 1.5 s\n");
		wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) & ~TP_ON);
		delay_for_interval(5, NSEC_PER_MSEC);
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_UPDATE_SHADOW);
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~(CMN_PHY_SEL | CMN_QCHANNEL_EN));
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_CSI_EN);
		wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
		pattern_on_now();
		ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 1500000, true);
		say("exynos_camera: 4: with the link on: %s (CMN_CTRL %#x)\n", ended ? "THE FRAME ENDED" :
		    "no frame end either", rd(csis, CSIS_CMN_CTRL));
	} else if (!ended) {
		/* it started: give it the rest of the 2 s */
		ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 1500000, true);
	}
	dma_stop();
	delay_for_interval(50, NSEC_PER_MSEC);
	say("exynos_camera: 4: %s; the WDMA and the pattern off\n", ended ? "THE FRAME ENDED" : "no frame end in 2 s");
	dma_log("4");
	others_watch(false);
	if (!ended) {
		isp_status("4");
	}
	if (!dma_quiet()) {
		say("exynos_camera: 4: the WDMA still reads active (ACT_CTRL %#x): no more DMA into the buffer this run\n",
		    rd(wdma, DMA_ACT_CTRL));
		buffer_busy = true;
	}
	last = buffer_report("4");
	if (last == 0) {
		say("exynos_camera: 4: nothing reached the buffer\n");
		return false;
	}
	say("exynos_camera: 4: THE PATTERN REACHED MEMORY through %s's WDMA: %u bytes (%u x %u RAW10 packed would be %u)\n",
	    csis_name, last, FRAME_W, FRAME_H, FRAME_W * FRAME_H * 10 / 8);
	return true;
}

/* ---- step 5: a frame of the sensor's ---- */

static uint32_t
sensor_get16(uint16_t reg)
{
	uint8_t b[2] = { 0, 0 };

	return sensor_get(reg, b, 2) ? 0xffffffffu : (uint32_t)((b[0] << 8) | b[1]);
}

/* the D-PHY's timing for 719 Mb/s a lane (csi_hw_s_phy_default_value, csi_hw_s_phy_config, not USE_PHY_LINK) */
static void
phy_setup(void)
{
	if (dphy_bias) {
		/* CSIS0's block (csi_hw_s_phy_default_value, instance A): BIAS_CTRL_01, 03, 05 and 06 */
		wr(dphy, DPHY_BIAS_CTRL(1), 0x00000010);
		wr(dphy, DPHY_BIAS_CTRL(3), 0x00000005);
		wr(dphy, DPHY_BIAS_CTRL(5), 0x00000068);
		wr(dphy, DPHY_BIAS_CTRL(6), 0x0000006C);
	}
	wr(dphy, DPHY_ACTRL_SC_06, 2);
	wr(dphy, DPHY_DCTRL_SC_02, (rd(dphy, DPHY_DCTRL_SC_02) & ~0xffu) | 1u);
	for (uint32_t lane = 0; lane < cam_lanes; lane++) {
		wr(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(lane), rd(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(lane)) & ~(3u << 5));
		wr(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(lane), rd(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(lane)) & ~1u);
		wr(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(lane), rd(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(lane)) | (1u << 2));
		wr(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(lane), (rd(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(lane)) & ~0xffu) |
		    SETTLE_719);
	}
	say("exynos_camera: 5: the D-PHY: SC_06 %#x, SC_02 %#x; lane 0: SD_08 %#x, SD_05 %#x, SD_06 %#x (settle), SD_13 %#x; "
	    "lane 1: %#x %#x %#x %#x\n", rd(dphy, DPHY_ACTRL_SC_06), rd(dphy, DPHY_DCTRL_SC_02), rd(dphy, DPHY_ACTRL_SD_08),
	    rd(dphy, DPHY_DCTRL_SD_05), rd(dphy, DPHY_DCTRL_SD_06), rd(dphy, DPHY_DCTRL_SD_13),
	    rd(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(1)), rd(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(1)),
	    rd(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(1)), rd(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(1)));
}

/* the mean of a 64 x 64 patch in the middle, read as RAW10 in 16 bits (the WDMA's) at the stride given */
static void
patch_mean(uint32_t stride)
{
	const uint8_t *b = (const uint8_t *)frame;
	uint64_t sum = 0;
	uint32_t lo = 1023, hi = 0, n = 0, over = 0;

	if (stride < LINE_BYTES || (uint64_t)stride * FRAME_H > BUF_BYTES) {
		say("exynos_camera: 5: a stride of %u does not hold the frame: no patch\n", stride);
		return;
	}
	for (uint32_t y = FRAME_H / 2 - 32; y < FRAME_H / 2 + 32; y++) {
		const uint8_t *line = b + (uint64_t)y * stride;

		for (uint32_t x = FRAME_W / 2 - 32; x < FRAME_W / 2 + 32; x++) {
			uint32_t w = (uint32_t)line[2 * x] | ((uint32_t)line[2 * x + 1] << 8);
			uint32_t p = w & 0x3ff;

			over += w > 0x3ff;
			sum += p;
			lo = p < lo ? p : lo;
			hi = p > hi ? p : hi;
			n++;
		}
	}
	say("exynos_camera: 5: THE PATCH (64 x 64 in the middle, 16-bit RAW10 at a stride of %u): mean %llu.%02llu of 1023 "
	    "(about 64 is black), %u to %u; %u samples above 10 bits (the fill's 0xA5A5, or not RAW10 in 16 bits)\n", stride,
	    sum / n, (sum % n) * 100 / n, lo, hi, over);
}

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
#define AE_CLIP                 1000            /* a sample at or above this is clipped */

static uint32_t ae_lines, ae_again = 0x20, ae_dgain = 0x100;   /* as last written */
static uint32_t again_min = 0x20, again_max = 0x200, dgain_max = 0x400;
static uint32_t cam_ae = 1, cam_ae_frames = 15, cam_dgain = 0x400;
static uint32_t shot_slot;               /* the ring's slot of the frame taken */
static uint32_t dma_errors, slot_fix, ring_written, ring_checks;     /* frame_wait()'s */

struct meter {
	uint32_t mean[3];       /* R, G, B less the black level */
	uint32_t clipped;       /* per mille of the green samples */
	uint32_t cells;
};

static uint32_t cam_bayer = 1, cam_stride;
static const uint8_t bayer_place[4][4] = {      /* the colour of a cell's four places (0 R, 1 G, 2 B), row by row */
	{ 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 },
};

static void
meter(vm_offset_t raw, struct meter *m)
{
	const uint8_t *place = bayer_place[cam_bayer & 3];
	uint64_t sum[3] = { 0, 0, 0 };
	uint32_t n = 0, clip = 0;

	for (uint32_t y = FRAME_H / 4; y < FRAME_H * 3 / 4; y += 16) {
		const volatile uint32_t *top = (const volatile uint32_t *)(raw + (uint64_t)y * LINE_BYTES);
		const volatile uint32_t *bottom = (const volatile uint32_t *)(raw + (uint64_t)(y + 1) * LINE_BYTES);

		for (uint32_t x = FRAME_W / 4; x < FRAME_W * 3 / 4; x += 16) {
			uint32_t a = top[x / 2], b = bottom[x / 2];
			uint32_t v[4] = { a & 0x3ff, (a >> 16) & 0x3ff, b & 0x3ff, (b >> 16) & 0x3ff };

			for (uint32_t i = 0; i < 4; i++) {
				sum[place[i]] += v[i] > BLACK_LEVEL ? v[i] - BLACK_LEVEL : 0;
				clip += place[i] == 1 && v[i] >= AE_CLIP;
			}
			n++;
		}
	}
	m->cells = n;
	m->mean[0] = (uint32_t)(sum[0] / n);
	m->mean[1] = (uint32_t)(sum[1] / (2 * n));
	m->mean[2] = (uint32_t)(sum[2] / n);
	m->clipped = clip * 1000 / (2 * n);
}

static bool
exposure_put(uint32_t lines, uint32_t again, uint32_t dgain)
{
	bool ok;

	ok = (!sensor_hold || sensor_put(0x0104, 0x01, 1)) && sensor_put(0x0202, (uint16_t)lines, 2) &&
	    sensor_put(0x0204, (uint16_t)again, 2) && sensor_put(0x020E, (uint16_t)dgain, 2);
	if (sensor_hold) {
		(void)sensor_put(0x0104, 0x00, 1);
	}
	if (ok) {
		ae_lines = lines;
		ae_again = again;
		ae_dgain = dgain;
	}
	return ok;
}

/* the exposure in 1/256 of a line at 1x: lines x analog x digital */
static uint64_t
exposure_now(void)
{
	return (uint64_t)ae_lines * ae_again * ae_dgain / 32;
}

/* the exposure for an amount (lines x gain x 256): time first, then analog gain, then digital gain */
static void
exposure_split(uint64_t want, uint32_t *lines, uint32_t *again, uint32_t *dgain)
{
	uint32_t max_lines = MODE_LINES - MODE_MARGIN, l, a, d;
	uint64_t g;

	l = (uint32_t)(want / 256 > max_lines ? max_lines : want / 256);
	l = l < 2 ? 2 : l;
	g = want / l;                                   /* the gain left, 256 = 1x */
	a = (uint32_t)(g * 32 / 256);
	a = a < again_min ? again_min : (a > again_max ? again_max : a);
	d = (uint32_t)(g * 32 / a);
	d = d < 0x100 ? 0x100 : (d > dgain_max ? dgain_max : d);
	*lines = l;
	*again = a;
	*dgain = d;
}

/* one step of the meter's: true when the green is near the aim (or the exposure can go no further that way) */
static bool
ae_step(const struct meter *m, bool half)
{
	uint64_t now = exposure_now(), want;
	uint32_t g = m->mean[1] + 1, l, a, d;
	bool near = g * 100 >= AE_AIM * 85 && g * 100 <= AE_AIM * 118;

	if (m->clipped > 30 && g > AE_AIM / 2) {
		near = false;
		want = now / 2;                         /* highlights clipped: down, whatever the mean says */
	} else {
		want = now * AE_AIM / g;
	}
	if (near) {
		return true;
	}
	want = want > now * 8 ? now * 8 : (want < now / 8 ? now / 8 : want);
	if (half) {
		want = (want + now) / 2;
	}
	exposure_split(want, &l, &a, &d);
	if (l == ae_lines && a == ae_again && d == ae_dgain) {
		return true;                            /* at an end of the range */
	}
	(void)exposure_put(l, a, d);
	return false;
}

/* the gains' range as the sensor gives it (0x0084, 0x0086, 0x1086), sanity-checked */
static void
gains_read(void)
{
	uint32_t lo = sensor_get16(0x0084), hi = sensor_get16(0x0086), dhi = sensor_get16(0x1086);

	again_min = lo >= 0x20 && lo <= 0x40 ? lo : 0x20;
	again_max = hi > again_min && hi <= 0x400 ? hi : 0x200;
	dgain_max = dhi >= 0x100 && dhi <= 0x1000 ? dhi : 0x400;
	dgain_max = dgain_max > cam_dgain ? cam_dgain : dgain_max;
	say("exynos_camera: 5: the gains: analog %#x to %#x (0x0084, 0x0086: %#x, %#x), digital to %#x (0x1086: %#x, "
	    "capped at cam_s9_dgain %#x)\n", again_min, again_max, lo, hi, dgain_max, dhi, cam_dgain);
}

/* the mode's table, then the exposure; false if the sensor did not take them */
static bool
mode_load(void)
{
	uint32_t exp = cam_exp;

	exp = exp < 2 ? 2 : exp;
	exp = exp > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : exp;
	if (cam_rear) {
		/* the S5K2L3's tables (hakios.exynos_camera_rear.c), then the exposure as the front's: the same registers */
		if (!hakios_s9rear_mode()) {
			sensor_broken = true;
			return false;
		}
		gains_read();
		if (!exposure_put(exp, cam_gain, 0x100)) {
			return false;
		}
		say("exynos_camera: 5: read back: output %u x %u, frame %u lines of %u clocks, exposure %u, gain %#x, digital %#x "
		    "(a line here is %u ns)\n", sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340),
		    sensor_get16(0x0342), sensor_get16(0x0202), sensor_get16(0x0204), sensor_get16(0x020E), line_ns);
		return true;
	}
	say("exynos_camera: 5: the sensor's mode: setfile A's 1632 x 1224 at 30 frames a second, %u 16-bit writes; then "
	    "0x3092 = 0, exposure %u lines (0x0202), analog gain %#x (0x0204, 0x20 is 1x), digital 1x; auto-exposure %s\n",
	    (unsigned)MODE_ENTRIES, exp, cam_gain, cam_ae ? "on" : "off (cam_s9_ae=0)");
	delay_for_interval(3, NSEC_PER_MSEC);
	for (uint32_t i = 0; i < MODE_ENTRIES; i++) {
		if (!sensor_put(mode_1632x1224[i][0], mode_1632x1224[i][1], 2)) {
			return false;
		}
	}
	if (!sensor_put(0x3092, 0x0000, 2) || !sensor_put(0x6028, 0x2000, 2)) {
		return false;
	}
	gains_read();
	if (!exposure_put(exp, cam_gain, 0x100)) {
		return false;
	}
	say("exynos_camera: 5: read back: output %u x %u, frame %u lines of %u clocks, exposure %u, gain %#x, digital %#x\n",
	    sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340), sensor_get16(0x0342), sensor_get16(0x0202),
	    sensor_get16(0x0204), sensor_get16(0x020E));
	return true;
}

/* the link up and the ring given to the WDMA, then the sensor streaming; false if a step failed */
static bool
stream_start(void)
{
	uint8_t frames = 0xff;
	uint64_t until;

	phy_setup();
	say("exynos_camera: 5: %s reset and set up again; the ring filled; VC0's WDMA on, its eight frame pointers on "
	    "the ring's %u slots of %u bytes\n", csis_name, RING_SLOTS, SLOT_BYTES);
	if (!link_setup()) {
		return false;
	}
	dma_common();
	buffer_fill();
	ring_written = 0;
	ring_checks = 0;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~DMA_FRAMEPTR_MASK);
	for (uint32_t i = 0; i < 8; i++) {
		wr(wdma, DMA_ADDR(i), (uint32_t)(buffer_pa + (uint64_t)(i % RING_SLOTS) * SLOT_BYTES));
	}
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	dma_on = true;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) | DMA_ON | DMA_UPDT_PTR_EN);
	say("exynos_camera: 5: the link on (UPDATE_SHADOW, D-PHY, clock lane, no Q-channel, CSI_EN)\n");
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_UPDATE_SHADOW);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~CMN_PHY_SEL);
	wr(csis, CSIS_PHY_CMN_CTRL, rd(csis, CSIS_PHY_CMN_CTRL) | PHY_ENABLE_CLK);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~CMN_QCHANNEL_EN);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_CSI_EN);
	if (cam_rear) {
		say("exynos_camera: 5: STREAM ON: 0x0100 = 0x0103 (16 bits: mode_select 1, image_orientation 3)\n");
		streaming = true;
		if (!sensor_put(0x0100, 0x0103, 2)) {
			return false;
		}
	} else {
		say("exynos_camera: 5: STREAM ON: 0x0104 = 0, 8 ms, 0x6028 = 0x4000, 0x0100 = 1, 0x0216 = 0\n");
		if (!sensor_put(0x0104, 0x00, 1)) {
			return false;
		}
		delay_for_interval(8, NSEC_PER_MSEC);
		streaming = true;
		if (!sensor_put(0x6028, 0x4000, 2) || !sensor_put(0x0100, 0x01, 1) || !sensor_put(0x0216, 0x00, 1)) {
			return false;
		}
	}
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
		if (sensor_get(0x0005, &frames, 1) == 0 && frames != 0xff) {
			break;
		}
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	say("exynos_camera: 5: the sensor's frame count %#x (0xff: not streaming); PHY_STATUS %#x\n", frames,
	    rd(csis, CSIS_PHY_STATUS));
	return true;
}

/* the sensor stopped and seen to be (frame count 0xff), the WDMA's frame dropped, the link down, the WDMA idle */
static void
frames_halt(void)
{
	uint8_t frames = 0xff;
	uint64_t until;

	stream_stop();
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
		if (sensor_get(0x0005, &frames, 1) == 0 && frames == 0xff) {
			break;
		}
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	say("exynos_camera: 5: the sensor's frame count %#x after the stop\n", frames);
	dma_abort();
	dma_log("5");
	link_stop();
	if (!dma_quiet()) {
		say("exynos_camera: 5: the WDMA still reads active (ACT_CTRL %#x): no more DMA into the buffer this run\n",
		    rd(wdma, DMA_ACT_CTRL));
		buffer_busy = true;
	}
}

/*
 * The next frame end of VC0's WDMA, waited for (until `until'): the ring's slot it went to, or -1. Polled every
 * `poll_us' (0: 20 us spinning). The WDMA's active frame pointer (ACT_CTRL [4:2]) is read at the frame's end: a
 * frame start seen after it (the next frame's, its bit still set) means the pointer has moved on, and the frame done
 * is the one before. A frame start alone is taken as it comes. The first four frames after the ring was filled are
 * also checked against the fill (the last line of each slot): the slot that changed is the truth, and the pointer's
 * offset from it (slot_fix) is kept for the frames after.
 */
static uint32_t
slot_written(void)
{
	uint32_t mask = 0;

	for (uint32_t i = 0; i < RING_SLOTS; i++) {
		uint64_t w = *(const volatile uint64_t *)(buffer + (uint64_t)i * SLOT_BYTES + (uint64_t)FRAME_H * LINE_BYTES - 8);

		mask |= w != 0xA5A5A5A5A5A5A5A5ULL ? 1u << i : 0;
	}
	return mask;
}

static int
frame_wait(uint64_t until, uint32_t poll_us)
{
	while (mach_absolute_time() < until) {
		uint32_t src = rd(wdma, VCMN + VCMN_INT_SRC), ptr, src2, slot, fresh;

		if (src & DMA_ERROR) {
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_ERROR);
			dma_errors++;
		}
		if ((src & (DMA_FRM_START0 | DMA_FRM_END0)) == DMA_FRM_START0) {
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_START0);
			src = rd(wdma, VCMN + VCMN_INT_SRC);
		}
		if (src & DMA_FRM_END0) {
			ptr = (rd(wdma, DMA_ACT_CTRL) >> 2) & 7;
			src2 = rd(wdma, VCMN + VCMN_INT_SRC);
			if (src2 & DMA_FRM_START0) {
				ptr = (ptr + 7) & 7;
			}
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0 | (src2 & DMA_FRM_START0));
			slot = (ptr + slot_fix) % RING_SLOTS;
			if (ring_checks < RING_SLOTS) {
				fresh = slot_written() & ~ring_written;
				ring_written |= fresh;
				ring_checks++;
				if (fresh != 0 && (fresh & (fresh - 1)) == 0) {
					uint32_t truth = (uint32_t)__builtin_ctz(fresh);

					if (truth != slot) {
						slot_fix = (slot_fix + truth + RING_SLOTS - slot) % RING_SLOTS;
					}
					say("exynos_camera: the ring: frame end %u, frame pointer %u (INT_SRC %#x then %#x): slot %u by the "
					    "pointer, slot %u by the fill (the pointer's offset now %u)\n", ring_checks, ptr, src, src2, slot,
					    truth, slot_fix);
					slot = truth;
				} else {
					say("exynos_camera: the ring: frame end %u, frame pointer %u (INT_SRC %#x then %#x): slot %u; the "
					    "fill shows slots %#x new\n", ring_checks, ptr, src, src2, slot, fresh);
				}
			}
			return (int)slot;
		}
		if (poll_us == 0) {
			spin_us(20);
		} else {
			delay_for_interval(poll_us, NSEC_PER_USEC);
		}
	}
	return -1;
}

/*
 * One frame of the sensor's: the mode, the ring, streaming; the auto-exposure over up to cam_s9_ae_frames frames
 * (measured on every third one); the frame where the green is at the aim (or the last) is the one taken: the WDMA
 * off, streaming off, `frame' the ring's slot that holds it.
 */
static bool
sensor_frame(void)
{
	uint32_t ends = 0, last, stride, measure_at = 2, limit = cam_ae ? cam_ae_frames : 2;
	uint64_t until, start, per_frame;
	struct meter m = { { 0, 0, 0 }, 0, 0 };
	int slot = -1, taken = -1;

	frame_ends = 0;
	dma_errors = 0;
	if (mmu_translating()) {
		say("exynos_camera: 5: the SysMMU is on (MMU_CTRL %#x): no DMA\n", rd(mmu, MMU_CTRL));
		return false;
	}
	if (!buffer_get() || !mode_load() || !stream_start()) {
		return false;
	}
	start = mach_absolute_time();
	nanoseconds_to_absolutetime(200 * NSEC_PER_MSEC, &per_frame);
	until = start + per_frame * 3;          /* the first frame: the stream's start */
	while (ends < limit + 4) {
		slot = frame_wait(until, 0);
		if (slot < 0) {
			break;
		}
		ends++;
		until = mach_absolute_time() + per_frame;
		if (ends < measure_at) {
			continue;
		}
		meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);
		if (ends <= 6 || ends >= limit) {
			say("exynos_camera: 5: frame %u (slot %d, CSIS1 FRM_CNT_CH0 %u): green %u, red %u, blue %u of %u (aim %u), "
			    "%u per mille clipped; exposure %u lines, gain %#x, digital %#x\n", ends, slot,
			    rd(csis, CSIS_FRM_CNT_CH0), m.mean[1], m.mean[0], m.mean[2], 1023 - BLACK_LEVEL, AE_AIM, m.clipped,
			    ae_lines, ae_again, ae_dgain);
		}
		if (!cam_ae || ends >= limit || ae_step(&m, false)) {
			taken = slot;
			break;
		}
		measure_at = ends + 3;
	}
	dma_stop();
	frame_ends = ends;
	say("exynos_camera: 5: %u frame end(s) in %llu ms, %u with the WDMA's FIFO error; the frame taken: %u (slot %d), "
	    "exposure %u lines (%u us), gain %#x, digital %#x; the WDMA off; streaming off\n", ends,
	    absolutetime_ms(mach_absolute_time() - start), dma_errors, ends, taken, ae_lines,
	    (uint32_t)((uint64_t)ae_lines * line_ns / 1000), ae_again, ae_dgain);
	frames_halt();
	if (taken < 0) {
		taken = slot;
	}
	if (taken < 0) {
		say("exynos_camera: 5: no frame end\n");
		return false;
	}
	shot_slot = (uint32_t)taken;
	frame = buffer + (uint64_t)shot_slot * SLOT_BYTES;
	last = buffer_report("5");
	if (last == 0) {
		say("exynos_camera: 5: nothing reached the buffer\n");
		return false;
	}
	stride = last / FRAME_H;
	patch_mean(stride < LINE_BYTES ? LINE_BYTES : stride);
	return ends > 0;
}

/* ---- the run ---- */

/* camshot (cam_s9=6): the USB console's request, taken by the camera's thread (hakios_exynos_camera_shot) */
static volatile uint32_t shot_ready;    /* the thread waits for a request */
static volatile uint32_t shot_asked;    /* a request is there */
static volatile uint32_t shots_closed;  /* the run is ending: no more */
static volatile uint32_t stream_live;   /* cam_s9=7: the stream's thread owns the camera ... */
static volatile uint32_t stream_done;   /* ... and has put it all down again */
static uint32_t shot_n, shot_pattern, n_camshots;
static bool shots_enabled;              /* cam_s9=6 */

/* On the way back to the loader (a panic's too): everything this run switched on, off again, the DMA first. */
void
hakios_exynos_camera_quiesce(void)
{
	shots_closed = 1;
	if (stream_live && !stream_done) {
		/* the stream's thread puts the camera down itself when it sees the end (it polls every millisecond) */
		for (uint32_t i = 0; i < 20000 && !__atomic_load_n(&stream_done, __ATOMIC_ACQUIRE); i++) {
			spin_us(10);
		}
		if (stream_done) {
			return;
		}
	}
	if (!powered && !domain_mine && !phy_mine && !dma_on && !pattern_on && !top_gate_mine) {
		return;
	}
	leaving = true;
	say("exynos_camera: at the run's end: the WDMA and the pattern stopped, the front camera powered down\n");
	dma_stop();
	if (streaming && peric0 != 0) {
		stream_stop();
	}
	if (powered && peric0 != 0 && peric1 != 0) {
		power_down();
	}
	isp_down();
}

/* step 1's blocks: the pins, CMU_TOP, the two buses (once a run) */
static bool
map_blocks(void)
{
	if (peric0 != 0) {
		return true;
	}
	say("exynos_camera: 1: map the pins' GPIO blocks, CMU_TOP and the two buses (USI10 of PERIC1 for the S2MPB02, "
	    "USI08_I2C for the sensor)\n");
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
	peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
	cmu_top = ml_io_map(CMU_TOP_PA, 0x4000);
	if (peric0 == 0 || peric1 == 0 || cmu_top == 0 || !hakios_hsi2c_map(&pmic_bus, say) ||
	    !hakios_hsi2c_map(&sensor_bus, say)) {
		say("exynos_camera: 1: a block could not be mapped\n");
		peric0 = 0;
		return false;
	}
	if (cam_rear && !hakios_s9rear_map(peric0, peric1, cmu_top)) {
		say("exynos_camera: rear: 1: a block could not be mapped\n");
		peric0 = 0;
		return false;
	}
	if (cam_switch && !cam_rear && !hakios_s9rear_map(peric0, peric1, cmu_top)) {
		say("exynos_camera: switch: the rear camera's blocks could not be mapped: the front camera only in this run\n");
		camsw.rear_offered = false;
	}
	return true;
}

/* step 1's reads: the S2MPB02's ID and the four LDOs as found (what ldo_on() and ldo_off() go by) */
static bool
look_supplies(void)
{
	uint8_t id = 0;

	hakios_hsi2c_power(&pmic_bus);
	hakios_hsi2c_reset(&pmic_bus);
	if (pmic_get(PMIC_ID, &id) != 0) {
		say("exynos_camera: 1: the S2MPB02 does not answer at 0x%x (%x)\n", PMIC, pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: 1: S2MPB02 ID %#x\n", id);
	if (pmic_get(B2CTRL1, &b2ctrl1_found) != 0 || pmic_get(B2CTRL2, &b2ctrl2_found) != 0) {
		say("exynos_camera: 1: BUCK2's registers cannot be read (%x)\n", pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: 1: VDD_EXT_1P3_PB02 (BUCK2): B2CTRL1 %#x (%s), B2CTRL2 %#x (voltage code; Android's %#x, 1.3 V)\n",
	    b2ctrl1_found, (b2ctrl1_found & BUCK_ON) == BUCK_ON ? "on" : (b2ctrl1_found & BUCK_ON) ? "in another mode" : "off",
	    b2ctrl2_found, BUCK2_VSEL);
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (pmic_get(ldos[i].reg, &found[i]) != 0) {
			say("exynos_camera: 1: %s cannot be read (%x)\n", ldos[i].name, pmic_bus.last_error);
			return false;
		}
		say("exynos_camera: 1: %s: %#x (%s, voltage code %#x, Android's %#x)\n", ldos[i].name, found[i],
		    (found[i] & LDO_ON) ? "on" : "off", found[i] & LDO_VSEL, ldos[i].vsel);
	}
	if (cam_rear) {
		return rear_look_supplies();    /* (with cam_switch=1 the front camera's were read above: both are looked at) */
	}
	if (cam_switch && camsw.rear_offered && !rear_look_supplies()) {
		say("exynos_camera: switch: the rear camera's supplies could not be read: the front camera only in this run\n");
		camsw.rear_offered = false;
	}
	return true;
}

/* the sensor's bus as it stands: the HSI2C's registers, its USI and CMU_PERIC1 clocks, the pins, CIS_CLK1 */
static void
bus_look(const char *step)
{
	vm_offset_t r = sensor_bus.regs, c = sensor_bus.cmu;

	say("exynos_camera: %s: the sensor's HSI2C (0x108F0000): CTL %x FIFO_CTL %x INT_EN %x INT_STAT %x FIFO_STAT %x CONF %x "
	    "TIMEOUT %x TRANS_STATUS %x TIMING_FS1 %x FS2 %x FS3 %x USI_CON %x USI_OPT %x; %llu transfers, %llu errors, the "
	    "last %x (INT_STAT: 0x100 abort, 0x200 no ack, 0x400 no device, 0x800 time-out)\n", step, rd(r, 0x00),
	    rd(r, 0x04), rd(r, 0x20), rd(r, 0x24), rd(r, 0x30), rd(r, 0x40), rd(r, 0x48), rd(r, 0x50), rd(r, 0x60),
	    rd(r, 0x64), rd(r, 0x68), rd(r, 0xC4), rd(r, 0xC8), sensor_bus.transfers, sensor_bus.errors,
	    sensor_bus.last_error);
	say("exynos_camera: %s: its USI mode word (0x1081102C) %x (4: I2C); CMU_PERIC1: mux %x, divider %x, gates %x %x %x %x "
	    "(bit 21 on, 20 manual), Q-channel %x\n", step, *(volatile uint32_t *)sensor_bus.usi, rd(c, sensor_bus.mux),
	    rd(c, sensor_bus.div), rd(c, sensor_bus.gates[0]), rd(c, sensor_bus.gates[1]), rd(c, sensor_bus.gates[2]),
	    rd(c, sensor_bus.gates[3]), rd(c, sensor_bus.qch));
	say("exynos_camera: %s: pins (CON DAT PUD DRV): gpp5 (the bus, pins 2 and 3) %x %x %x %x; gpc1 (MCLK1, pin 5) %x %x %x "
	    "%x; gpg2 (the reset, pin 5) %x %x %x %x\n", step, rd(peric1 + GPP5, 0), rd(peric1 + GPP5, 4),
	    rd(peric1 + GPP5, 8), rd(peric1 + GPP5, 0xC), rd(peric1 + GPC1, 0), rd(peric1 + GPC1, 4), rd(peric1 + GPC1, 8),
	    rd(peric1 + GPC1, 0xC), rd(peric0 + GPG2, 0), rd(peric0 + GPG2, 4), rd(peric0 + GPG2, 8), rd(peric0 + GPG2, 0xC));
	say("exynos_camera: %s: CIS_CLK1 (CMU_TOP): mux %x (bit 0: 0 OSCCLK), divider %x ([4:0] + 1), gate %x (bit 21 on, 20 "
	    "manual), Q-channel %x: MCLK %s\n", step, rd(cmu_top, CIS1_MUX), rd(cmu_top, CIS1_DIV), rd(cmu_top, CIS1_GATE),
	    rd(cmu_top, CIS1_QCH), ((rd(cmu_top, CIS1_MUX) & 1) == 0 && (rd(cmu_top, CIS1_DIV) & 0x1f) == 0 &&
	    (rd(cmu_top, CIS1_GATE) & (GATE_MANUAL | GATE_ON)) == (GATE_MANUAL | GATE_ON)) ? "26 MHz, gated on" :
	    "NOT 26 MHz and on");
}

/*
 * The bus scanned, reads only: a one-byte read at each 7-bit address, the ones that acknowledge listed. Then only the
 * other addresses a 3H1 may sit at are asked for the model ID (two address bytes written, two read: never at 0x50-0x57,
 * where an EEPROM would take the second byte as data). true: the sensor found, sensor_addr set.
 */
static const uint8_t sensor_alternatives[] = { 0x10, 0x1A, 0x20, 0x2D, 0x36, 0x5A };

static bool
bus_scan(void)
{
	char list[3 * 112 + 1];
	uint8_t seen[0x78] = { 0 }, b, model[2];
	uint32_t n = 0, len = 0;

	for (uint8_t a = 0x08; a <= 0x77; a++) {
		if (hakios_hsi2c_message(&sensor_bus, a, true, &b, 1, true) == 0) {
			seen[a] = 1;
			n++;
			len += (uint32_t)snprintf(list + len, sizeof(list) - len, " %02x", a);
		}
	}
	say("exynos_camera: 2: the bus scanned (a one-byte read at 0x08-0x77, nothing written): %u address(es) answer%s\n",
	    n, n ? list : ": none (no device on the bus is powered, or the bus itself is wrong: the registers above)");
	for (uint32_t i = 0; i < sizeof(sensor_alternatives); i++) {
		uint8_t a = sensor_alternatives[i];

		if (!seen[a]) {
			continue;
		}
		sensor_addr = a;
		model[0] = model[1] = 0;
		if (sensor_get(0x0000, model, 2) == 0 && ((model[0] << 8) | model[1]) != 0 &&
		    ((model[0] << 8) | model[1]) != 0xffff) {
			say("exynos_camera: 2: at %#x: model ID %#06x: THE SENSOR IS AT %#x (not the device tree's 0x35); used for the "
			    "run\n", a, (model[0] << 8) | model[1], a);
			return true;
		}
		say("exynos_camera: 2: at %#x: no model ID (%02x %02x)\n", a, model[0], model[1]);
	}
	sensor_addr = sensor_addr_given;
	return false;
}

/* step 2: the front camera's power-up in Android's order, and its ID read; false (and powered down) if it does not answer */
static bool
sensor_up(void)
{
	uint8_t model[2] = { 0 }, revision = 0, frames = 0, mode = 0;
	uint32_t error;

	if (cam_rear) {
		return rear_sensor_up();
	}
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (ldos[i].switched && (found[i] & LDO_ON) && (found[i] & LDO_VSEL) != ldos[i].vsel) {
			say("exynos_camera: 2: %s is on at another voltage: someone else has it; nothing is written\n", ldos[i].name);
			return false;
		}
	}
	if ((b2ctrl1_found & BUCK_ON) != 0 && ((b2ctrl1_found & BUCK_ON) != BUCK_ON || b2ctrl2_found != BUCK2_VSEL)) {
		say("exynos_camera: 2: BUCK2 is on in another mode or at another voltage (%#x, %#x): someone else has it; "
		    "nothing is written\n", b2ctrl1_found, b2ctrl2_found);
		return false;
	}
	say("exynos_camera: 2: the front camera's power-up (Android's order for star: BUCK2, VDDAF, VDDA, VDDIO, VDDD)\n");
	powered = true;
	clock_on();
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	if (!buck2_on()) {
		power_down();
		return false;
	}
	spin_us(200);
	if (!ldo_on(VDDAF) || !ldo_on(VDDA) || !ldo_on(VDDIO) || !ldo_on(VDDD)) {
		power_down();
		return false;
	}
	spin_us(1000);
	hakios_hsi2c_power(&sensor_bus);        /* "on_i2c": the pins to function 3 (and the bus's clocks) */
	hakios_hsi2c_reset(&sensor_bus);
	spin_us(10);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, true);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPC1, MCLK_PIN, 2);
	delay_for_interval(9, NSEC_PER_MSEC);
	look_pins("2");

	error = sensor_get(0x0000, model, 2);
	if (error != 0) {
		say("exynos_camera: 2: the sensor does not answer at %#x (%x): 20 ms more, and again\n", sensor_addr, error);
		delay_for_interval(20, NSEC_PER_MSEC);
		error = sensor_get(0x0000, model, 2);
	}
	if (error != 0) {
		say("exynos_camera: 2: the sensor does not answer at %#x (%x)\n", sensor_addr, error);
		bus_look("2");
		if (!bus_scan()) {
			power_down();
			return false;
		}
		error = sensor_get(0x0000, model, 2);
		if (error != 0) {
			power_down();
			return false;
		}
	}
	(void)sensor_get(0x0002, &revision, 1);
	(void)sensor_get(0x0005, &frames, 1);
	(void)sensor_get(0x0100, &mode, 1);
	say("exynos_camera: 2: THE SENSOR ANSWERS: model ID %#06x, revision %#x, frame count %u, mode_select %#x "
	    "(0: standby)\n", (model[0] << 8) | model[1], revision, frames, mode);
	if (cam_af) {
		hakios_ak737x_up();     /* VDDAF came up with the sensor's supplies: the lens's chip and the EEPROM */
	}
	return true;
}

/* everything a run or a shot switched on, off again (the DMA first); the buffer is reused, never given back */
static void
all_down(void)
{
	dma_stop();
	stream_stop();
	if (powered) {
		power_down();
	}
	isp_down();
	if (buffer != 0 && (dma_on || pattern_on || !dma_quiet())) {
		say("exynos_camera: the WDMA was not seen to stop: no more DMA into %#llx this run\n", buffer_pa);
		buffer_busy = true;
	}
}

/*
 * ---- camshot: the frame taken as an RGB picture, for the USB console ----
 *
 * A bilinear demosaic of the whole frame, 1632 x 1224 (camshot N: every Nth pixel of it across and down): at a green
 * place the green as it is and the red and blue from the two neighbours on the line and the two above and below; at a
 * red (blue) place the green from its four neighbours and the blue (red) from its four diagonal ones. The pattern's
 * order is the sensor's GRBG (fimc-is-cis-3h1.c's cis->bayer_order, OTF_INPUT_ORDER_BAYER_GR_BG; cam_s9_bayer=0-3 for
 * RGGB, GRBG, GBRG, BGGR); the frame's edges mirrored. The black level, 64 of 1023, taken off; a grey-world white
 * balance from the meter's cells (red and blue to the green, each gain kept within 1/4x and 4x of the green's); the green brought to
 * the meter's aim if the exposure could not get it there (at most 4x more); a saturation of cam_s9_sat per cent about
 * the luminance (140 unless said: no colour matrix of the sensor's is in the GPL sources, whose setfile A is the
 * sensor's registers only; the ISP's tuning, setfile_3h1.bin, is a vendor binary and not read); then a gamma of about
 * 1/2.2 (a table of 4096). RAW10 as the WDMA writes it with PACK12 off: a pixel in 16 bits, little-endian, the value in
 * [9:0], 3264 bytes a line. The front camera's picture comes out as the sensor sees it (mirrored): no flip is made here.
 */
static const char *const bayer_name[4] = { "RGGB", "GRBG", "GBRG", "BGGR" };
static uint16_t rows[3][MAX_W];               /* three lines of the frame, the black level off */
static int32_t row_of[3] = { -1, -1, -1 };
static uint8_t raw_line[MAX_W * 2];            /* a line copied out of the uncached mapping */
static uint8_t out_row[MAX_W * 3];
static uint8_t gamma_lut[4096];
static uint32_t cam_sat = 140;

static const uint16_t *
row_get(int32_t y, uint32_t stride)
{
	uint32_t i;

	y = y < 0 ? 1 : (y >= FRAME_H ? FRAME_H - 2 : y);         /* mirrored: the same colours */
	i = (uint32_t)y % 3;
	if (row_of[i] != y) {
		memcpy(raw_line, (const void *)(frame + (uint64_t)y * stride), LINE_BYTES);
		for (uint32_t x = 0; x < FRAME_W; x++) {
			uint32_t v = ((uint32_t)raw_line[2 * x] | ((uint32_t)raw_line[2 * x + 1] << 8)) & 0x3ff;

			rows[i][x] = (uint16_t)(v > BLACK_LEVEL ? v - BLACK_LEVEL : 0);
		}
		row_of[i] = y;
	}
	return rows[i];
}

static uint32_t
isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ULL << 62;

	while (bit > v) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)r;
}

static uint32_t
icbrt(uint64_t v)
{
	uint32_t lo = 0, hi = 2097151;

	while (lo < hi) {
		uint32_t mid = (lo + hi + 1) / 2;

		if ((uint64_t)mid * mid * mid <= v) {
			lo = mid;
		} else {
			hi = mid - 1;
		}
	}
	return lo;
}

/* the gamma: about t^(1/2.2) as 0.73 sqrt(t) + 0.27 cbrt(t), with sRGB's straight foot (12.92 t) near black */
static void
gamma_make(void)
{
	for (uint32_t i = 0; i < 4096; i++) {
		uint32_t s = isqrt((uint64_t)i * (1u << 20) / 4095), c = icbrt((uint64_t)i * (1u << 30) / 4095);
		uint32_t y = (73 * s + 27 * c) * 255 / (100 * 1024), foot = i * 1292 * 255 / (4095 * 100);

		y = foot < y ? foot : y;
		gamma_lut[i] = (uint8_t)(y > 255 ? 255 : y);
	}
}

/* the picture into RGB_OFF of MEM_PA's mapping, from `frame'; its width and height back */
static bool
picture(uint32_t n, uint32_t *wp, uint32_t *hp)
{
	const uint8_t *place = bayer_place[cam_bayer & 3];
	uint32_t stride = cam_stride, w = FRAME_W / n, h = FRAME_H / n, k[3];
	uint8_t *out = (uint8_t *)(buffer + RGB_OFF);
	struct meter m;
	uint64_t t0 = mach_absolute_time(), t1;

	if (stride == 0) {
		stride = LINE_BYTES;    /* the WDMA's RAW10 with PACK12 off: two bytes a pixel, 3264 a line */
	}
	if (stride < LINE_BYTES || (uint64_t)stride * FRAME_H > SLOT_BYTES) {
		say("usb: camshot failed: a stride of %u bytes does not hold %u pixels of RAW10 in 16 bits\n", stride, FRAME_W);
		return false;
	}
	if (frame_last != 0 && frame_last < (uint64_t)stride * (FRAME_H - 1)) {
		say("exynos_camera: camshot: the DMA wrote %u bytes, %u lines' worth at %u a line: the rest of the picture is "
		    "the buffer's fill (0xA5)\n", frame_last, frame_last / stride, stride);
	}
	if ((uint64_t)RGB_OFF + (uint64_t)w * h * 3 > MEM_BYTES) {
		say("usb: camshot failed: a picture of %u x %u does not fit the camera's memory after the ring and the still (%u "
		    "bytes left): ask for a larger N (camshot 2)\n", w, h, MEM_BYTES - RGB_OFF);
		return false;
	}
	gamma_make();
	meter(frame, &m);
	/*
	 * gains in 1/256: the green to the aim (1x to 4x more), red and blue to the green's mean, each kept within 1/4x
	 * and 4x of the green's (a warm lamp's red is well above the green in the raw frame: its gain goes below 1x)
	 */
	k[1] = AE_AIM * 256 / (m.mean[1] + 1);
	k[1] = k[1] < 256 ? 256 : (k[1] > 1024 ? 1024 : k[1]);
	for (uint32_t c = 0; c < 3; c += 2) {
		uint32_t g = (m.mean[1] + 1) * 256 / (m.mean[c] + 1);

		g = g < 64 ? 64 : (g > 1024 ? 1024 : g);
		k[c] = g * k[1] / 256;
	}
	row_of[0] = row_of[1] = row_of[2] = -1;
	for (uint32_t oy = 0; oy < h; oy++) {
		int32_t y = (int32_t)(oy * n);
		const uint16_t *up = row_get(y - 1, stride), *mid = row_get(y, stride), *dn = row_get(y + 1, stride);
		const uint8_t *pl = place + (y & 1) * 2, *pv = place + ((y + 1) & 1) * 2;
		uint8_t *o = out_row;

		for (uint32_t ox = 0; ox < w; ox++) {
			uint32_t x = ox * n, xl = x ? x - 1 : 1, xr = x + 1 < FRAME_W ? x + 1 : FRAME_W - 2, c = pl[x & 1];
			int32_t v[3], yl;

			if (c == 1) {
				v[1] = mid[x];
				v[pl[(x + 1) & 1]] = (mid[xl] + mid[xr]) / 2;
				v[pv[x & 1]] = (up[x] + dn[x]) / 2;
			} else {
				v[c] = mid[x];
				v[1] = (mid[xl] + mid[xr] + up[x] + dn[x]) / 4;
				v[2 - c] = (up[xl] + up[xr] + dn[xl] + dn[xr]) / 4;
			}
			for (uint32_t i = 0; i < 3; i++) {
				v[i] = (int32_t)(((uint32_t)v[i] * k[i]) >> 8);
			}
			yl = (77 * v[0] + 150 * v[1] + 29 * v[2]) >> 8;
			for (uint32_t i = 0; i < 3; i++) {
				int32_t s = yl + (v[i] - yl) * (int32_t)cam_sat / 100;

				s = s < 0 ? 0 : s * 4;
				*o++ = gamma_lut[s > 4095 ? 4095 : s];
			}
		}
		memcpy(out + (size_t)oy * w * 3, out_row, w * 3);
	}
	t1 = mach_absolute_time();
	say("exynos_camera: camshot: RAW10 %s at a stride of %u (%u bytes written); the meter's means less the black level "
	    "R %u G %u B %u of %u (aim %u, %u per mille clipped); gains R %u.%02u G %u.%02u B %u.%02u; saturation %u %%; "
	    "%u x %u RGB (N = %u: every Nth pixel of the demosaic), made in %llu ms\n", bayer_name[cam_bayer & 3], stride,
	    frame_last, m.mean[0], m.mean[1], m.mean[2], 1023 - BLACK_LEVEL, AE_AIM, m.clipped, k[0] / 256,
	    k[0] % 256 * 100 / 256, k[1] / 256, k[1] % 256 * 100 / 256, k[2] / 256, k[2] % 256 * 100 / 256, cam_sat, w, h,
	    n, absolutetime_ms(t1 - t0));
	*wp = w;
	*hp = h;
	return true;
}

extern int hakios_usb_picture(uintptr_t rgb, uint32_t width, uint32_t height, const char *what);   /* hakios.dwc3.c */

static void
shot_failed(const char *why)
{
	if (snap.taken) {
		say("usb: camshot failed: %s; CSIS1 INT_SRC0 %#x INT_SRC1 %#x FRM_CNT_CH0 %u PHY_STATUS %#x; WDMA CTRL %#x "
		    "ACT_CTRL %#x FCNTSEQ_STAT %#x INT_SRC %#x ERR_CODE %#x; %u frame end(s), %u bytes written\n", why, snap.src0,
		    snap.src1, snap.frm, snap.phy, snap.ctrl, snap.act, snap.fcnt, snap.isrc, snap.err, frame_ends, frame_last);
	} else {
		say("usb: camshot failed: %s (no CSIS1/WDMA status: the shot stopped before its DMA; the lines above say "
		    "where)\n", why);
	}
}

/* the picture made from `frame' and handed to the USB link */
static void
shot_send(uint32_t n, bool pattern)
{
	uint32_t w = 0, h = 0;

	if (!picture(n, &w, &h)) {
		return;
	}
	if (hakios_usb_picture(buffer + RGB_OFF, w, h, pattern ? "the test pattern" : cam_name) != 0) {
		say("usb: camshot failed: the USB link is not up, or is sending another picture\n");
	}
}

/* one camshot: steps 2 to 5 again (or 3 and 4: the test pattern), everything off again, the picture to the USB link */
static void
shot_run(uint32_t n, bool pattern)
{
	const char *why = NULL;
	bool got;

	n_camshots++;
	snap.taken = false;
	frame_last = 0;
	frame_ends = 0;
	sensor_broken = false;
	say("exynos_camera: camshot %u: %s, then the debayered frame (N = %u) to the USB console\n", n_camshots,
	    pattern ? "one frame of CSIS1's test pattern (steps 3 and 4 again)" : "one frame of the sensor's (steps 2 to 5 "
	    "again)", n);
	if (pattern) {
		got = isp_up() && pattern_frame();
		why = got ? NULL : "no frame of the test pattern";
	} else if (!sensor_up()) {
		got = false;
		why = "the sensor did not come up (its supplies or its ID: the lines above)";
	} else if (!isp_up()) {
		got = false;
		why = "the ISPPRE domain or its blocks (step 3)";
	} else {
		if (mmu_translating()) {
			got = false;
			why = "the SysMMU is on";
		} else {
			phy_on();
			got = sensor_frame() && frame_last != 0;
			why = got ? NULL : (frame_last == 0 ? "no byte of the frame reached the buffer" : "no frame end");
		}
	}
	if (!snap.taken) {
		snap_take();
	}
	all_down();
	if (!got) {
		shot_failed(why);
		return;
	}
	if (cam_af && !pattern) {
		hakios_ak737x_shot(frame, cam_stride >= LINE_BYTES ? cam_stride : LINE_BYTES, FRAME_W, FRAME_H);
	}
	shot_send(n, pattern);
}

const char *hakios_exynos_camera_shot(uint32_t n, int pattern);

/* asked by the USB console's "camshot [N] [tp]" (hakios.dwc3.c), from its thread call: never waits. NULL: taken */
const char *
hakios_exynos_camera_shot(uint32_t n, int pattern)
{
	uint32_t ready = 1;

	if (shots_closed) {
		return "the run is ending";
	}
	if (n == 0 || n > 16) {
		return "N is a number from 1 to 16 (camshot 1: the whole frame, 1632 x 1224; 2: every second pixel, 816 x 612)";
	}
	if (!shots_enabled) {
		return "not in this run: boot-arg cam_s9=6 (and a kernel with the S9's camera driver)";
	}
	if (!__atomic_compare_exchange_n(&shot_ready, &ready, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return "the camera is busy: the boot's camera run (steps 1 to 5) or the last camshot is not finished, or a step "
		       "failed for good (the log says)";
	}
	shot_n = n;
	shot_pattern = pattern ? 1 : 0;
	__atomic_store_n(&shot_asked, 1, __ATOMIC_RELEASE);
	return NULL;
}

/* cam_s9=6: after the boot's run, the thread stays for the console's camshots (one at a time) */
/*
 * ---- cam_s9=7: the stream, and /dev/hakios-camera ----
 *
 * The sensor streams for the rest of the run into the ring (four slots, the WDMA's frame pointers in turn); each
 * frame end is taken by the camera's thread, which polls the WDMA every millisecond (no interrupt is wired), gives
 * the frame its number (CSIS1's frame counter: frames the thread was too busy to see are counted as lost, not
 * renumbered), meters every third frame and steps the exposure half-way to the aim (cam_s9_ae=0: as asked). Every
 * ten seconds the log says the frame rate and how many were lost. camshot copies the newest frame out of the ring to
 * the still (the ring has three frames' grace, 100 ms, for the copy) and makes the picture from there.
 *
 * /dev/hakios-camera, as the POCO's driver makes it (bsd/sys/hakios.camera.h, the same structure, so that
 * libhakios.media's capture device and camera_test read either): read() waits (a second at the most) for the newest
 * frame not read yet and gives a struct hakios_camera_frame, then the frame as MIPI RAW10 (four pixels in five bytes,
 * 2040 a line: packed here from the WDMA's 16 bits a pixel, line by line, and turned half a turn), GBRG, black level
 * 64; a buffer of the header's size learns the size. write(): HAKIOS_CAMERA_EXPOSURE (a lines, b analog gain; the auto-exposure off while
 * they come, back on two seconds after the last, or at once with a = 0), HAKIOS_CAMERA_SENSOR (one camera in the run: taken, and the frames carry the
 * number asked for, so that a capture device that asks for its back camera gets these frames; with cam_switch=1 the other
 * camera: THE SWITCH, above, and the frames carry the number of the camera that took them), HAKIOS_CAMERA_FOCUS
 * (taken, nothing done, and the frames say HAKIOS_CAMERA_NO_FOCUS; with cam_af=4 the lens's driver, hakios.ak737x.c,
 * takes it and the frames carry the lens's position). EIO once the stream has failed.
 */
#define RAW10_LINE              (FRAME_W * 5 / 4)       /* 2040 */
#define LINE_NS                 line_ns                 /* 26283: 10608 clocks of 403.6 MHz (the front's) */
#define STREAM_IDLE_MS          2000                    /* a stream goes down this long after the last read */

static LCK_GRP_DECLARE(s9cam_grp, "hakios-exynos-camera");
static LCK_MTX_DECLARE(s9cam_lock, &s9cam_grp);       /* the ring's frames' numbers and the commands */
static LCK_MTX_DECLARE(s9read_lock, &s9cam_grp);      /* a reader's copy (the line buffers): never the thread's */
static struct {
	uint64_t sequence, time;
	uint32_t lines, again, dgain;
	uint32_t sensor;                /* the camera that took it (cam_switch=1: the frames' header says this one) */
} slot_info[RING_SLOTS];
static uint64_t stream_newest;          /* the newest frame's number (0: none yet) */
static int32_t stream_newest_slot = -1;
static uint64_t stream_given;           /* the newest frame read */
static bool stream_running, stream_failed;
static uint32_t asked_sensor = 2;       /* the frames' "sensor": 2, the front camera, unless asked for another */
static uint32_t manual_lines, manual_again;
static bool manual, manual_pending;
static uint64_t manual_until;            /* the reader's exposure holds until then: two seconds after its last */
static uint32_t stream_readers;
static uint64_t read_wc, read_pack, read_out, read_n;     /* where a read()'s time goes (selfread says) */
static uint32_t stream_overtaken;       /* reads refused: the WDMA came round to the frame's slot before it was read out */
static uint32_t cam_always;             /* cam_s9_always */
static volatile bool cam_open;          /* /dev/hakios-camera is open */
static uint64_t last_read;              /* the time of the last read's start or wake (a reader waiting is a reader) */
static uint8_t pack_line[MAX_W * 2], packed[MAX_W * 5 / 4];
static uint64_t switch_asked_at;        /* cam_switch=1: when the change of camera under way was asked */
static uint32_t switch_step, switch_ms; /* the switch's last step said (THE SWITCH, above), the last one's time in ms */

/* the switch: the other camera asked for (write()'s HAKIOS_CAMERA_SENSOR, the console's sysctl); s9cam_lock held */
static void
switch_ask(uint32_t which, const char *who)
{
	enum camsw_answer answer = camsw_ask(&camsw, which);

	if (answer == CAMSW_ASKED) {
		stream_newest_slot = -1;        /* the ring's frames are the other camera's: none of them is given from now on */
		switch_asked_at = mach_absolute_time();
		switch_step = 1;
		say("exynos_camera: switch: 1: %s asks for %s (sensor %u)%s; changes asked %u\n", who, camsw_name(which), which,
		    stream_running ? ": no more frames of the stream that runs are given, it ends at its next frame" :
		    ": the next stream is its", camsw.asks);
	} else if (answer == CAMSW_REFUSED && camsw.refused <= 4) {
		say("exynos_camera: switch: %s asks for sensor %u: %s; the frames of %s go on\n", who, which,
		    which == CAMSW_REAR ? "the rear camera is not offered in this run (the lines at the start)" :
		    "no such camera on this phone", camsw_name(camsw.asked));
	}
}

/*
 * kern.hakios.camera_switch: the switch's counters, and `sensor' (write 1 or 2: the console's HAKIOS_CAMERA_SENSOR, as a
 * reader's; read: the camera asked for). Only with cam_switch=1 and once /dev/hakios-camera is there.
 */
SYSCTL_DECL(_kern_hakios);
SYSCTL_NODE(_kern_hakios, OID_AUTO, camera_switch, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the Galaxy S9's two cameras in one run (hakios.exynos_camera.c, cam_switch=1)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, asked, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.asks, 0, "changes of camera asked");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, done, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.done, 0, "changes that gave their first frame");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, failed, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.failed, 0, "changes whose camera did not come up: both cameras off, readers given EIO");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, superseded, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.superseded, 0, "changes whose stream ended before its first frame (another change, or no reader)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, refused, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.refused, 0, "asks for a camera this run does not have");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, dropped, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.dropped, 0, "frames copied out by a reader and not given: a change was asked meanwhile");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, step, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &switch_step, 0, "the last step of a change said in the log (1 asked ... 8 done)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, ms, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &switch_ms, 0, "the last change's time from the ask to the other camera's first frame, in ms");

static int
camera_switch_sensor_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int value = (int)camsw.asked, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (!cam_switch || !stream_live) {
		return ENODEV;
	}
	lck_mtx_lock(&s9cam_lock);
	switch_ask((uint32_t)value, "the console (kern.hakios.camera_switch.sensor)");
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}
SYSCTL_PROC(_kern_hakios_camera_switch, OID_AUTO, sensor, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, 0, 0,
    camera_switch_sensor_sysctl, "I", "write 1 (the rear camera) or 2 (the front): as a reader's HAKIOS_CAMERA_SENSOR; read: the camera asked for");

static int
s9dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	if (shots_closed) {
		return EIO;
	}
	lck_mtx_lock(&s9cam_lock);
	stream_failed = false;  /* (a stream that failed is tried again by the next open) */
	cam_open = true;
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}

static int
s9dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	cam_open = false;       /* (the last close: the stream's thread sees it within a frame) */
	return 0;
}

static int
s9dev_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_camera_frame f;
	uint64_t since = mach_absolute_time(), up, running, generation;
	uint32_t w, h, line_bytes, raw10_line;
	vm_offset_t slot_off;
	uint32_t xform;
	int32_t slot;
	int error = 0;

	nanoseconds_to_absolutetime(NSEC_PER_SEC, &running);
	nanoseconds_to_absolutetime(5 * NSEC_PER_SEC, &up);     /* (the camera's power-up, mode and first frames) */
	lck_mtx_lock(&s9cam_lock);
	__atomic_store_n(&last_read, since, __ATOMIC_RELEASE);
	if (!stream_running) {
		wakeup(&last_read);
	}
	while (!stream_failed && (stream_newest_slot < 0 || stream_newest <= stream_given)) {
		struct timespec ts = { 0, 100 * NSEC_PER_MSEC };

		if (mach_absolute_time() - since > (stream_running ? running : up)) {
			lck_mtx_unlock(&s9cam_lock);
			return EAGAIN;
		}
		error = msleep(&stream_newest, &s9cam_lock, PZERO | PCATCH, "hakios-camera", &ts);
		if (error != 0 && error != EWOULDBLOCK) {
			lck_mtx_unlock(&s9cam_lock);
			return error;
		}
		__atomic_store_n(&last_read, mach_absolute_time(), __ATOMIC_RELEASE);
	}
	if (stream_failed) {
		lck_mtx_unlock(&s9cam_lock);
		return EIO;
	}
	slot = stream_newest_slot;
	stream_given = stream_newest;
	/*
	 * The frame's geometry as it is now, for the copy below (outside the lock): it changes only between two streams, when
	 * no reader holds a slot (stream_session()'s end), and with cam_switch=1 a change asked while this one copies makes the
	 * read EAGAIN (camsw_reader_ok() below)
	 */
	w = FRAME_W;
	h = FRAME_H;
	xform = frame_xform;
	line_bytes = LINE_BYTES;
	raw10_line = RAW10_LINE;
	slot_off = (vm_offset_t)((uint64_t)slot * SLOT_BYTES);
	generation = camsw.generation;
	bzero(&f, sizeof(f));
	memcpy(f.magic, HAKIOS_CAMERA_MAGIC, 8);
	f.header_bytes = sizeof(f);
	f.width = FRAME_W;
	f.height = FRAME_H;
	f.stride = RAW10_LINE;
	f.format = 1;
	f.bayer = (cam_bayer & 3) ^ (xform & 3);        /* (reversed below: half a turn, 3, reverses the pattern's order) */
	f.black = BLACK_LEVEL;
	f.sequence = slot_info[slot].sequence;
	f.time = slot_info[slot].time;
	f.exposure_lines = slot_info[slot].lines;
	f.line_ns = LINE_NS;
	f.gain = slot_info[slot].again * slot_info[slot].dgain / 0x100;
	f.gain_unity = 0x20;
	f.gain_max = again_max;
	f.frame_lines = MODE_LINES;
	f.frame_lines_min = MODE_LINES;
	f.frame_lines_max = MODE_LINES;
	f.margin = MODE_MARGIN;
	f.sensor = cam_switch ? slot_info[slot].sensor : asked_sensor;
	f.focus = cam_af ? hakios_ak737x_focus() : HAKIOS_CAMERA_NO_FOCUS;
	stream_readers++;
	lck_mtx_unlock(&s9cam_lock);

	error = uiomove((caddr_t)&f, (int)MIN((user_ssize_t)sizeof(f), uio_resid(uio)), uio);
	/*
	 * the frame, packed a line at a time (one reader at a time: the line buffers are shared), turned half a turn: the
	 * S9's front sensor sits a half turn from the iPhone's, and the Camera app showed its frames upside down
	 */
	lck_mtx_lock(&s9read_lock);
	if (buffer_cached != 0 && uio_resid(uio) > 0) {
		vm_offset_t start = buffer_cached + slot_off;

		for (vm_offset_t line = start; line < start + (uint64_t)h * line_bytes; line += 64) {
			__asm__ volatile ("dc ivac, %0" : : "r" (line) : "memory");
		}
		__asm__ volatile ("dsb sy" : : : "memory");
	}
	for (uint32_t y = 0; error == 0 && y < h && uio_resid(uio) > 0; y++) {
		uint64_t t0 = mach_absolute_time(), t1, t2;

		memcpy(pack_line, (const void *)((buffer_cached ? buffer_cached : buffer) + slot_off +
		    (uint64_t)(xform & 2 ? h - 1 - y : y) * line_bytes), line_bytes);
		t1 = mach_absolute_time();
		for (uint32_t x = 0, o = 0; x < w; x += 4, o += 5) {
			uint32_t v[4];

			for (uint32_t k = 0; k < 4; k++) {
				uint32_t p = xform & 1 ? w - 1 - (x + k) : x + k;

				v[k] = ((uint32_t)pack_line[2 * p] | ((uint32_t)pack_line[2 * p + 1] << 8)) & 0x3ff;
				packed[o + k] = (uint8_t)(v[k] >> 2);
			}
			packed[o + 4] = (uint8_t)((v[0] & 3) | ((v[1] & 3) << 2) | ((v[2] & 3) << 4) | ((v[3] & 3) << 6));
		}
		t2 = mach_absolute_time();
		error = uiomove((caddr_t)packed, (int)MIN((user_ssize_t)raw10_line, uio_resid(uio)), uio);
		read_wc += t1 - t0;
		read_pack += t2 - t1;
		read_out += mach_absolute_time() - t2;
	}
	read_n++;
	lck_mtx_unlock(&s9read_lock);
	lck_mtx_lock(&s9cam_lock);
	stream_readers--;
	/*
	 * The ring is four frames long: the WDMA starts on this frame's slot again when the third frame after it has ended,
	 * and it writes a frame faster than a reader packs one. If it has finished the slot (the fourth frame after ours has
	 * ended, or the third did a whole frame's time ago), it passed the reader on the way down and the lines below that
	 * point are the newer frame's: the read is refused (EAGAIN: read again), never given as a frame.
	 */
	if (error == 0 && stream_running) {
		uint64_t frame_time;

		nanoseconds_to_absolutetime((uint64_t)MODE_LINES * LINE_NS * 15 / 16, &frame_time);
		if (stream_newest >= f.sequence + RING_SLOTS || (stream_newest == f.sequence + RING_SLOTS - 1 &&
		    stream_newest_slot >= 0 && mach_absolute_time() - slot_info[stream_newest_slot].time > frame_time)) {
			stream_overtaken++;
			error = EAGAIN;
		}
	}
	if (error == 0 && cam_switch && !camsw_reader_ok(&camsw, generation)) {
		error = EAGAIN;         /* the other camera was asked for while this frame was copied out: not given */
	}
	lck_mtx_unlock(&s9cam_lock);
	wakeup(&stream_readers);
	return error;
}

static int
s9dev_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_camera_command c;

	if (uio_resid(uio) < (user_ssize_t)sizeof(c) || uiomove((caddr_t)&c, sizeof(c), uio) != 0) {
		return EINVAL;
	}
	lck_mtx_lock(&s9cam_lock);
	switch (c.command) {
	case HAKIOS_CAMERA_EXPOSURE:
		nanoseconds_to_absolutetime(2 * NSEC_PER_SEC, &manual_until);
		manual_until += mach_absolute_time();
		manual = c.a != 0;
		manual_lines = c.a;
		manual_again = c.b;
		manual_pending = manual;
		break;
	case HAKIOS_CAMERA_SENSOR:
		if (cam_switch) {
			switch_ask(c.a, "the reader");  /* (the stream's thread does the change: THE SWITCH, above) */
		} else if (c.a <= 3) {
			asked_sensor = c.a;     /* one camera in the run: its frames carry the number asked for */
		}
		break;
	case HAKIOS_CAMERA_FOCUS:
		if (cam_af) {
			hakios_ak737x_ask(c.a, c.b, c.c, c.d);
		}
		break;
	case HAKIOS_CAMERA_KEEP:
		break;
	default:
		lck_mtx_unlock(&s9cam_lock);
		return EINVAL;
	}
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-camera is opened only by root and by the capture
 * stack's host: mediaserverd on iOS 16.5 (libhakios.media.dylib), cameracaptured on iOS 27 (tools/ios27/camera, cam.dylib)
 */
static const char *const s9dev_open_programs[] = { "/usr/sbin/mediaserverd", "/usr/libexec/cameracaptured", NULL };

static int
s9dev_open_strict(dev_t dev, int flags, int type, struct proc *p)
{
	if (hakios_dev_open_check("/dev/hakios-camera", s9dev_open_programs) != 0) {
		return EPERM;
	}
	return s9dev_open(dev, flags, type, p);
}

static const struct cdevsw s9dev_cdevsw = {
	.d_open = s9dev_open_strict, .d_close = s9dev_close, .d_read = s9dev_read, .d_write = s9dev_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
s9dev_make(void)
{
	int major = cdevsw_add(-1, &s9dev_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-camera") == NULL) {
		say("exynos_camera: 7: /dev/hakios-camera could not be made (%d)\n", major);
		return;
	}
	say("exynos_camera: 7: /dev/hakios-camera made (major %d): the frames as the POCO's driver gives them\n", major);
}

/*
 * ---- cam_s9_selfread=N: the device read from inside the kernel, as a program would read it ----
 *
 * /dev/hakios-camera opened by its path and read through VFS (vnode_open, vn_rdwr into kernel memory, vnode_close):
 * the same open(), read() and close() of this file as a process's. For a kernel whose user space has no reader yet.
 */
static int selfread_ask;        /* frames asked for (the boot-arg's, then the sysctl's) */
static uint32_t selfread_focus, selfread_x = 512, selfread_y = 512, selfread_switch;
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, camera_selfread, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &selfread_ask, 0, "set to N in a run with cam_s9_selfread=: N frames of /dev/hakios-camera read from inside the kernel (hakios.exynos_camera.c)");

static void
selfread_command(vnode_t vp, vfs_context_t ctx, uint32_t command, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	struct hakios_camera_command cmd = { .command = command, .bytes = 0, .a = a, .b = b, .c = c, .d = d };
	int resid = 0, error;

	error = vn_rdwr(UIO_WRITE, vp, (caddr_t)&cmd, (int)sizeof(cmd), 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
	    vfs_context_proc(ctx));
	say("exynos_camera: selfread: %s written to the device (a %#x, b %u, c %u, d %u): %s (%d)\n",
	    command == HAKIOS_CAMERA_SENSOR ? "HAKIOS_CAMERA_SENSOR" : "HAKIOS_CAMERA_FOCUS", a, b, c, d,
	    error == 0 ? "taken" : "refused", error);
}

/* the size a frame of this sensor has (cam_switch=1's check of every header): 0 for no camera of this phone */
static bool
selfread_size_ok(const struct hakios_camera_frame *f)
{
	uint32_t w = f->sensor == CAMSW_REAR ? 2016 : f->sensor == CAMSW_FRONT ? 1632 : 0;
	uint32_t h = f->sensor == CAMSW_REAR ? 1512 : 1224;

	return w != 0 && f->width == w && f->height == h && f->stride == w * 5 / 4;
}

static void
selfread_run(uint32_t frames)
{
	/* (with cam_switch=1 room for the larger camera's frame, the rear one's: either may come) */
	const int bytes = (int)(sizeof(struct hakios_camera_frame) + (cam_switch ? (size_t)2016 * 5 / 4 * 1512 :
	    (size_t)RAW10_LINE * FRAME_H));
	uint32_t expect = 0, wrong = 0, switches = 0, first_of_new = 0;
	uint64_t switch_at = 0;
	vfs_context_t ctx = vfs_context_kernel();
	struct hakios_camera_frame *f;
	uint64_t start, first = 0, last = 0, gaps = 0, ms;
	uint32_t got = 0, again = 0, bad = 0, overtaken0 = stream_overtaken, overtaken = stream_overtaken;
	uint64_t wc0 = read_wc, pack0 = read_pack, out0 = read_out, n0 = read_n, reads;
	vnode_t vp = NULLVP;
	uint8_t *data;
	int error;

	data = kalloc_data((vm_size_t)bytes, Z_WAITOK);
	if (data == NULL) {
		say("exynos_camera: selfread: no memory for a frame (%d bytes)\n", bytes);
		return;
	}
	error = vnode_open(HAKIOS_CAMERA_DEVICE, FREAD | FWRITE, 0, 0, &vp, ctx);
	if (error != 0) {
		say("exynos_camera: selfread: %s cannot be opened (%d)\n", HAKIOS_CAMERA_DEVICE, error);
		kfree_data(data, (vm_size_t)bytes);
		return;
	}
	say("exynos_camera: selfread: %s opened from inside the kernel; %u frames to read, %d bytes each (the header, then "
	    "%u x %u MIPI RAW10)\n", HAKIOS_CAMERA_DEVICE, frames, bytes, FRAME_W, FRAME_H);
	f = (struct hakios_camera_frame *)(void *)data;
	start = mach_absolute_time();
	while (got < frames && again < (switch_at != 0 ? 8u : 4u) && !shots_closed) {
		int resid = bytes;

		error = vn_rdwr(UIO_READ, vp, (caddr_t)data, bytes, 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
		    vfs_context_proc(ctx));
		if (error == EAGAIN && stream_overtaken != overtaken) {
			overtaken = stream_overtaken;   /* (a frame the WDMA overtook: not a frame, read again) */
			continue;
		}
		if (error == EAGAIN) {
			again++;                /* (no frame in the read's own wait: the camera coming up) */
			continue;
		}
		if (error != 0) {
			say("exynos_camera: selfread: read failed (%d) after %u frames\n", error, got);
			break;
		}
		again = 0;
		if (cam_switch) {
			/* a frame is the camera asked for, of that camera's size, and as long as its header says */
			bool size_ok = selfread_size_ok(f) && resid == bytes - (int)(sizeof(*f) + (size_t)f->stride * f->height);

			bad += memcmp(f->magic, HAKIOS_CAMERA_MAGIC, 8) != 0 || !size_ok;
			if (expect == 0) {
				expect = f->sensor;
			} else if (f->sensor != expect) {
				if (wrong++ < 8) {
					say("exynos_camera: selfread: WRONG: frame %u (sequence %llu) is sensor %u's (%u x %u) after sensor %u "
					    "was asked for\n", got + 1, f->sequence, f->sensor, f->width, f->height, expect);
				}
			} else if (switch_at != 0) {
				say("exynos_camera: selfread: the first frame of sensor %u (%u x %u, sequence %llu) %llu ms after the ask\n",
				    f->sensor, f->width, f->height, f->sequence, absolutetime_ms(mach_absolute_time() - switch_at));
				switch_at = 0;
				first_of_new++;
			}
		} else {
			bad += memcmp(f->magic, HAKIOS_CAMERA_MAGIC, 8) != 0 || f->width != FRAME_W || f->height != FRAME_H ||
			    resid != 0;
		}
		if (got == 0) {
			first = f->sequence;
		} else {
			gaps += f->sequence > last ? f->sequence - last - 1 : 0;
		}
		last = f->sequence;
		got++;
		if (selfread_focus && got == 150) {
			selfread_command(vp, ctx, HAKIOS_CAMERA_FOCUS, 600, 0, 0, 0);
		} else if (selfread_focus && got == 200) {
			selfread_command(vp, ctx, HAKIOS_CAMERA_FOCUS, HAKIOS_CAMERA_NO_FOCUS, 1, selfread_x, selfread_y);
		}
		if (cam_switch && selfread_switch != 0 && got % selfread_switch == 0 && got < frames && expect != 0) {
			/* the Camera app's button: the other camera */
			expect = expect == CAMSW_REAR ? CAMSW_FRONT : CAMSW_REAR;
			switches++;
			switch_at = mach_absolute_time();
			selfread_command(vp, ctx, HAKIOS_CAMERA_SENSOR, expect, ~0u, 0, 0);
		}
		if (got == 1 || got % 30 == 0 || got == frames || (selfread_focus && got >= 150 && got < 290 && got % 10 == 0)) {
			uint32_t sum = 0;

			for (int i = (int)sizeof(*f); i < bytes; i += 4099) {
				sum += data[i];
			}
			say("exynos_camera: selfread: frame %u: sequence %llu, %d bytes, %u x %u, exposure %u lines, gain %u, focus %d, "
			    "a sum over its bytes %u; %llu ms since the open\n", got, f->sequence, bytes - resid, f->width, f->height,
			    f->exposure_lines, f->gain, (int)f->focus, sum, absolutetime_ms(mach_absolute_time() - start));
		}
	}
	ms = absolutetime_ms(mach_absolute_time() - start);
	say("exynos_camera: selfread: %u FRAMES READ THROUGH %s in %llu ms (%llu.%llu a second, the camera's power-up "
	    "counted), sequence %llu to %llu, %llu of the stream's not read in between, %u with a bad header or short, %u "
	    "reads refused because the WDMA overtook them\n", got,
	    HAKIOS_CAMERA_DEVICE, ms, ms ? (uint64_t)got * 1000 / ms : 0, ms ? (uint64_t)got * 10000 / ms % 10 : 0, first, last,
	    gaps, bad, overtaken - overtaken0);
	if (cam_switch) {
		say("exynos_camera: selfread: the switch: %u change(s) asked, %u gave the other camera's frames, %u frame(s) WRONG "
		    "(another camera's after the ask); the driver's counters: %u asked, %u done, %u failed, %u frames dropped\n",
		    switches, first_of_new, wrong, camsw.asks, camsw.done, camsw.failed, camsw.dropped);
	}
	reads = read_n - n0;
	if (reads != 0) {
		say("exynos_camera: selfread: where a read's time went, a frame, over %llu reads: %llu ms copying the lines out of "
		    "the frame's %s mapping (%u bytes a frame), %llu ms packing them to RAW10, %llu ms handing %u bytes to "
		    "the reader; no conversion besides\n", reads, absolutetime_ms(read_wc - wc0) / reads,
		    buffer_cached ? "cached" : "uncached", FRAME_W * 2 * FRAME_H,
		    absolutetime_ms(read_pack - pack0) / reads, absolutetime_ms(read_out - out0) / reads, RAW10_LINE * FRAME_H);
	}
	(void)vnode_close(vp, FREAD | FWRITE, ctx);
	kfree_data(data, (vm_size_t)bytes);
}

static void
selfread_thread(void *arg, __unused wait_result_t result)
{
	delay_for_interval(30, NSEC_PER_SEC);           /* the boot's rush over, /dev there */
	__atomic_store_n(&selfread_ask, (int)(uintptr_t)arg, __ATOMIC_RELEASE);
	while (!shots_closed) {
		int n = __atomic_exchange_n(&selfread_ask, 0, __ATOMIC_ACQ_REL);

		if (n > 0) {
			selfread_run(n > 3000 ? 3000 : (uint32_t)n);
		} else {
			delay_for_interval(250, NSEC_PER_MSEC);
		}
	}
	thread_terminate(current_thread());
}

/* a stream is wanted: always (cam_s9_always), for a camshot, or by a reader that has read lately */
static bool
stream_wanted(void)
{
	uint64_t idle;

	nanoseconds_to_absolutetime(STREAM_IDLE_MS * NSEC_PER_MSEC, &idle);
	return __atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) || (!stream_failed && (cam_always ||
	       (cam_open && mach_absolute_time() - __atomic_load_n(&last_read, __ATOMIC_ACQUIRE) < idle)));
}

/* one stream: the camera up, the frames coming until nobody wants them, everything down again; false if it failed */
static bool
stream_session(void)
{
	uint64_t start, until, wait, log_at, ten, frm_base, frm_last = 0, frm_now;
	uint64_t log_frames = 0, seen = 0, lost = 0, next_meter = 4;
	uint32_t timeouts = 0;
	struct meter m = { { 0, 0, 0 }, 0, 0 };
	static uint64_t numbered;       /* the frames of the earlier streams: the numbers go on */
	bool ok = false, ae_near = false, lens_holds, changing = false, change = false;
	int slot;

	if (cam_switch) {
		/* the camera asked for: nothing is powered and no reader holds a slot (the end of the last stream, below) */
		lck_mtx_lock(&s9cam_lock);
		change = camsw_session_begin(&camsw);
		if (change) {
			side_set(camsw.now == CAMSW_REAR);
			switch_step = 5;
			say("exynos_camera: switch: 5: %s's way in: %s, %u lanes, %u x %u (%llu ms since the ask)\n", cam_name,
			    csis_name, cam_lanes, FRAME_W, FRAME_H, absolutetime_ms(mach_absolute_time() - switch_asked_at));
		}
		lck_mtx_unlock(&s9cam_lock);
	}
	say("exynos_camera: 7: THE STREAM: %s up, %u x %u RAW10 at 30 frames a second into the ring (%u slots of %u bytes at "
	    "%#llx), the auto-exposure %s\n", cam_name, FRAME_W, FRAME_H, RING_SLOTS, SLOT_BYTES, MEM_PA, cam_ae ? "on" : "off");
	dma_errors = 0;
	if (change) {
		switch_step = 6;
		say("exynos_camera: switch: 6: %s's power-up, its ID, the ISPPRE domain, %s's D-PHY\n", cam_name, csis_name);
	}
	if (!sensor_up() || !isp_up() || mmu_translating()) {
		goto down;
	}
	phy_on();
	if (change) {
		switch_step = 7;
		say("exynos_camera: switch: 7: %s's mode, the link and the ring\n", cam_name);
	}
	if (!buffer_get() || !mode_load() || !stream_start()) {
		goto down;
	}
	frm_base = rd(csis, CSIS_FRM_CNT_CH0);
	start = log_at = mach_absolute_time();
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &wait);
	nanoseconds_to_absolutetime(10 * NSEC_PER_SEC, &ten);
	log_at += ten;
	lck_mtx_lock(&s9cam_lock);
	stream_running = true;
	lck_mtx_unlock(&s9cam_lock);
	while (!shots_closed && stream_wanted()) {
		if (cam_switch && __atomic_load_n(&camsw.asked, __ATOMIC_ACQUIRE) != camsw.now) {
			changing = true;        /* the other camera: this stream ends (no frame of it given since the ask) */
			break;
		}
		until = mach_absolute_time() + wait;
		slot = frame_wait(until, 1000);
		if (slot < 0) {
			say("exynos_camera: 7: no frame end in 300 ms (CSIS1 INT_SRC0 %#x, FRM_CNT_CH0 %u; WDMA ACT_CTRL %#x)\n",
			    rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_FRM_CNT_CH0), rd(wdma, DMA_ACT_CTRL));
			if (++timeouts >= 5) {
				break;
			}
			continue;
		}
		timeouts = 0;
		frm_now = (uint32_t)(rd(csis, CSIS_FRM_CNT_CH0) - (uint32_t)frm_base);
		frm_now = frm_now <= frm_last ? frm_last + 1 : frm_now;
		lost += frm_now - frm_last - 1;
		frm_last = frm_now;
		seen++;
		lck_mtx_lock(&s9cam_lock);
		if (cam_switch && !camsw_publish_ok(&camsw)) {
			lck_mtx_unlock(&s9cam_lock);
			changing = true;        /* asked while the frame came: not put in the ring */
			break;
		}
		if (cam_switch && camsw_published(&camsw)) {
			switch_ms = (uint32_t)absolutetime_ms(mach_absolute_time() - switch_asked_at);
			switch_step = 8;
			say("exynos_camera: switch: 8: %s'S FIRST FRAME (%u x %u, frame %llu) %u ms after the ask: the change is done "
			    "(%u done, %u failed)\n", camsw.now == CAMSW_REAR ? "THE REAR CAMERA" : "THE FRONT CAMERA", FRAME_W, FRAME_H,
			    numbered + frm_now, switch_ms, camsw.done, camsw.failed);
		}
		slot_info[slot].sensor = camsw.now;
		slot_info[slot].sequence = numbered + frm_now;
		slot_info[slot].time = mach_absolute_time();
		slot_info[slot].lines = ae_lines;
		slot_info[slot].again = ae_again;
		slot_info[slot].dgain = ae_dgain;
		stream_newest = numbered + frm_now;
		stream_newest_slot = slot;
		if (manual_pending) {
			uint32_t l = manual_lines, a = manual_again;

			manual_pending = false;
			lck_mtx_unlock(&s9cam_lock);
			l = l < 2 ? 2 : (l > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : l);
			a = a < again_min ? again_min : (a > again_max ? again_max : a);
			(void)exposure_put(l, a, 0x100);
		} else {
			lck_mtx_unlock(&s9cam_lock);
		}
		wakeup(&stream_newest);
		if (manual && mach_absolute_time() > manual_until) {
			manual = false;         /* the reader that asked has gone quiet: the kernel's own exposure again */
			say("exynos_camera: 7: no exposure asked for two seconds: the auto-exposure again\n");
		}
		/* the lens's turn (cam_af): while it searches, the exposure is left as it is */
		lens_holds = cam_af && hakios_ak737x_frame(buffer + (uint64_t)slot * SLOT_BYTES, LINE_BYTES, FRAME_W, FRAME_H,
		    frm_now, ae_near);
		if (cam_rear) {
			hakios_s9rear_poll(frm_now);    /* the OIS's and the aperture's sysctls */
		}
		if (cam_ae && !manual && !lens_holds && frm_now >= next_meter) {
			meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);
			ae_near = ae_step(&m, true);
			next_meter = frm_now + (ae_near ? 6 : 3);
		}
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) && (seen >= cam_ae_frames || !cam_ae) &&
		    (!cam_af || seen >= cam_ae_frames + 240 || !hakios_ak737x_searching())) {
			/* camshot: the newest frame out of the ring (the auto-exposure has had its frames, and with cam_af the lens
			 * its search, eight seconds at the most), then the picture */
			memcpy((void *)(buffer + STILL_OFF), (const void *)(buffer + (uint64_t)slot * SLOT_BYTES), SLOT_BYTES);
			frame = buffer + STILL_OFF;
			frame_last = FRAME_H * LINE_BYTES;
			if (cam_af) {
				hakios_ak737x_shot(frame, LINE_BYTES, FRAME_W, FRAME_H);
			}
			say("exynos_camera: camshot %u: frame %llu of the stream (slot %d; exposure %u lines, gain %#x, digital "
			    "%#x)\n", ++n_camshots, frm_now, slot, ae_lines, ae_again, ae_dgain);
			shot_send(shot_n, false);
			__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
		}
		if (mach_absolute_time() >= log_at) {
			uint64_t ms = absolutetime_ms(mach_absolute_time() - start), frames = frm_now - log_frames;

			meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);

			say("exynos_camera: 7: the stream: frame %llu after %llu ms, %llu.%02llu frames a second over the last ten "
			    "seconds; %llu seen, %llu lost (the thread busy), %u with the WDMA's FIFO error; exposure %u lines, gain "
			    "%#x, digital %#x%s; green %u (aim %u)\n", frm_now, ms, frames / 10, frames * 10 % 100, seen, lost,
			    dma_errors, ae_lines, ae_again, ae_dgain, manual ? " (asked)" : "", m.mean[1], AE_AIM);
			log_frames = frm_now;
			log_at += ten;
		}
	}
	ok = timeouts < 5;
	numbered += frm_last;
	if (changing) {
		switch_step = 2;
		say("exynos_camera: switch: 2: %s's stream stops: no more frames into the ring, the sensor stopped, the WDMA's "
		    "frame aborted, %s down\n", cam_name, csis_name);
	}
	dma_stop();
	frames_halt();
	say("exynos_camera: 7: the stream ends (%s): %llu frames, %llu seen, %llu lost, %u FIFO errors\n",
	    changing ? "the other camera is asked for" : ok ? "nobody reads" : "no frames", frm_last, seen, lost, dma_errors);
down:
	if (cam_af) {
		hakios_ak737x_closed();
	}
	if (changing) {
		switch_step = 3;
		say("exynos_camera: switch: 3: %s powered down in its own order, then %s's D-PHY and the ISPPRE domain\n",
		    cam_name, csis_name);
	}
	all_down();
	lck_mtx_lock(&s9cam_lock);
	stream_running = false;
	stream_newest_slot = -1;        /* (the ring's frames are old by the next stream) */
	while (stream_readers != 0) {
		struct timespec ts = { 0, 10 * NSEC_PER_MSEC };

		(void)msleep(&stream_readers, &s9cam_lock, PZERO, "hakios-camera", &ts);
	}
	if (cam_switch) {
		if (changing) {
			switch_step = 4;
			say("exynos_camera: switch: 4: %s is off and no reader holds a frame of it (%s: %s, %s)\n", cam_name,
			    powered ? "NOT POWERED DOWN" : "powered down", domain_up ? "the ISPPRE domain left on (found on, or the "
			    "lines above)" : "the ISPPRE domain off",
			    broken ? "a supply's write did not read back: no more writing in this run" : "every write read back");
		}
		if (camsw_session_end(&camsw, ok)) {
			say("exynos_camera: switch: FAILED at step %u (%s): everything is down again, BOTH cameras are off; readers get "
			    "EIO until the next open (%u failed of %u asked)\n", switch_step, cam_name, camsw.failed, camsw.asks);
		}
	}
	lck_mtx_unlock(&s9cam_lock);
	return ok;
}

/* the thread's wait for a stream to be wanted: a read wakes it, a camshot (or the run's end) is seen within 50 ms */
static void
stream_wait(void)
{
	lck_mtx_lock(&s9cam_lock);
	while (!shots_closed && !stream_wanted()) {
		struct timespec ts = { 0, 50 * NSEC_PER_MSEC };

		(void)msleep(&last_read, &s9cam_lock, PZERO, "hakios-camera-idle", &ts);
	}
	lck_mtx_unlock(&s9cam_lock);
}

/* the streams, one after another as they are wanted, until the run ends; readers get EIO from one that failed */
static void
stream_loop(void)
{
	for (stream_wait(); !shots_closed; stream_wait()) {
		if (stream_session()) {
			continue;
		}
		lck_mtx_lock(&s9cam_lock);
		stream_failed = true;
		lck_mtx_unlock(&s9cam_lock);
		wakeup(&stream_newest);
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE)) {
			shot_failed("the stream did not come up (the lines above)");
			__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
		}
	}
	lck_mtx_lock(&s9cam_lock);
	stream_failed = true;
	lck_mtx_unlock(&s9cam_lock);
	wakeup(&stream_newest);
	__atomic_store_n(&stream_done, 1, __ATOMIC_RELEASE);
}

static void
shot_loop(void)
{
	if (broken) {
		say("exynos_camera: camshot: not taken in this run (a write to the S2MPB02 did not read back)\n");
		return;
	}
	say("exynos_camera: 6: CAMSHOT READY: the USB console's \"camshot [N]\" (tools/usb-shot.py --cam) powers the front "
	    "camera up, takes one frame and powers it down again; \"camshot N tp\": CSIS1's test pattern instead\n");
	__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
	while (!shots_closed) {
		if (!__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE)) {
			delay_for_interval(20, NSEC_PER_MSEC);
			continue;
		}
		if (broken || buffer_busy) {
			say("usb: camshot failed: %s\n", broken ? "a write to the S2MPB02 did not read back earlier in this run" :
			    "the WDMA was not seen to stop earlier in this run");
		} else {
			shot_run(shot_n, shot_pattern != 0);
		}
		__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
		__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
	}
}

static void
camera_thread(void *arg, __unused wait_result_t result)
{
	uint32_t steps = (uint32_t)(uintptr_t)arg, shots = steps >= 6, stream = steps >= 7;
	bool kept = false;

	steps = steps > 5 ? 5 : steps;
	if (!map_blocks()) {
		goto out;
	}
	if (stream) {
		look_pins("1");
		if (look_supplies()) {
			s9dev_make();
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
			say("exynos_camera: 7: the camera is powered when /dev/hakios-camera is read or a camshot is asked for%s\n",
			    cam_always ? " (cam_s9_always=1: from now to the run's end)" : "");
			stream_live = 1;
			stream_loop();
			stream_live = 0;
		}
		goto out;
	}
	look_pins("1");
	say("exynos_camera: 1: CIS_CLK1: mux %x, divider %x, gate %x, Q-channel %x\n", rd(cmu_top, CIS1_MUX),
	    rd(cmu_top, CIS1_DIV), rd(cmu_top, CIS1_GATE), rd(cmu_top, CIS1_QCH));
	if (!look_supplies()) {
		goto out;
	}
	if (steps < 2) {
		goto out;
	}

	if (!sensor_up()) {
		goto down;
	}
	kept = steps >= 5;
	if (kept) {
		say("exynos_camera: 2: the sensor stays powered for step 5\n");
	} else {
		power_down();
	}
	if (steps < 3) {
		goto out;
	}

	if (!isp_up() || steps < 4) {
		goto down;
	}
	if (!pattern_frame() || steps < 5 || !kept) {
		goto down;
	}
	if (sensor_frame()) {
		say("exynos_camera: 5: A FRAME OF THE SENSOR'S IS IN MEMORY (the patch's mean tells a picture from black)\n");
	}
down:
	all_down();
out:
	if (shots) {
		shot_loop();
	}
	thread_terminate(current_thread());
}

/*
 * The rear camera's way in (cam_rear=1), in place of the front's: CSIS0 (fimc_is_sensor@16230000), its D-PHY (the slave
 * half of the M4S4 "top" PHY at 0x16160000, whose master half is the display's DSI: its isolation word, PMU 0x70C, is
 * found bypassed while the panel runs and is then left alone; its reset is bit 0 of SYSREG_ISPPRE's 0x500), VC0's WDMA at
 * 0x162B0000 (its DMA common at +0x400), whose input mux, SYSREG_ISPPRE's ISPPRE_SC_CON2 (0x40C), is set to 1, the CSIS
 * itself (the test pattern did not reach this WDMA with the 0 the boot leaves there). The S5K2L3's mode: 2016 x 1512 RAW10 at 30 frames a second on four lanes at
 * 1352 Mb/s (module-2l3's mode 14, "2016x1512_30fps_mode2": no phase-detection channel), CSI_MODE_VC_ONLY, the settle
 * 66 (fimc-is-hw-settle-10nm-lpp.h at 1350). Its frame is 0x9F00 lines of 0x338 clocks of 1011.1 MHz: a line is 815 ns,
 * the margin 0x30 lines (SENSOR_2L3_COARSE_INTEGRATION_TIME_MAX_MARGIN). A frame is 2016 x 1512 x 2 = 6096384 bytes as
 * the WDMA writes it: the ring's four slots and the still take 30.5 MB of the camera's 32, so camshot's picture is at
 * most 1008 x 756 (N from 2). The sensor has no grouped parameter hold in Android's driver (USE_GROUP_PARAM_HOLD 0).
 * read() gives the frame as the sensor does: which way up iOS wants it is not known yet.
 */
static void
rear_side(void)
{
	static const uint32_t format[4] = { HW_FORMAT_RAW10, HW_FORMAT_UNKNOWN, HW_FORMAT_UNKNOWN, HW_FORMAT_UNKNOWN };
	static const uint32_t vc[4] = { 0, 0, 2, 3 };

	csis_pa = 0x16230000UL;
	phy_pa = 0x16160000UL;
	phy_bytes = 0x4000;
	wdma_pa = 0x162B0000UL;
	iso_off = 0x070C;
	dphy_reset_bit = 1u << 0;
	dphy_base = 0x1400;
	dphy_bias = true;
	dma_mux_off = 0x040C;
	cam_lanes = 4;
	cam_settle = 66;
	cam_interleave = 2;
	for (uint32_t ch = 0; ch < 4; ch++) {
		ch_format[ch] = format[ch];
		ch_vc[ch] = vc[ch];
	}
	frame_w = 2016;
	frame_h = 1512;
	slot_bytes = 0x5D1000;
	mode_lines = 0x9F00;
	mode_margin = 0x30;
	line_ns = 815;
	sensor_hold = false;
	/*
	 * Turned half a turn as well: with 0x0101 = 3 (mirrored and flipped, as Android has it) the rear picture reaches iOS's
	 * preview upside down, as the front one did before it was turned (the owner, phone 1, 28 November 2026: "camera looks
	 * good, still upside down"). cam_s9_rear_turn=0 gives the frames as the sensor sends them.
	 */
	frame_xform = cam_rear_xform <= 3 ? cam_rear_xform : (cam_rear_turn != 0 ? 3 : 0);
	csis_name = "CSIS0";
	cam_name = "the rear camera";
	asked_sensor = 1;
	cam_exp = 12000;
	/*
	 * CLKCMU_ISPPRE_BUS undivided, 466 MHz, Android's own: the sensor sends its lines at 4 x 1352 Mb/s, 540 million
	 * pixels a second, and the CSIS takes two a clock. At the front camera's 233 MHz CSIS0 overflowed and the WDMA's
	 * FIFO filled in every frame (the phone, 12 November); at 466 MHz there was not one error. cam_s9_ispdiv says other
	 */
	cam_ispdiv = 0;
}

/*
 * The switch: the front camera's way in, as the declarations above have it before rear_side() (the S5K3H1 on CSIS1:
 * its D-PHY M0S4S2, VC0's WDMA at 0x162C0000 with the input mux the boot leaves, two lanes at 719 Mb/s, 1632 x 1224)
 */
static void
front_side(void)
{
	static const uint32_t format[4] = { HW_FORMAT_RAW10, HW_FORMAT_UNKNOWN, HW_FORMAT_EMBEDDED, HW_FORMAT_UNKNOWN };
	static const uint32_t vc[4] = { 0, 1, 0, 3 };

	csis_pa = EXYNOS_CSIS1_PA;
	phy_pa = EXYNOS_CSIS1_PHY_PA;
	phy_bytes = 0x3000;
	wdma_pa = EXYNOS_CSIS1_WDMA_PA;
	iso_off = EXYNOS_CAM_PMU_DPHY_ISO_CSIS1;
	dphy_reset_bit = 1u << 2;
	dphy_base = 0;
	dphy_bias = false;
	dma_mux_off = 0;
	cam_lanes = 2;
	cam_settle = 36;
	cam_interleave = 3;
	for (uint32_t ch = 0; ch < 4; ch++) {
		ch_format[ch] = format[ch];
		ch_vc[ch] = vc[ch];
	}
	frame_w = 1632;
	frame_h = 1224;
	slot_bytes = 4u << 20;
	mode_lines = 0x04F2;
	mode_margin = 4;
	line_ns = 26283;
	sensor_hold = true;
	frame_xform = cam_front_xform & 3;
	csis_name = "CSIS1";
	cam_name = "the front camera";
}

/*
 * The switch: what is each camera's and is kept across a change (index 1 the rear camera): its first exposure, the ISPPRE
 * bus's divider, its sensor's bus and address (the front's may be the scan's), its blocks once mapped
 */
static uint32_t side_exp[2] = { 1000, 12000 }, side_ispdiv[2] = { 1, 0 };
static struct hakios_hsi2c *side_bus[2];
static uint8_t side_addr[2], side_addr_given[2];
static vm_offset_t side_csis[2], side_dphy[2], side_wdma[2];

/* the switch's step 5: the other camera's numbers in. Only between two streams: nothing powered, no reader holding a slot */
static void
side_set(bool rear)
{
	uint32_t from = cam_rear ? 1 : 0, to = rear ? 1 : 0;

	side_addr[from] = sensor_addr;
	side_addr_given[from] = sensor_addr_given;
	side_csis[from] = csis;
	side_dphy[from] = dphy;
	side_wdma[from] = wdma;
	if (rear) {
		rear_side();
	} else {
		front_side();
	}
	cam_exp = side_exp[to];
	cam_ispdiv = side_ispdiv[to];
	sbus = side_bus[to];
	sensor_addr = side_addr[to];
	sensor_addr_given = side_addr_given[to];
	csis = side_csis[to];           /* (0 the first time: isp_up() maps it) */
	dphy = side_dphy[to];
	wdma = side_wdma[to];
	cam_rear = to;
	hakios_ak737x_side(rear);       /* the lens of that camera (cam_af): both are asleep between two streams */
}

void
hakios_exynos_camera_init(void)
{
	uint32_t steps = 0, ipclk = 400;
	thread_t thread;

	if (!PE_parse_boot_argn("cam_s9", &steps, sizeof(steps)) || steps == 0) {
		return;
	}
	if (pe_arm_get_soc_base_phys() != EXYNOS_SOC_BASE_PA) {
		return;                 /* not the Exynos 9810 */
	}
	PE_parse_boot_argn("cam_s9_ipclk", &ipclk, sizeof(ipclk));
	if (ipclk < 26 || ipclk > 400) {
		ipclk = 400;
	}
	pmic_bus.ipclk_mhz = sensor_bus.ipclk_mhz = ipclk;
	/* the switch only with the stream (cam_s9=7): the change is a stream's end and the next one's start */
	if (!PE_parse_boot_argn("cam_switch", &cam_switch, sizeof(cam_switch)) || steps < 7) {
		cam_switch = 0;
	}
	cam_switch = cam_switch != 0;
	PE_parse_boot_argn("cam_s9_rear_turn", &cam_rear_turn, sizeof(cam_rear_turn));      /* before rear_side() reads it */
	PE_parse_boot_argn("cam_s9_rear_xform", &cam_rear_xform, sizeof(cam_rear_xform));
	PE_parse_boot_argn("cam_s9_front_xform", &cam_front_xform, sizeof(cam_front_xform));
	frame_xform = cam_front_xform & 3;      /* the front camera's, until rear_side() says the rear's */
	cam_rear = hakios_s9rear_setup(ipclk, say, cam_switch);
	if (cam_rear) {
		sbus = hakios_s9rear_bus(&sensor_addr);
		sensor_addr_given = sensor_addr;
		rear_side();
	}
	if (cam_rear && !cam_switch) {
		hakios_ak737x_rear(hakios_s9rear_lens_bus());   /* the rear lens's motor: the same driver on the rear's bus */
	}
	cam_af = hakios_ak737x_setup(ipclk, say);
	if (cam_switch) {
		hakios_ak737x_two(hakios_s9rear_lens_bus(), cam_rear != 0);    /* both lenses, the run's camera's first */
	}
	PE_parse_boot_argn("cam_s9_exp", &cam_exp, sizeof(cam_exp));
	PE_parse_boot_argn("cam_s9_gain", &cam_gain, sizeof(cam_gain));
	if (cam_gain < 0x20 || cam_gain > 0x200) {
		cam_gain = 0x40;
	}
	PE_parse_boot_argn("cam_s9_pack12", &cam_pack12, sizeof(cam_pack12));
	PE_parse_boot_argn("cam_s9_bayer", &cam_bayer, sizeof(cam_bayer));
	PE_parse_boot_argn("cam_s9_stride", &cam_stride, sizeof(cam_stride));
	PE_parse_boot_argn("cam_s9_ispdiv", &cam_ispdiv, sizeof(cam_ispdiv));
	if (cam_ispdiv > 15) {
		cam_ispdiv = 1;
	}
	PE_parse_boot_argn("cam_s9_probe", &cam_probe, sizeof(cam_probe));
	PE_parse_boot_argn("cam_s9_mmu_probe", &cam_mmu_probe, sizeof(cam_mmu_probe));
	{
		uint32_t addr = 0;

		if (PE_parse_boot_argn("cam_s9_addr", &addr, sizeof(addr)) && addr >= 0x08 && addr <= 0x77 &&
		    (addr < 0x50 || addr > 0x57)) {
			sensor_addr = sensor_addr_given = (uint8_t)addr;
		}
	}
	PE_parse_boot_argn("cam_s9_always", &cam_always, sizeof(cam_always));
	PE_parse_boot_argn("cam_s9_cached", &cam_cached, sizeof(cam_cached));
	PE_parse_boot_argn("cam_s9_ae", &cam_ae, sizeof(cam_ae));
	PE_parse_boot_argn("cam_s9_ae_frames", &cam_ae_frames, sizeof(cam_ae_frames));
	if (cam_ae_frames < 2 || cam_ae_frames > 30) {
		cam_ae_frames = 15;
	}
	PE_parse_boot_argn("cam_s9_sat", &cam_sat, sizeof(cam_sat));
	if (cam_sat > 300) {
		cam_sat = 140;
	}
	PE_parse_boot_argn("cam_s9_dgain", &cam_dgain, sizeof(cam_dgain));
	if (cam_dgain < 0x100 || cam_dgain > 0x1000) {
		cam_dgain = 0x400;
	}
	if (steps > 7) {
		steps = 7;
	}
	if (cam_switch) {
		/*
		 * The run's camera keeps what its boot-args gave it (cam_s9_exp, cam_s9_ispdiv, cam_s9_addr: as without the switch);
		 * the other one starts from its own defaults (side_exp, side_ispdiv) and its own address (0x35, or cam_rear_addr)
		 */
		uint32_t b = cam_rear ? 1 : 0;
		uint8_t rear_addr = 0;

		side_exp[b] = cam_exp;
		side_ispdiv[b] = cam_ispdiv;
		side_bus[0] = &sensor_bus;
		side_bus[1] = hakios_s9rear_bus(&rear_addr);
		side_addr[0] = side_addr_given[0] = SENSOR;
		side_addr[1] = side_addr_given[1] = rear_addr;
		side_addr[b] = sensor_addr;
		side_addr_given[b] = sensor_addr_given;
		camsw_init(&camsw, cam_rear != 0, true);
		say("exynos_camera: cam_switch=1: both cameras in this run, %s first; HAKIOS_CAMERA_SENSOR (1 the rear, 2 the front) "
		    "or kern.hakios.camera_switch.sensor changes the camera of the stream (NOT RUN ON A PHONE YET)\n",
		    camsw_name(camsw.now));
	}
	shots_enabled = steps >= 6;
	if (kernel_thread_start(camera_thread, (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	{
		uint32_t frames = 0;

		PE_parse_boot_argn("cam_s9_selfread_focus", &selfread_focus, sizeof(selfread_focus));
		PE_parse_boot_argn("cam_s9_selfread_x", &selfread_x, sizeof(selfread_x));
		PE_parse_boot_argn("cam_s9_selfread_y", &selfread_y, sizeof(selfread_y));
		PE_parse_boot_argn("cam_s9_selfread_switch", &selfread_switch, sizeof(selfread_switch));
		if (selfread_switch != 0 && (selfread_switch < 30 || selfread_switch > 3000)) {
			selfread_switch = 150;
		}
		if (steps >= 7 && PE_parse_boot_argn("cam_s9_selfread", &frames, sizeof(frames)) && frames != 0 &&
		    kernel_thread_start(selfread_thread, (void *)(uintptr_t)frames, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
