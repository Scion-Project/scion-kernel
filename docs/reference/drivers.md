<!-- Made by tools/docs-gen.py from drivers/*/conf and the SoC and device repositories' drivers. Do not edit: change that, then run tools/docs-gen.py. -->


# Drivers

Every driver the kernel can be built with. `CONFIG_HAKIOS_<NAME>=y` in a defconfig builds it in; [Drivers in the configuration](../drivers-config.md) says how, and [Writing a driver](../porting/drivers.md) how to add one.

## Always built

| File | What |
|---|---|
| `hakios.audio.c` | /dev/hakios-audio, the sound Darwin plays, to whatever plays it; and where the camera, flashlight, motor and speaker drivers are started from |
| `hakios.scsnd.c` | SCSND: what iOS plays, to the Scion app's audio ring in the shared framebuffer (patch 1401) |
| `hakios.sccam_torch.c` | the phone's flashlight under AVF, through the Scion app's camera block (patch 1402) |
| `hakios.version.c` | kern.hakios.version, and the version in the boot log (xnu-12377: the fork's commit 0110-hakios-core) |
| `hakios.platform.c` | what the drivers share (the locks of the PMIC arbiter, the always-on processor, RPMh and the SMMU), and kern.hakios.drivers, the list of the drivers built in |
| `hakios.cryptobench.c` | kern.hakios.crypto_bench: the kernel's SHA and AES with the ARMv8 instructions and in C, measured when read |
| `hakios.systrace.c` | boot-arg systrace=1|2 (systrace_name=): the BSD system calls that fail, or all of them, in the kernel log. unix_syscall() makes one test per call (bsd/dev/arm/systemcalls.c) |
| `hakios.exec.c` | what exec and posix_spawn do for the bring-up: boot-args applog=, applog_name=, systrace= and xpcproxy_idversion=, the sysctl kern.exec_inject, and the credential of a persona there is none of (bsd/kern/kern_exec.c calls it) |
| `hakios.stubs.c` | what the rest of the kernel calls in a driver that is left out: nothing, and "not there" |
| `hakios.stubs.cpp` | the same, for the calls that are C++ (the display asking whether the GPU is done with a surface) (with XNU's `iokitcpp`) |
| `hakios.physmap.cpp` | physical memory XNU does not manage, mapped write-combined through IOKit (sys/hakios.physmap.h): the S9's DMA buffers below 4 GB (the camera's, UFS's own mode; sys/hakios.exynos9810_mem.h has where each is) (with XNU's `iokitcpp`) |
| `hakios.backlight.cpp` | the panel's brightness, whichever phone: panel drivers register (hakios_panel_register), the display service's "brightness" reaches them; boot-arg backlight=1 publishes AppleARMBacklight and says what iOS sets on it, backlight=2 also takes its brightness (with XNU's `iokitcpp`) |
| `hakios.vgpu.c` | the virtio GPU (AVF): the 2D display path, the cursor queue and the device's interrupts (patches 1202, 1300-1305) |
| `hakios.vgpu3d.c` | SCGPU: /dev/vgpu3d, OpenGL ES through the Scion app's own gfxstream (its stream ring and doorbell) |
| `hakios.vgpu3d_xnu.c` | SCGPU's glue to XNU: memory, mapping and waiting |
| `hakios.input.c` | /dev/hakios-touch, the queue of touches and buttons, and where the phone's drivers are started from |
| `hakios.net.c` | en0, an interface that is Ethernet to the rest of the kernel, for whatever link carries its frames |
| `hakios.thermal_provider.c` | the SoC's temperature, whichever phone: the driver that reads the sensors registers (hakios_thermal_register), and kern.hakios.thermal_* and hakios_thermal_max_mc() read it; THERMAL and EXYNOS_TMU both register |
| `hakios.scfb_battery.c` | the phone's battery under AVF, as the Scion app writes it into the shared framebuffer (scfb.addr=) |
| `hakios.exynos_gpio.c` | the Exynos GPIO banks' registers changed under one lock a bank ("hakios.exynos_gpio.h"): the one way a driver sets a pin's level, function, pull or drive strength. Maps nothing and takes no memory until a driver names a bank |
| `hakios.image.c` | a file of one of the RAM disks by path, for the drivers that load firmware before there is a root |
| `hakios.sparse.c` | /dev/rsp0, a block device over an image that holds only some of its blocks (apfs_sparse=) |
| `hakios.apfs_check.c` | a walk of the APFS volume on /dev/rvblk0 through VFS, to compare with tools/apfs/apfs.py (with XNU's `apfs`) |
| `hakios.pci.c` | the AVF guest's PCI bus: crosvm's virtio devices are found on it (patch 1100) |
| `hakios.virtio.c` | the virtio transport (PCI and MMIO) every virtio driver goes through: queues, interrupts, configuration |
| `hakios.virtio_console.c` | the virtio console, the AVF guest's boot log to the host |
| `hakios.lx.c` | the kernel's side of a Linux Wi-Fi driver's object (sys/hakios.lx.h): memory, time, threads, the station. What it asks of the radio (hakios_wifi_*() of sys/hakios.input.h) is the radio driver's: WIFI's (the WCN6750) or BRCMFMAC's (the BCM4361); hakios.stubs.c answers for a kernel with neither, and for the station without WIFI_STA. The object itself is linked in only with one of those two |

## audio

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_ADSP`**<br>the audio DSP started and linked (adsp=1, adsp_step=N); the battery's state comes through it too. Needs the DSP's firmware from the phone (fw-audio/) | `hakios.adsp.c` |  | `adsp=`, `adsp_again=`, `adsp_apr_wait=`, `adsp_keep=`, `adsp_listen=`, `adsp_new=`, `adsp_pause=`, `adsp_return=` and 3 more |  |  |  | built | |
| **`HAKIOS_SPEAKER`**<br>the two speaker amplifiers on I2C, and their watch of temperature and battery | `hakios.speaker.c` |  | `speaker_probe=` |  |  |  | built | |
| **`HAKIOS_GUARD`**<br>the speakers' guard: what the samples go through on their way to the amplifiers where no DSP protects the speakers (a high-pass, three power averages, a peak limiter); for SOUND and EXYNOS_ABOX, nothing of its own | `hakios.guard.c` |  |  | built | built |  | built | |
| **`HAKIOS_SOUND`**<br>the speakers playing (sound=N): what the DSP's services are told, and the feeder, through the speakers' guard that limits what the amplifiers get | `hakios.sound.c` | `HAKIOS_ADSP`, `HAKIOS_SPEAKER`, `HAKIOS_GUARD` | `sound=`, `sound_below=`, `sound_gain=`, `sound_guard_as=`, `sound_pause=`, `sound_secs=` |  |  |  | built | |
| **`HAKIOS_MIC`**<br>the microphones, through the audio DSP (mic=N) | `hakios.mic.c` | `HAKIOS_ADSP`, `HAKIOS_SOUND` | `mic=`, `mic_adc=`, `mic_input=`, `mic_main=`, `mic_secs=`, `mic_tap=`, `mic_test=` |  |  |  | built | |
| **`HAKIOS_MAX98512`**<br>the Galaxy S9's two speaker amplifiers (MAX98512s on PERIC1's HSI2C), handed to ABOX's UAIF1 (max98512=N: 1 a look, 2 set up and muted, 3 turned on and off by UAIF1's start and stop) | `hakios.max98512.c` | `HAKIOS_EXYNOS_HSI2C` | `max98512=`, `max98512_gain=` |  |  |  |  | |
| **`HAKIOS_MAX98506`**<br>the Galaxy S8's speaker amplifier (a MAX98506 on PERIC0's hsi2c_11), handed to ABOX's UAIF4 (max98506=N: 1 a look, 2 set up and muted, 3 turned on and off by UAIF4's start and stop; max98506_gain, max98506_boost) | `hakios.max98506.c` | `HAKIOS_EXYNOS_HSI2C` | `max98506=`, `max98506_boost=`, `max98506_gain=` | built |  |  |  | |
| **`HAKIOS_EXYNOS_ABOX`**<br>the Galaxy S9's (and, built with the Exynos 8895's table, the S8's) speaker path through ABOX, Samsung's audio block, with its CPU off (abox=N, the first N of 8 steps: power, clocks, pins, UAIF1, the route, RDMA0 with a tone, then /dev/hakios-audio's sink); the MAX98512s through their driver's hook (sys/hakios.exynos_abox.h; the S8's MAX98506 on UAIF4); with abox_mic=1 the codec's microphone into /dev/hakios-mic through UAIF0 and WDMA1 while iOS listens | `hakios.exynos_abox.c` | `HAKIOS_GUARD`, `HAKIOS_EXYNOS_ACPM` | `abox=`, `abox_bass=`, `abox_bclk_on=`, `abox_burst=`, `abox_dvfs=`, `abox_gain=`, `abox_hpf=`, `abox_mic=` and 12 more | built |  |  |  | |
| **`HAKIOS_CS47L93`**<br>the Galaxy S9's and S8's audio codec, a Cirrus CS47L93 on PERIC0's SPI (cs47l93=N of 6 steps: 1 a look, 2 powered and its ID read, 3 the jack, 4 its clocks, 5 the main microphone, 6 AIF1 to ABOX's UAIF0, recorded by "abox rec"); the headphones (OUT2, the jack watched) only with cs47l93_hp=1 | `hakios.cs47l93.c` | `HAKIOS_EXYNOS_SPI`, `HAKIOS_EXYNOS_ACPM` | `abox_mic=`, `cs47l93=`, `cs47l93_div=`, `cs47l93_hp=`, `cs47l93_hp_vol=`, `cs47l93_mic_vol=` | built |  |  |  | |

## bluetooth

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_BT`**<br>the Bluetooth half of the WCN6750: step one, a read-only look at its three pins (bt=1) | `hakios.bt.c` |  | `bt=`, `bt_again=` |  |  |  | built | |
| **`HAKIOS_BCM4361_BT`**<br>the Galaxy S9's Bluetooth: the BCM4361's Bluetooth half on UART_BT (out of its USI reset), powered by BT_EN on the PCAL6524 expander, HCI over H4, Broadcom's patch from the phone, then 4 Mbaud with RTS/CTS (bt=N there, 7 steps: 1 a look, 2 the expander, 3 the UART in loopback, 4 the chip powered, 5 HCI_Reset and its version, 6 the patch and the version again, 7 the rate raised and the chip kept: the USB console's "bt" and "bt scan", and /dev/cu.bluetooth, the kernel control com.apple.uart.bluetooth that iOS's BlueTool and bluetoothd open, and a "bluetooth" registry entry for bluetoothd; userland's BT=1 has iOS use it). No host stack in the kernel. Needs the phone's bcm4361B2 .hcd (its VENDOR, with ufs=2, or fw-bt/; BLUETOOTH.md of starlte) The Galaxy S8's (Exynos 8895) from its table: UART_BT without a USI, BT_EN a GPIO of FSYS1 (no expander), the PMIC's 32 kHz buffer through ACPM, the bcm4361B0 .hcd (scion-greatlte's Note8 port), not yet run on one | `hakios.bcm4361_bt.c`<br>`hakios.bt_node.cpp` | `HAKIOS_EXYNOS_HSI2C` | `brcmfmac=`, `bt=`, `bt_addr=`, `bt_addr_efs=`, `bt_baud=`, `bt_census=`, `bt_expander_reset=`, `bt_hcd=` and 12 more | built |  |  |  | |

## camera

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_CAMERA`**<br>the cameras (cam=N): the sensors on the CCI bus and the ISP's interface. The sensors, their tables (fw-camera/) and the pins are the POCO X5 Pro's | `hakios.camera.c` |  | `cam_after=`, `cam_fake=`, `cam_fake_fps=`, `cam_frames=`, `cam_gain=`, `cam_keep_mb=`, `cam_mode=`, `cam_pattern=` and 9 more |  |  |  | built | |
| **`HAKIOS_TORCH`**<br>the flashlight: the flash LED module of the PM8350C (torch=1); it stays off while the battery is too warm | `hakios.torch.c` |  | `torch_max_s=`, `torch_secs=` |  |  |  | built | |
| **`HAKIOS_S2MPB02_TORCH`**<br>the Galaxy S9's flashlight: the S2MPB02's flash block on PERIC1's HSI2C, lit by a pin (torch=N there, the same steps as the POCO's: 1 a look, 2 once, 3 for iOS through /dev/hakios-torch) | `hakios.s2mpb02_torch.c` | `HAKIOS_EXYNOS_HSI2C` | `cam_s9=`, `torch_code_max=`, `torch_flash_ms=`, `torch_max_s=`, `torch_secs=` |  |  |  |  | |
| **`HAKIOS_LGA_FLASH`**<br>the Pixel 10's flashlight: the camera flash's LM3644 on I2C bus 7, enabled by a pad (lga_flash=N: 1 a look, nothing written to the chip; 2 each LED lit once for lga_flash_ms at 12 mA; 3 for iOS through /dev/hakios-torch, lga_flash_ma an LED at full level, 100 at most, lga_flash_max_s at a time). Torch mode only: never the flash mode. Needs lga_i2c=3. Not run on a phone | `hakios.lga_flash.c` | `HAKIOS_LGA_I2C` | `lga_flash=`, `lga_flash_ma=`, `lga_flash_max_s=`, `lga_flash_ms=` |  |  |  |  | |
| **`HAKIOS_EXYNOS_CAMERA`**<br>the Galaxy S9's front camera, stages 1 to 3 (cam_s9=N): the S5K3H1's supplies on the S2MPB02, its reset and MCLK, its model ID over I2C; the ISPPRE domain, CSIS1, its D-PHY and VC0's WDMA; one frame of the CSIS's test pattern, then one of the sensor's, 1632 x 1224 RAW10, into memory (1 a look, 2 the ID, 3 the domain, 4 the pattern, 5 the sensor's frame, auto-exposed, 6 that and then the USB console's camshot: a frame demosaiced and sent as a picture, tools/usb-shot.py --cam; 7 the sensor streaming into a ring of four frames while something reads /dev/hakios-camera (or a camshot is asked for); devices/starlte/CAMERA.md has the plan). Its memory is 32 MB of physical memory below 4 GB (0xDE000000 on iOS 27), outside XNU's RAM, mapped through IOKit (hakios.exynos_camera.c). Its lens, only with cam_af=N: the AK737x motor driver on hsi2c@10900000 and the module's EEPROM (1 a look, 2 the lens held at a position, 3 autofocus by contrast, 4 that and iOS's HAKIOS_CAMERA_FOCUS; hakios.ak737x.c). The rear camera instead, only with cam_rear=1: the S5K2L3 on CSIS0, its supplies on the S2MPB03 and the S2MPB02, 2016 x 1512 RAW10 at 30 frames a second through the same steps; its lens (the same cam_af), its stabiliser (cam_rear_ois=N) and its two-stop iris (cam_rear_ap=N); hakios.exynos_camera_rear.c For the Galaxy S9+ (star2lte) the same symbol builds Anan Jaser's driver instead, hakios.exynos_camera_star2.c: its front, rear (cam_s9_rear) and telephoto (cam_s9_tele) cameras; the files above compile to nothing there | `hakios.exynos_camera.c`<br>`hakios.exynos_camera_pmic.c`<br>`hakios.exynos_camera_sensor.c`<br>`hakios.exynos_camera_link.c`<br>`hakios.exynos_camera_isp.c`<br>`hakios.exynos_camera_buffer.c`<br>`hakios.exynos_camera_stream.c`<br>`hakios.exynos_camera_shot.c`<br>`hakios.exynos_camera_dev.c`<br>`hakios.exynos_camera_side.c`<br>`hakios.ak737x.c`<br>`hakios.exynos_camera_rear.c`<br>`hakios.exynos_camera_rear_mode.c`<br>`hakios.exynos_camera_rear_lens.c`<br>`hakios.exynos_camera_star2.c`<br>`hakios.exynos_camera_star2_pmic.c`<br>`hakios.exynos_camera_star2_sensor.c`<br>`hakios.exynos_camera_star2_link.c`<br>`hakios.exynos_camera_star2_isp.c`<br>`hakios.exynos_camera_star2_buffer.c`<br>`hakios.exynos_camera_star2_stream.c`<br>`hakios.exynos_camera_star2_shot.c`<br>`hakios.exynos_camera_star2_dev.c`<br>`hakios.exynos_camera_star2_mode.c`<br>`hakios.exynos_camera_star2_rear.c`<br>`hakios.exynos_camera_star2_tele.c`<br>`hakios.exynos_camera_star2_lens.c` | `HAKIOS_EXYNOS_HSI2C` | `cam_af=`, `cam_af_coarse=`, `cam_af_drop=`, `cam_af_fine=`, `cam_af_hi=`, `cam_af_lo=`, `cam_af_pos=`, `cam_af_settle=` and 48 more |  |  |  |  | |
| **`HAKIOS_EXYNOS_IRIS`**<br>the Galaxy S9's iris camera (iris_s9=N): the S5K5F1 infrared sensor on CSIS3, its supplies (the S2MPS18's LDO39-41 through ACPM), its reset, iris_en and MCLK2; the IR LED's registers on the S2MPB02 set to the kernel's own values only; one 2400 x 2400 RAW8 frame into memory, bounded in time (1 a look, 2 the ID, 3 the LED's registers, 4 a frame, 5 that and then the USB console's irshot). Not with cam_s9= or torch= in the same run. devices/starlte/CAMERA.md, "The iris camera" | `hakios.exynos_iris.c` | `HAKIOS_EXYNOS_HSI2C`, `HAKIOS_EXYNOS_ACPM` | `cam_s9=`, `fp_s9=`, `iris_s9=`, `iris_s9_exp=`, `iris_s9_gain=`, `iris_s9_ispdiv=`, `iris_s9_ms=`, `iris_s9_smc=` |  |  |  |  | |

## core

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_SOCINFO`**<br>the chip's identity from the firmware's shared memory: kern.hakios.soc_* (socinfo=1). Any Qualcomm SoC that keeps SMEM item 137; where the shared memory is comes from soc_smem= | `hakios.socinfo.c` |  | `soc_smem=`, `soc_smem_size=`, `socinfo=` | built |  |  | built | |

## display

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_EXYNOS_DPU`**<br>the Galaxy S9's display controller as the display's scan-out: frames flipped between buffers at the DECON's refresh, no tearing (fb_flip=1), and the iPhone's picture enlarged to the panel by the DPP's VGF0 scaler instead of the processor (fb_dpp=1); with fb_zc=1 the window server's display surfaces are made of its pool and scanned out as they are, nothing copied; fps_log=1 reads its refresh count. Off unless asked for. The Exynos 8895's (Galaxy S8) too, with its differences from its SoC table (EXYNOS_DPU_*) | `hakios.exynos_dpu.c` |  | `dpu_probe=`, `fb_psr=` | built |  |  | built | |
| **`HAKIOS_S6E3HA8`**<br>the Galaxy S9's panel brightness through DSIM0's command FIFO: the gamma worked out from the panel's MTP as Samsung's kernel does (hakios.s6e3ha8_gamma.h) and the AOR, Samsung's tables for each level (panel=1; kern.hakios.brightness 0-255, panel_brightness=N at start; panel_gamma=0 the AOR alone, as on the Galaxy S8's S6E3HA6) | `hakios.s6e3ha8.c` |  | `panel=`, `panel_brightness=`, `panel_gamma=`, `panel_gamma_log=`, `panel_sleep=`, `panel_write=` | built |  |  |  | |
| **`HAKIOS_LGA_DPU`**<br>the Pixel 10's DC9x00 display path: lga_fb_dump=1 inventories all enabled FE0/FE1 planes, their framebuffer layouts and SMMU stream IDs without reconfiguring scan-out; lga_kick=HZ starts command-mode panel frames through OUTPUT0_START and OUTPUT0_SW_CONFIG, with the frame counter read back. Both are off unless explicitly requested. | `hakios.lga_dpu.c` |  | `lga_dpu=`, `lga_fb_dump=`, `lga_kick=` |  |  |  |  | |
| **`HAKIOS_LGA_PANEL`**<br>the Pixel 10's panel (Google's flea or fleb) as iOS's brightness: who the panel is and the level the boot loader set, read through the DSI host's command interface (lga_panel=1), and with lga_panel=2 a level of 0-255 sent as DCS 0x51 inside the panel's normal range (lga_panel_kind=1 flea, 2 fleb; without it the range both share). Nothing else is sent: the boot loader's init stays. The Pixel 10's alone; not run on a phone | `hakios.lga_panel.c` |  | `lga_panel=`, `lga_panel_brightness=`, `lga_panel_dsi=`, `lga_panel_kind=` |  |  |  |  | |

## gpu

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_ADRENO`**<br>the Adreno 642L of the SC7280 woken step by step (adreno=N), and HakiosGPU, the IOKit service Mesa, Metal and the window server draw through (gpu=1, adreno_keep=1; docs/reference/metal.md). Needs the GPU's firmware from the phone (fw-gpu/) | `hakios.adreno.c`<br>`hakios.gpu.cpp` |  | `adreno=`, `adreno_blind=`, `adreno_dirty=`, `adreno_fine=`, `adreno_keep=`, `adreno_only=`, `adreno_pause=`, `adreno_return=` and 12 more |  |  |  | built | |
| **`HAKIOS_MALI`**<br>the Galaxy S9's Mali-G72 MP18 (Exynos 9810) brought up (mali=on; mali_stop=N stops after a step, the old mali=9 still taken), and HakiosMali, the IOKit service Mesa's panfrost draws through; mali_gov=1 sets its clock (260, 455, 572 MHz) after its load and the G3D's temperature; the Galaxy S8's Mali-G71 MP20 (Exynos 8895) on the boot's power and clock. HakiOS's Mali-G52 driver of the Infinix Hot 20, ported | `hakios.mali.c`<br>`hakios.mali.cpp` | `HAKIOS_EXYNOS_ACPM` | `mali=`, `mali_acpm=`, `mali_dvs=`, `mali_dvs_floor=`, `mali_dvs_margin=`, `mali_fastmap=`, `mali_flush=`, `mali_flushred=` and 12 more | built |  |  |  | |

## haptic

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_HAPTIC`**<br>the vibration motor: an Awinic AW86927 driving a linear resonant actuator (haptic=N), its waveforms from fw-haptic/ | `hakios.haptic.c` |  | `haptic=`, `haptic_effect=` |  |  |  | built | |

## input

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_GOODIX`**<br>the touch screen: a Goodix GT9916 ("Berlin-D") or a FocalTech FT3680 on SPI (touchscreen=1). The bus, pins and supplies are the POCO X5 Pro's; another phone with one of these controllers changes those | `hakios.goodix.c` |  | `touch_flip=`, `touch_poll_us=`, `touch_rate=`, `touch_spi_hz=`, `touchscreen=` |  |  |  | built | |
| **`HAKIOS_BUTTONS`**<br>the power and volume keys, read from the PMIC through the SPMI arbiter (buttons=1) | `hakios.buttons.c` |  | `buttons=`, `buttons_steps=`, `press_power=`, `press_power_ms=`, `touchscreen=` |  |  |  | built | |
| **`HAKIOS_EXYNOS_KEYS`**<br>the Galaxy S9's and S8's power, volume and Bixby keys, pins of the Exynos ALIVE GPIO block (exynos_keys=1). Bixby is the home button | `hakios.exynos_keys.c` |  | `exynos_keys=` | built |  |  |  | |
| **`HAKIOS_S6SY761`**<br>the Galaxy S9's touch screen: a Samsung S6SY761 on the Exynos 9810's HSI2C of USI03, the bus driven by this file; the Galaxy S8's on the Exynos 8895's hsi2c_23, the controller only (s6sy761=1; s6sy761_stop=N, s6sy761_ipclk=MHz) | `hakios.s6sy761.c` | `HAKIOS_EXYNOS_HSI2C`, `HAKIOS_EXYNOS_ACPM` | `s6sy761=`, `s6sy761_ipclk=`, `s6sy761_ldo=`, `s6sy761_pri=`, `s6sy761_steps=`, `s6sy761_stop=`, `s6sy761_trace=`, `touch_dark_poll=` | built |  |  |  | |
| **`HAKIOS_SSP`**<br>the Galaxy S9's sensors behind its sensor hub, the MCU of the BCM4775 GNSS chip on USI_CHUB00's SPI: powered, its firmware loaded through the chip's ROM, Samsung's sensor protocol (SSP), the accelerometer, gyroscope, magnetometer, barometer, light and proximity sensors read into /dev/hakios-sensors (shub=on; the old shub=6 is still taken; shub_stop=N stops the bring-up after level N of 6: 1 a look, 2 powered, 3 the ROM's version, 4 the firmware, 5 SSP, 6 the sensors on). Needs fw/bcm_sensorhub_a1.bin (devices/starlte/firmware/sensorhub/) for step 4 | `hakios.ssp.c`<br>`hakios.ssp_power.c`<br>`hakios.ssp_link.c`<br>`hakios.ssp_fw.c`<br>`hakios.ssp_proto.c`<br>`hakios.ssp_samples.c`<br>`hakios.ssp_dev.c`<br>`hakios.ssp_screen.c`<br>`hakios.ssp_gnss.c`<br>`hakios.ssp_console.c` | `HAKIOS_EXYNOS_SPI`, `HAKIOS_EXYNOS_ACPM` | `shub=`, `shub_acc_cal=`, `shub_acc_pos=`, `shub_ap_awake=`, `shub_chub_on=`, `shub_cold=`, `shub_gnss_probe=`, `shub_gyro_cal=` and 12 more |  |  |  |  | |

## media

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_EXYNOS_MFC`**<br>the Exynos 9810's hardware video decoder, MFC v10 (mfc=N: 1 a look, 2 the block, 3 the firmware from the phone's VENDOR partition, 4 a test stream decoded at boot and checked against ffmpeg's CRCs, 5 /dev/hakios-mfc). Off by default | `hakios.exynos_mfc.c` | `HAKIOS_EXYNOS_ACPM` | `mfc_fw_part=`, `mfc_int_khz=`, `mfc_irq=`, `mfc_mif_khz=`, `mfc_zc=` |  |  |  |  | |
| **`HAKIOS_M2M_SCALER`**<br>the memory-to-memory scaler and colour-space converter iOS 27's IOSurfaceAccelerator opens (AppleM2ScalerCSCDriver): 4:2:0 two-plane pictures, 8 and 10 bits, video and full range, crops, scaling, quarter turns and flips, done by the CPU (hakios.m2m_core.h, tested by tools/m2m-scaler-test.sh); its capability dictionary is what it does. Needs the ios-27 fork's IOSurface (SweetSurface); the ios-27 tree builds it from the fork's own file list (profiles/ios-27.copy takes the files in), so it is off here. m2m=0 leaves it unpublished. docs/ios27/M2M-SCALER.md | `hakios.m2m_scaler.cpp` |  | `m2m=` |  |  |  |  | |

## modem

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_QMI`**<br>QMI messages over the IPC router: how the Wi-Fi firmware's service and the modem's are spoken to | `hakios.qmi.c` |  |  |  |  |  | built | |
| **`HAKIOS_MODEM`**<br>the modem (modem=1): started, its file systems served from the flash, the IPA's data path as en1, the SIM and the network registration. Research; needs fw-modem/ from the phone | `hakios.mpss.c`<br>`hakios.cell.c`<br>`hakios.nas.c`<br>`hakios.ipa.c` | `HAKIOS_QMI`, `HAKIOS_UFS` | `modem=`, `modem_again=`, `modem_apn=`, `modem_buffer=`, `modem_data_nobind=`, `modem_data_off=`, `modem_data_wait=`, `modem_dpm_off=` and 45 more |  |  |  |  | |
| **`HAKIOS_SHANNON`**<br>the Galaxy S9's own modem, the Shannon CP inside the Exynos 9810 (cp=N): 1 a look at its PMU words, its mailbox and the RADIO partition's table of contents; 2 its image copied from RADIO, read only and as it is, into the CP's memory at 0xF0000000 and checked by the secure world's own call; 3 the CP started, its boot loader's handshake, the ring table, PHONE_START; 4 the link, only with the phone's own NV data (cp_nv=1, a file the image's builder supplies; EFS is never read or written): "low power mode" asked first, the CP's messages logged, the software version asked; 5 with a ready SIM "normal" asked, the registration watched for two minutes, then low power again (written, not yet run: the test SIM read as locked). Its file requests are not answered. Only where the CP's memory is not XNU's: the ios-27 tree, and the 16.5 line since its loader moves the payload out of it and keeps it out of XNU's RAM (xnuloader/platforms/starlte.c). The driver checks that itself and does nothing otherwise. Off unless asked | `hakios.shannon.c`<br>`hakios.shannon_ctl.c`<br>`hakios.shannon_load.c`<br>`hakios.shannon_boot.c`<br>`hakios.shannon_link.c`<br>`hakios.shannon_fmt.c`<br>`hakios.shannon_rfs.c`<br>`hakios.shannon_pdp.c`<br>`hakios.shannon_data.c`<br>`hakios.shannon_sysctl.c` |  | `cp=`, `cp_apn=`, `cp_delay=`, `cp_ds=`, `cp_if=`, `cp_if_kb=`, `cp_nv=`, `cp_ping=` and 7 more |  |  |  |  | |

## power

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_BATTERY`**<br>the battery: kern.hakios.battery_*, and HakiosBattery, the IOPMPowerSource Darwin reads the charge from (the state comes from the audio DSP's battery manager, with adsp=1) | `hakios.battery.c`<br>`hakios.battery.cpp` |  | `battery_shared_pa=` | built | built |  | built | |
| **`HAKIOS_BATTERY_LATEST`**<br>the ios-27 tree's stand-in for BATTERY (profiles/ios-27.copy builds it for the Pixel 10): the last report of a fuel gauge's driver kept for that tree's own power source, SweetBattery. Never with BATTERY: both are hakios_battery_report() | `hakios.battery_latest.c` |  |  |  |  |  |  | |
| **`HAKIOS_CPUFREQ`**<br>the clock of the cores the kernel runs on (cpufreq=1), and the memory bus's votes (ddr=) | `hakios.cpufreq.c` |  | `cpufreq=`, `cpuload=`, `ddr=`, `ddr_rest=`, `ddr_vote=`, `membench=` | built |  |  | built | |
| **`HAKIOS_PERFCTL`**<br>counts what user space tells the scheduler about its frames' deadlines (perfctl=1): nothing is changed by it | `hakios.perfctl.c` |  | `perfctl=` | built | built | built | built | |
| **`HAKIOS_THERMAL`**<br>the SoC's temperature sensors (thermal=1): kern.hakios.thermal_*, and the run handed back to the loader when the phone gets too hot (thermal_stop=) | `hakios.thermal.c` |  | `thermal=`, `thermal_log=`, `thermal_poll=`, `thermal_stop=`, `thermal_tm0=`, `thermal_tm1=` | built |  |  | built | |
| **`HAKIOS_PMIC`**<br>the blocks of the power-management chips the SPMI arbiter shows, and the PMIC's clock (pmic=1); read only | `hakios.pmic.c` |  | `pmic=`, `pmic_list=` | built |  |  | built | |
| **`HAKIOS_S2MPS18_RTC`**<br>the Galaxy S9's real-time clock, the S2MPS18 PMIC's RTC read through ACPM at start-up (rtc_pmic=1): the calendar starts at its time when it is valid and not behind epoch=; read only, nothing written to the PMIC | `hakios.s2mps18_rtc.c` | `HAKIOS_EXYNOS_ACPM` | `rtc_pmic=` |  |  |  |  | |
| **`HAKIOS_BATTGUARD`**<br>the run handed back to the loader before the battery is flat (battery_stop=<percent>) | `hakios.battguard.c` |  | `battery_stop=`, `battery_stop_poll=` |  |  |  | built | |
| **`HAKIOS_EXYNOS_CPUFREQ`**<br>the Galaxy S9's CPU frequency governor (cpufreq_gov=1): both clusters' rates moved with the load through ACPM's DVFS, within the limits of Samsung's device tree for the M3s online, and lowered when the TMU reads them hot (gov_policy=3: the scion governor, whose law is hakios.scion_gov.c) | `hakios.exynos_cpufreq.c`<br>`hakios.scion_gov.c` | `HAKIOS_EXYNOS_ACPM` | `cpufreq_gov=`, `cpufreq_gov_big_dual=`, `cpufreq_gov_big_max=`, `cpufreq_gov_big_min=`, `cpufreq_gov_big_oc=`, `cpufreq_gov_big_quad=`, `cpufreq_gov_big_single=`, `cpufreq_gov_dark_window=` and 20 more |  |  |  |  | |
| **`HAKIOS_MAX77705`**<br>the Galaxy S9's battery: the fuel gauge and charger of its MAX77705, read over CMGP's HSI2C and handed to HakiosBattery, the power source iOS reads (max77705=1; max77705_steps=N, max77705_ipclk=MHz); the charger written only by the charger guard, off by default (max77705_chg=2: Samsung's limits at 5 V for the S9, S9+ or Note9, the temperature bands, max77705_siop=); and its haptic block, the vibration motor for iOS through /dev/hakios-haptic (max77705_haptic=1) (the Galaxy S8's MAX77865 the same way, on the Exynos 8895's hsi2c_32: read only, no motor) | `hakios.max77705.c` | `HAKIOS_EXYNOS_HSI2C`, `HAKIOS_BATTERY` | `max77705=`, `max77705_diag=`, `max77705_fg_s=`, `max77705_haptic=`, `max77705_ipclk=`, `max77705_steps=`, `max77705_usbsw=`, `max77705_wdt=` | built |  |  |  | |
| **`HAKIOS_MAX77779`**<br>the Pixel 10's battery: the fuel gauge and the charger's state of its MAX77779, read over the SPMI bus (lga_spmi=2) and handed to HakiosBattery, the power source iOS reads: max77779=1 one reading in the log; 2 a reading every max77779_s seconds (5). Read only: nothing of the gauge or the charger is written. Not run on a phone | `hakios.max77779.c` | `HAKIOS_LGA_SPMI`, `HAKIOS_BATTERY` | `max77779=`, `max77779_s=` |  |  |  |  | |
| **`HAKIOS_EXYNOS_TMU`**<br>the Galaxy S9's temperatures: the Exynos 9810's TMU (BIG, LITTLE, G3D, ISP), read with each sensor's fuses (tmu=1), published as kern.hakios.temp.* and the POCO's kern.hakios.thermal_* (tmu=2), and the run ended or the phone powered off when a zone or the battery is too hot (tmu=3; tmu_stop=, tmu_batt_stop=, tmu_off=1); the Galaxy S8's the same way, the Exynos 8895's two blocks and its zones' sensors from its SoC's table | `hakios.exynos_tmu.c` | `HAKIOS_EXYNOS_POWEROFF` | `tmu=`, `tmu_batt_stop=`, `tmu_enable=`, `tmu_log=`, `tmu_off=`, `tmu_poll=`, `tmu_stop=`, `tmu_ungate=` | built |  |  |  | |
| **`HAKIOS_EXYNOS_POWEROFF`**<br>the Galaxy S9 powered off: PS_HOLD let go in the Exynos 9810's PMU, for the TMU's tmu_off=1 and for a halt (halt_off=1: the panel blanked first, DCS display-off and sleep-in through DSIM0; halt_off=2: the APM stopped too); the Galaxy S8's the same way, in the Exynos 8895's PMU | `hakios.exynos_poweroff.c` |  | `halt_off=`, `shutdown_watch=` | built |  | built |  | |

## soc

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_EXYNOS_HSI2C`**<br>an Exynos 9810 HSI2C (the I2C master of a USI block), for the Galaxy S9's touch screen and battery (sys/hakios.exynos_hsi2c.h); nothing of its own on the command line | `hakios.exynos_hsi2c.c` |  |  | built |  |  | built | |
| **`HAKIOS_EXYNOS_SPI`**<br>an Exynos 9810 SPI master (the SPI of a USI block), polled, the chip select by hand, for the Galaxy S9's audio codec (sys/hakios.exynos_spi.h); nothing of its own on the command line | `hakios.exynos_spi.c` |  |  | built |  | built | built | |
| **`HAKIOS_EXYNOS_ACPM`**<br>the Exynos 9810's power processor asked through its ACPM firmware: the S2MPS18 PMIC's registers and the clocks' DVFS rates (sys/hakios.exynos_acpm.h), for the Galaxy S9's GPU; nothing of its own on the command line | `hakios.exynos_acpm.c` |  | `bus_log=`, `bus_mask=`, `bus_max=`, `bus_mif_delay=`, `mif_dark=`, `mif_deep=`, `pd_off=` | built |  |  | built | |
| **`HAKIOS_EXYNOS_TEE`**<br>the Galaxy S9's secure OS asked whether it is there (tee_probe=1: the info fastcall on core 0, read only) and started as far as its own state (tee_probe=2: the init call on a static block, the init values, an N-SIQ, the state polled with yields, 30 s at most). tee_probe=3: one MCP round, a harmless TA from the phone's own VENDOR opened and closed. tee_probe=4: Samsung's keymaster TA for one test, an HMAC key's blob in /private/var and an HMAC of a test value; neither has run on a phone. Every answer logged; no daemon, no RPMB, no EFS. Off unless asked, in nobody's default line | `hakios.exynos_tee.c` |  | `tee_probe=` |  |  |  |  | |
| **`HAKIOS_EXYNOS_M3`**<br>the Galaxy S9's big cores (four Exynos M3s): the six CLUSTER1 fields of the PMU that Samsung's kernel writes before it starts any other core, and the cluster's state logged before CPU_ON (m3_prep=N, the first N of 3 steps: read, write, start the M3s; patch 1508 asks it before every CPU_ON) and cohtest=N, a check that the big cluster is coherent with the A55s once started (cached ping-pong, cache maintenance by VA across the clusters, read back through an uncached alias), off by default | `hakios.exynos_m3.c` | `HAKIOS_EXYNOS_ACPM` | `cohtest=`, `cohtest_delay=`, `m3_prep=` |  |  |  |  | |
| **`HAKIOS_SOC_RUNTIME`**<br>pick the SoC's numbers at boot, by its chip id, from every table in socs/: one kernel for many SoCs. Not booted | `hakios.soc_runtime.c` |  |  |  |  |  |  | |
| **`HAKIOS_LGA_CPM`**<br>the Pixel 10's power-management processor (the Tensor G5's CPM) through its pair of mailbox blocks, polled: the one way a driver switches a subsystem's power or a reset or clock inside one ("hakios.lga_cpm.h"). lga_cpm=1 a look, reading only; 2 the queue protocol started and five subsystems' states asked for; 3 the kernel's other drivers may switch through it. The Pixel 10's alone; not run on a phone | `hakios.lga_cpm.c` |  | `lga_cpm=` |  |  |  |  | |
| **`HAKIOS_LGA_GPIO`**<br>the Pixel 10's pads (the Tensor G5's pin controllers), for the kernel's other drivers ("hakios.lga_gpio.h"): lga_gpio=1 pads may be read and the three keys are said once; 2 pads may be driven, and put on another of their functions when a driver asks. The Pixel 10's alone; not run on a phone | `hakios.lga_gpio.c` |  | `lga_gpio=` |  |  |  |  | |
| **`HAKIOS_LGA_PCIE`**<br>the Pixel 10's PCIe ports (Google's glue around a DesignWare core): port 0 the modem, port 1 Wi-Fi, chosen by lga_pcie_port=. lga_pcie=1 a look; 2 the port powered; 3 its PHY started; 4 the link trained; 5 the endpoint found and given its memory ("hakios.lga_pcie.h"). Needs LGA_CPM (lga_cpm=3) and LGA_GPIO (lga_gpio=2). The PHY runs on its ROM's firmware: Google's corrections are not in this repository. Not run on a phone | `hakios.lga_pcie.c` |  | `lga_pcie=`, `lga_pcie_port=` |  |  |  |  | |
| **`HAKIOS_LGA_SPI`**<br>the Pixel 10's SPI buses (the DesignWare SPI master, polled), for the kernel's other drivers ("hakios.lga_spi.h"): lga_spi=1 a look; 2 each known bus powered and 64 bytes sent through its own loopback; 3 drivers may send messages. Bus 15, the modem's boot bus, is the one known so far. Needs LGA_CPM (lga_cpm=3) and LGA_GPIO (lga_gpio=2). Not run on a phone | `hakios.lga_spi.c` |  | `lga_spi=` |  |  |  |  | |
| **`HAKIOS_LGA_I2C`**<br>the Pixel 10's I2C buses (the DesignWare I2C master, polled), for the kernel's other drivers ("hakios.lga_i2c.h"): lga_i2c=1 a look; 2 each known bus powered, its set of pads put on I2C, both lines seen high and the block found; 3 drivers may send messages. Bus 7, the camera flash's and the cameras' power chips', is the one known so far. Needs lga_cpm=3 and lga_gpio=2. Not run on a phone | `hakios.lga_i2c.c` | `HAKIOS_LGA_CPM`, `HAKIOS_LGA_GPIO` | `lga_i2c=` |  |  |  |  | |
| **`HAKIOS_LGA_SPMI`**<br>the Pixel 10's SPMI bus, the wires its power chips hang on (SmartDV's master, polled), for the kernel's other drivers ("hakios.lga_spmi.h"): lga_spmi=1 a look, nothing written; 2 the stock settings written and chips' registers may be read. Read only: there is no command in it that writes to a chip. Not run on a phone | `hakios.lga_spmi.c` |  | `lga_spmi=` |  |  |  |  | |
| **`HAKIOS_TRUSTY`**<br>the link to Trusty, the secure side's operating system on Google's Tensor phones: trusty=1 its build, API and FF-A version said (fast calls only); 2 the link brought up for other drivers' channels to its services; trusty_port=<name> one port asked for. Polled, from the boot CPU. Not run on a phone | `hakios.trusty.c` |  | `trusty=`, `trusty_port=` |  |  |  |  | |
| **`HAKIOS_LGA_GPU`**<br>the Pixel 10's GPU (a PowerVR DXT-48-1536), first steps: lga_gpu=1 a look at its subsystem's state; 2 the GPU powered, its identity and status registers said, its clock checked, and powered off again (needs lga_cpm=3); 3 its service inside Trusty asked whether it is there (needs trusty=2); 4 the phone's own firmware file (/fw/rgx.fw.71.2.2448.1212 on the root) checked and handed to that service. The core is not started yet, nothing is drawn. Not run on a phone | `hakios.lga_gpu.c`<br>`hakios.lga_gpu_service.c` | `HAKIOS_LGA_CPM`, `HAKIOS_TRUSTY` | `lga_gpu=` |  |  |  |  | |

## storage

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_UFS`**<br>the phone's UFS flash: a block device for each GPT partition (ufs=1, ufs=2), and the UFS host controller driven from the kernel (ufs_native=): beside UEFI's (1, the POCO), or its own for the run (4; QEMU's -device ufs, the S9's with ufs_native_soc=exynos9810 as UEFI left it, never reset: on the phone through ufs=3), in steps (ufs_native_step=1 look, 2 the link, 3 NOP OUT, 4 READ CAPACITY, 5 the GPTs; the S9's default 1). Kernel writes are limited to explicit routes: ufs_write=1 to `darwin`, ufs_native_write= to one permitted partition, and Frankel's opt-in filevol path (system_apfs=filevol ufs_native=4 ufs_native_ro=0) to the validated system-file extents in userdata only: see tools/provenance.allow. ufs=3 (the S9's default, seen working on the phone): the loader serves as with ufs=2, and the kernel's own driver takes the controller after a self-test against the loader's reads (LBA 0, the GPTs, three blocks of every partition), falling back to ufs=2 on any difference; every write fenced in the whitelist itself (USERDATA only, with ufs_write=1; never EFS, RADIO, BOOT, the GPTs, LBA 0-5, a boot unit); ufs_native_ro=1 forces all UFS writes off. Synthetic QEMU validates the bounded UFS file write/read-back and out-of-range refusal; the APFS-root userland write/read/unlink integration still needs validation (docs/no-wipe-filevol.md). And a file of one of its ext4 partitions, read only (hakios.ext4.c: the S9's VENDOR, where its Wi-Fi and Bluetooth firmware is, read at run time; tools/ext4-test.py) | `hakios.ufs.c`<br>`hakios.ufshc.c`<br>`hakios.ufs_check.c`<br>`hakios.ufs_data.c`<br>`hakios.ufs_dev.c`<br>`hakios.ufshc_cmd.c`<br>`hakios.ufshc_exynos9810.c`<br>`hakios.ufshc_lga.c`<br>`hakios.ufshc_link.c`<br>`hakios.ufshc_log.c`<br>`hakios.ufshc_own.c`<br>`hakios.ufshc_policy.c`<br>`hakios.ufshc_shared.c`<br>`hakios.ufshc_slot.c`<br>`hakios.ufs_io.c`<br>`hakios.ufs_native.c`<br>`hakios.ufs_own.c`<br>`hakios.ufs_part.c`<br>`hakios.ufs_summary.c`<br>`hakios.ufs_takeover.c`<br>`hakios.ufs_verify.c`<br>`hakios.ext4.c`<br>`hakios.filevol.c` |  | `fps_log=`, `ufs_bench=`, `ufs_check=`, `ufs_native_bench=`, `ufs_native_buffer=`, `ufs_native_cached=`, `ufs_native_check=`, `ufs_native_cold=` and 14 more | built |  | built |  | |
| **`HAKIOS_EXYNOS_SD`**<br>the Galaxy S9's microSD slot (dwmmc2), read only, off by default (sdcard=1 a look, nothing written; sdcard=2 the card's MBR and /dev/disk9, disk9s1 and an external IOMedia for them, only when a loader left the card initialised); Jesvi-iOS's S20 driver moved to the S9 (docs/devices/starlte-microsd.md) | `hakios.exynos_sd.c`<br>`hakios.sdmedia.cpp` |  | `sdcard=` | built | built | built | built | |

## usb

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_USB_GADGET`**<br>a USB device link for phones with a DesignWare DWC3: the kernel's log streamed to a host over a CDC-ACM serial port (/dev/ttyACM0) and a line console back, in steps (usb_gadget=N, 5 for all); the SoC's half is a glue driver (EXYNOS_USB). Device-neutral; descriptors and requests in hakios.usb_acm.h | `hakios.dwc3.c` |  | `devsh=`, `usb_gadget=`, `usb_gadget_clk=`, `usb_gadget_crlf=`, `usb_gadget_drain=`, `usb_gadget_fs=`, `usb_gadget_ldo=`, `usb_gadget_poll=` and 2 more |  |  |  |  | |
| **`HAKIOS_EXYNOS_USB`**<br>the Galaxy S9's USB port, the SoC's half for USB_GADGET: the Exynos 9810's PMU isolation, clocks and USB 2.0 PHY (the BSP's USB 3.1 CAL sequence), the SuperSpeed side held idle; usb_gadget_clk=1, usb_gadget_ldo=1 | `hakios.exynos_usb.c` | `HAKIOS_USB_GADGET`, `HAKIOS_EXYNOS_ACPM` |  |  |  |  |  | |

## virtio

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_VIRTIO_SOUND`**<br>QEMU's virtio sound device as the player of /dev/hakios-audio (virtio_sound=1). QEMU only | `hakios.virtio_sound.c` |  | `virtio_sound=` |  |  | built | built | |
| **`HAKIOS_VIRTIO_INPUT`**<br>QEMU's virtio tablet and keyboard as the touch screen and the buttons (virtio_input=1). QEMU only | `hakios.virtio_input.c` |  | `virtio_input=` |  |  | built | built | |
| **`HAKIOS_VIRTIO_NET`**<br>QEMU's virtio network device as the link behind en0 (virtio_net=1), or on AVF a stream to the Scion app on the virtio socket device (virtio_net_vsock=PORT) | `hakios.virtio_net.c` | `HAKIOS_WIFI_STA` | `virtio_net=`, `virtio_net_ssid=`, `virtio_net_vsock=`, `virtio_net_wifi=` |  |  | built | built | |
| **`HAKIOS_VIRTIO_BLK`**<br>a disk image of the host as /dev/rvblk0 (virtio_blk=1). QEMU only | `hakios.virtio_blk.c` |  | `virtio_blk=`, `virtio_blk_rw=` |  |  | built | built | |

## wifi

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_WIFI`**<br>Wi-Fi of the WCN6750 (wifi=1, wifi_step=N): the DSP that runs the radio's firmware, Linux's ath11k (its object, made by tools/mk-ath11k.sh, is linked in only with this), a station, and the Apple80211 surface Darwin's wifid talks to. Needs fw-wifi/ from the phone | `hakios.wifi.c`<br>`hakios.wlfw.c` | `HAKIOS_QMI`, `HAKIOS_WIFI_STA` | `wifi_again=`, `wifi_ask=`, `wifi_cal=`, `wifi_dirty=`, `wifi_file=`, `wifi_fine=`, `wifi_keep=`, `wifi_listen=` and 13 more |  |  |  | built | |
| **`HAKIOS_WIFI_STA`**<br>the station and the Apple80211 surface Darwin's wifid talks to, over whichever link is below: the WCN6750's (WIFI) or QEMU's virtio network device seen as Wi-Fi (VIRTIO_NET, virtio_net_wifi=1) | `hakios.sta.c`<br>`hakios.apple80211.c`<br>`hakios.wlan.cpp` |  | `sta_rejoin=`, `wifi_noise=`, `wifi_relink=`, `wifi_rssi_probe=` | built | built | built | built | |
| **`HAKIOS_EXYNOS_PCIE`**<br>the Galaxy S9's Wi-Fi, stage 1: the Exynos 9810's PCIe root complex of channel 0 (DesignWare and Samsung's PHY), WLAN_REG_ON and PERST (active low), the link to the BCM4361 and its ID and BARs (wifi_pcie=N, 5 ends stage 1, 6 hands the device to BRCMFMAC's driver); no firmware here (devices/starlte/WIFI.md). The Galaxy S8's (Exynos 8895) from its table: its PHY, windows and pins (scion-greatlte's Note8 port), not yet run on one | `hakios.exynos_pcie.c` |  | `wifi_pcie=`, `wifi_pcie_coherent=`, `wifi_pcie_mmu_bypass=`, `wifi_pcie_mmu_probe=`, `wifi_pcie_tries=`, `wifi_pcie_ungate=` | built |  |  |  | |
| **`HAKIOS_BRCMFMAC`**<br>the Galaxy S9's Wi-Fi, stage 2: Linux's brcmfmac on the BCM4361 (its object, made by tools/mk-brcmfmac.sh, is linked in with this unless WIFI's is), on the device stage 1 hands over (wifi_pcie=6, brcmfmac=N, 8 steps: 4 the firmware's interface, 5 INTx, 6 the phone's address, 7 the station, 8 joining), with WIFI_STA above it (without it there is no station to give Darwin), and the radio unpowered on the way back to the loader. Needs the firmware, NVRAM and CLM of the user's own phone in fw-wifi/ (WIFI.md of starlte) | `hakios.brcmfmac.c` | `HAKIOS_EXYNOS_PCIE` | `brcmfmac=`, `wifi_fw=`, `wifi_mac=`, `wifi_nvram=`, `wifi_psk=`, `wifi_ssid=`, `wifi_vendor=`, `wifi_vendor_part=` | built |  |  |  | |

## aoc (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_AOC`**<br>the Pixel 7a's AoC (audio, sensors): started cold through the GSA's mailbox (gsa-ns 0x17c90000: load, cmd 90) and Trusty's hwmgr.aoc service (start; drivers/aoc has none yet -- lynx_trusty_aoc_cmd is a weak stub), its SysMMU (0x1a090000) windows and both S2MPUs (0x1a0b0000, 0x17c60000) opened first; aoc=1 reads the state and the GSA's chip id, aoc=2 looks for a running control block, aoc=3 does the full load, and aocsound=1 plays Darwin's sound through it (aocplay=N a tone first) | `hakios.lynx_aoc.c` | `HAKIOS_GUARD` |  |  | built |  |  | |

## audio (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_AMP`**<br>the Pixel 7a's speaker amplifiers: two CS35L41s on PERIC0 USI7 SPI (spi@10960000), the left on the controller's own chip select, the right on a GPIO one (gpp22-1); both reset, their OTP boot, device and revision ids, then set up for the AoC's TDM_0 (amp=N; speaker=1 lets lynx_amp_speaker(1) power them up) | `hakios.lynx_amp.c` |  |  |  | built |  |  | |

## bluetooth (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_BT`**<br>the Pixel 7a Bluetooth: WCN6740 on the APM USI1 UART, started by lynxld (lynx_bt=1): the transport of whole H4 packets under BT_HOST, which is iOS's bluetoothd's side; vendor commands are kept from the chip | `hakios.lynx_bt.c` |  |  |  |  |  |  | |

## gpu (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_AKITA_MALI`**<br>gs201's Mali-G710 woken step by step (mali=N): its identity, a reset, the L2's power, the CSF firmware (fw/mali_csffw-r54p3.bin, the phone's own, from fw-gpu/) loaded behind page tables, the MCU started, jobs; mali_keep=1 keeps it on for HakiosGPU, the service with Linux's panthor interface (Mesa's panfrost, panvk) | `hakios.lynx_mali.c`<br>`hakios.lynx_gpu.cpp` |  |  |  | built |  |  | |

## input (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_TOUCH`**<br>the Pixel 7a touch screen: Goodix GT9895 on PERIC1 USI0 SPI, powered and set up by lynxld (lynx_touch=1) | `hakios.lynx_touch.c` |  |  |  | built |  |  | |

## power (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_BATTERY`**<br>the Pixel 7a battery: MAX77759 fuel gauge and charger read on the pads of the PERIC1 USI13 bus (lynx_battery=1) | `hakios.lynx_battery.c` |  |  |  | built |  |  | |

## trusty (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_TRUSTY`**<br>a client of Trusty, the Pixel 7a's secure-world OS (SMC calls, FF-A shared memory, Trusty IPC): the GSA's AoC service is behind it; a look so far (trusty=1): Trusty's version and API, FF-A's version and our endpoint id | `hakios.lynx_trusty.c` |  |  |  | built |  |  | |

## wifi (devices/lynx)

| Driver | Files | Requires | Boot arguments | dreamlte | lynx | qemu | x1slte | |
|---|---|---|---|---|---|---|---|
| **`HAKIOS_LYNX_WIFI`**<br>the Pixel 7a Wi-Fi: the WCN6740 on PCIe RC channel 1 (pcie@14520000), brought up step by step (wifi=N: 1 power/PHY/link, 2 MHI registers, 3 the BHI firmware download of the SBL from fw/amss20.bin with the S2MPU and the PCIe SysMMU opened 1:1 under its buffer, 4 the MHI RESET->READY transition); nothing is written to the chip's bar unless the link reached L0 | `hakios.lynx_wifi.c` |  |  |  | built |  |  | |

The columns on the right are the devices' defconfigs: "built" means that defconfig builds the driver in, on the XNU base of the device's OS profile (a driver's `bases` in its `conf`; [One tree, two XNU bases](../two-bases.md)).
