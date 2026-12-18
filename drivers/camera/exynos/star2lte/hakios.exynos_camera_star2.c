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
 *   cam_s9_stride=B    camshot's bytes a line of the frame (default 3264: the WDMA's RAW10 is a pixel in 16 bits)
 *   cam_s9_ispdiv=D    CLKCMU_ISPPRE_BUS (CSIS1's and its WDMA's clock) = SHARED1_DIV4, 466 MHz, / (D + 1); default
 *                      1, 233 MHz (Android's own is 466 MHz, D = 0). The boot leaves it at about 50 MHz, too slow:
 *                      CSIS1 overflows and the WDMA's FIFO fills a few lines into the frame
 *   cam_s9_probe=1     the risky reads too, for the log: CMU_ISPPRE's whole Q-channel sweep with each DBG_NFO (+0x4000),
 *                      and the other three CSISs' DMA commons (read, and their interrupt masks for the pattern's while).
 *                      Off by default: on 3 November the sweep's read of CMU_ISPPRE 0x303C took a synchronous external
 *                      abort (isp_status(), the phone's cam-fix.img)
 *   cam_s9_mmu_probe=1 the SysMMU (0x16310000) mapped and read: MMU_CTRL/CFG/STATUS/VERSION in the log, and a SysMMU
 *                      found translating stops the DMA. Off by default (its clock or Q-channel may be off, and a read
 *                      then aborts, as the PCIe SysMMU's did): the SysMMU is taken as off, pass-through, and the DMA
 *                      starts without asking it
 *   cam_s9_rear_probe=N Star2's primary rear camera (S5K2L3 at 0x10 on hsi2c@10860000): N=2 powers it up at the start
 *                      exactly as its stream does (rear_up()), reads its model ID and revision, and powers it down again.
 *                      Only in a star2lte kernel. Telephoto, OIS, AF and aperture are never powered
 *   cam_s9_rear=1      with 7: the rear camera's stream too (Star2 only): a reader's HAKIOS_CAMERA_SENSOR 1 ends the
 *                      front camera's stream and starts the rear's, 2016 x 1512 RAW10 at 30 from CSIS0 (four lanes at
 *                      1352 Mb/s), and back. A rear stream that fails is not tried again in the run: the front's
 *                      frames go on, so the front camera stays usable
 *   cam_s9_rear_exp=L  the rear stream's first exposure in lines of 815 ns (default 30000, about 24 ms; its gain starts at 4x)
 *   cam_s9_rear_ispdiv=D  the ISPPRE bus clock for the rear stream, 466 MHz / (D + 1); default 0, Android's rate.
 *                      (Four lanes at 1352 Mb/s are more than the front camera's 233 MHz can take.)
 *   cam_s9_rear_bayer=N  the rear frames' Bayer order (default 1, GRBG: fimc-is-cis-2l3.c's GR_BG with 0x0101 = 3)
 *   cam_s9_rear_turn=1  the rear frames turned half round for user space (default 0: the sensor flips itself)
 *   cam_s9_rear_tp=N  the rear sensor's MIPI CCS test pattern (0x0600: 1 solid colour, 2 colour bars) for its picture
 *   cam_s9_tele_probe=1  Star2's telephoto camera (S5K3M3, "rear2", at 0x2D on hsi2c@10880000): powered up at the start
 *                      exactly as its stream does (tele_up()), its model ID and revision read, powered down again. A tele
 *                      that does not answer is not used for the run (kern.hakios.camera_tele = 0). Star2 only
 *   cam_s9_tele=1      with 7: the telephoto's stream (Star2 only): a reader's HAKIOS_CAMERA_SENSOR 4 starts it, 2016 x
 *                      1512 RAW10 at 30 (Apollo's mode 4, 2x2 binned) from CSIS2 (four lanes at 1196 Mb/s on the M4S4
 *                      "mod" D-PHY, 0x16170000). A tele stream that fails is not tried again in the run; the sysctl
 *                      kern.hakios.camera_tele says 0 then, and user space shows the wide camera's frames in its place
 *   cam_s9_tele_exp=L  the tele stream's first exposure in lines of 20.3 us (default 1000; its gain starts at 4x)
 *   cam_s9_tele_tp=N  the tele sensor's MIPI CCS test pattern (0x0600: 1 solid colour, 2 colour bars) for its picture
 *   cam_s9_tele_bayer=N  the tele frames' Bayer order (default 1, GRBG: fimc-is-cis-3m3.c's GR_BG)
 *   cam_s9_tele_turn=1  the tele frames turned half round for user space (default 0, as Apollo streams it: no flip)
 *                      (0x0101 = 0, no mirror and no flip; whether its module sits the other way up from the wide
 *                      one's is not in the sources: the phone's picture will say)
 *
 * TELEPHOTO (Star2's "rear2", SENSOR_POSITION_REAR2), from Apollo: fimc-is_sensor_3m3@5A (position 2, id 2: the sensor
 * device fimc_is_sensor@16250000, CSIS2; mclk_ch 0; sensor_i2c_ch 2; gpio_reset gpg2-7; gpio_mclk gpc1-4; af on
 * i2c_ch 3), fimc-is-3m3@2D on hsi2c@10880000 (setfile "setA"), fimc-is-actuator@0F (ak737x) on hsi2c@10890000,
 * fimc-is-device-module-3m3.c (power_setpin, star2: USE_BUCK2_REGULATOR_CONTROL in fimc-is-vendor-config_star2.h),
 * fimc-is-cis-3m3.c/.h, -setA.h, dphy_m4s4_csis2 (isolation PMU 0x710 -- its own, the display's DSI0 is 0x70C --,
 * reset bit 1 of 0x16210500), fimc-is-hw-csi-v5_1.h (CSI #2 "M4S4_MODULE": the CSIS0 PHY layout, so + 0x1400 on the
 * CSIS1 one; csi_hw_s_phy_default_value writes the bias for CSI_ID_A only), the settle 59 (fimc-is-hw-settle-10nm-lpp.h,
 * 1196 aligned to 1200), cmucal-sfr.c (I2C_CAM2/3 gates, Q-channels, dividers):
 *   supplies   all on the S2MPB02, none shared with the wide camera: VDD_EXT_1P3_PB02 (BUCK2, 1.3 V; the front camera's
 *              too), VDDA_2.8V_SUB (LDO11), VDDD_1.05V_SUB (LDO3, 1.05 V), VDDAF_2.8V_SUB (LDO12, and 2 ms),
 *              VDDIO_1.8V_SUB (LDO7, and 100 us). Apollo (CONFIG_OIS_USE) also powers the OIS here (VDDD_1.8V_OIS,
 *              VDD_VM_2.8V_OIS on the S2MPB03, VDDD_2.8V_OIS, its reset gpg0-6), shared with the wide camera's module:
 *              NOT done here. The OIS sits on I2C_CAM1, the wide's lens bus; the tele's sensor (I2C_CAM2) and lens motor
 *              (I2C_CAM3) have buses of their own, so neither waits on it
 *   the rest   the bus pins gpc0-4/5 to I2C (function 2, pull-ups), 10 us; MCLK0 (CIS_CLK0, gpc1-4: the WIDE camera's
 *              MCLK too -- one rear sensor is powered at a time) at 26 MHz; the reset gpg2-7 high, 8 ms. Off: the reset
 *              low, VDDAF, the bus pins inputs, VDDIO, VDDA, VDDD, MCLK0's pin low, BUCK2; CIS_CLK0 as found
 *   the mode   Global (soft reset, 3 ms, the firmware patch), then mode 4's table, then 0x30DA = 0x30DC = 0x0016 (not
 *              the live-focus dual sync); stream on 0x0100 = 0x0100 (16 bits), off 0x0100 = 0. No group hold
 *              (USE_GROUP_PARAM_HOLD 0). Line 0x2628 clocks of 481 MHz (20308 ns), frame 0x667 lines, margin 0x1C.
 *              Its sensor-shift crop (CAMERA_REAR2_SENSOR_SHIFT_CROP, from the module's calibration) is not applied
 *   the focus  its own AK737x at 0x0F on I2C_CAM3 (gpc0-6/7), supplied by VDDAF_2.8V_SUB: af_up() as the others'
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
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>

/*
 * Two camera drivers share the configuration symbol EXYNOS_CAMERA and the kernel's three entry points: hakios.exynos_camera.c (with
 * hakios.ak737x.c and hakios.exynos_camera_rear.c), run on the Galaxy S9, and this one, Anan Jaser's, run on the
 * Galaxy S9+. A kernel has one of them: the S9+'s configuration (HAKIOS_DEVICE_IS_STAR2LTE, written into
 * dev/hakios.drivers.h by tools/hakios-config.py) compiles those files to nothing, every other one compiles this file to
 * nothing. Bringing the two into one driver waits until both phones can be run (docs/exynos9810-cameras.md).
 */
#ifdef HAKIOS_DEVICE_IS_STAR2LTE
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"

#include "hakios.exynos_camera_star2_internal.h"

bool leaving;

int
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

/* ---- the run ---- */

/* camshot (cam_s9=6): the USB console's request, taken by the camera's thread (hakios_exynos_camera_shot) */
volatile uint32_t shot_ready;    /* the thread waits for a request */
volatile uint32_t shot_asked;    /* a request is there */
volatile uint32_t shots_closed;  /* the run is ending: no more */
static volatile uint32_t stream_live;   /* cam_s9=7: the stream's thread owns the camera ... */
volatile uint32_t stream_done;   /* ... and has put it all down again */
uint32_t shot_n, shot_pattern, n_camshots;
bool shots_enabled;              /* cam_s9=6 */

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
			rear_boot_probe();
			tele_boot_probe();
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
	rear_boot_probe();
	tele_boot_probe();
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

void
hakios_exynos_camera_init(void)
{
	uint32_t steps = 0, ipclk = 400;
	thread_t thread;

	paths_init();
	PE_parse_boot_argn("cam_s9_rear_probe", &rear_probe, sizeof(rear_probe));
	PE_parse_boot_argn("cam_s9_rear", &cam_rear, sizeof(cam_rear));
	if ((cam_rear || rear_probe) && strcmp(HAKIOS_DEVICE, "star2lte") != 0) {
		say("exynos_camera: cam_s9_rear / cam_s9_rear_probe are Star2's (S5K2L3 on CSIS0); this kernel is %s's: left "
		    "off\n", HAKIOS_DEVICE);
		cam_rear = rear_probe = 0;
	}
	if (rear_probe || cam_rear) {
		say("exynos_camera: Star2 rear camera: S5K2L3 at 0x10 on HSI2C0 (0x10860000), S2MPB03 rails, MCLK0, gpg2-6 reset, "
		    "CSIS0; probe level %u, stream %s (telephoto, OIS and AF untouched)\n", rear_probe, cam_rear ? "on" : "off");
	}
	PE_parse_boot_argn("cam_s9_tele_probe", &tele_probe, sizeof(tele_probe));
	PE_parse_boot_argn("cam_s9_tele", &cam_tele, sizeof(cam_tele));
	if ((cam_tele || tele_probe) && strcmp(HAKIOS_DEVICE, "star2lte") != 0) {
		say("exynos_camera: cam_s9_tele / cam_s9_tele_probe are Star2's (S5K3M3 on CSIS2); this kernel is %s's: left "
		    "off\n", HAKIOS_DEVICE);
		cam_tele = tele_probe = 0;
	}
	if (tele_probe || cam_tele) {
		say("exynos_camera: Star2 telephoto: S5K3M3 at 0x2D on I2C_CAM2 (0x10880000), S2MPB02 LDO3/7/11/12 and BUCK2, "
		    "MCLK0, gpg2-7 reset, CSIS2 (D-PHY isolation 0x710, reset bit 1), lens motor 0x0F on I2C_CAM3; probe %s, "
		    "stream %s (its OIS untouched)\n", tele_probe ? "on" : "off", cam_tele ? "on" : "off");
	}
	PE_parse_boot_argn("cam_s9_tele_exp", &paths[TELE].exp, sizeof(paths[TELE].exp));
	PE_parse_boot_argn("cam_s9_tele_tp", &tele_tp, sizeof(tele_tp));
	{
		uint32_t b = 1, t = 0;

		if (PE_parse_boot_argn("cam_s9_tele_bayer", &b, sizeof(b))) {
			paths[TELE].bayer = b & 3;
		}
		if (PE_parse_boot_argn("cam_s9_tele_turn", &t, sizeof(t))) {
			paths[TELE].turn = t != 0;
		}
	}
	PE_parse_boot_argn("cam_s9_rear_ispdiv", &rear_ispdiv, sizeof(rear_ispdiv));
	if (rear_ispdiv > 15) {
		rear_ispdiv = 0;
	}
	PE_parse_boot_argn("cam_s9_rear_exp", &paths[REAR].exp, sizeof(paths[REAR].exp));
	PE_parse_boot_argn("cam_s9_rear_tp", &rear_tp, sizeof(rear_tp));
	/*
	 *   cam_s9_af=0  no focus (the lens left where its spring holds it)
	 */
	PE_parse_boot_argn("cam_s9_af", &cam_af, sizeof(cam_af));
	{
		uint32_t b = 1, t = 0;

		if (PE_parse_boot_argn("cam_s9_rear_bayer", &b, sizeof(b))) {
			paths[REAR].bayer = b & 3;
		}
		if (PE_parse_boot_argn("cam_s9_rear_turn", &t, sizeof(t))) {
			paths[REAR].turn = t != 0;
		}
	}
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
	PE_parse_boot_argn("cam_s9_exp", &cam_exp, sizeof(cam_exp));
	PE_parse_boot_argn("cam_s9_gain", &cam_gain, sizeof(cam_gain));
	if (cam_gain < 0x20 || cam_gain > 0x200) {
		cam_gain = 0x40;
	}
	PE_parse_boot_argn("cam_s9_pack12", &cam_pack12, sizeof(cam_pack12));
	PE_parse_boot_argn("cam_s9_bayer", &cam_bayer, sizeof(cam_bayer));
	paths[FRONT].bayer = cam_bayer & 3;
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
	shots_enabled = steps >= 6;
	/* (the telephoto is offered to user space only by a run that streams: cam_s9=7) */
	tele_state = cam_tele && steps >= 7 ? 1 : 0;
	if (tele_state == 0) {
		cam_tele = 0;
	}
	if (kernel_thread_start(camera_thread, (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
