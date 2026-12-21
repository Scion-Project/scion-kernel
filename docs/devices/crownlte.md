<!-- Made by tools/docs-gen.py from devices/crownlte/device.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Galaxy Note9 (`crownlte`)

| | |
|---|---|
| Vendor | Samsung |
| SoC | `exynos9810` |
| Configuration | `make crownlte_defconfig` |
| Maintainer | Scion (README.md) |
| Repository | [scion-crownlte](https://github.com/Scion-Project/scion-crownlte) |
| Original port by | original port by cooblg, on Scion's kernel, github.com/cooblg/scion-kernel@f75fcb45 (branch note9) (APSL-2.0 (drivers/), MIT (the rest), as the tree it is on) |

## What works

| Part | State | |
|---|---|---|
| display | partly | 1440 x 2960 through the DECON and the S6E3HA8 "crown" panel, brightness slider, the screen off and on by the side button (cooblg's port: its panel's own wake sequence -- reset held low asleep, the clock lane at LP-11 before the reset, Samsung's whole init, up to three retries -- is still in his branch, not in Scion's hakios.s6e3ha8.c) |
| cpu | works | all eight cores (cooblg's port): the A55s and the M3s (m3_prep=3), cpufreq and the governor; with the screen dark the M3s taken off (the fork's sleep_cores=) and MIF and INT lowered (mif_dark=2), now Scion's defaults on every 9810 phone |
| touch | partly | the S6SY761-family sec_ts chip as on the S9 (s6sy761=1), palm rejection near the S Pen (cooblg's port); the S Pen's Wacom W9018 with pressure works in his branch, its driver (hakios.w9018.c) is not in Scion yet |
| buttons | works | side, volume, Bixby as Home (exynos_keys=1; cooblg's port) |
| storage | works | UFS, /private/var kept in USERDATA (HFS+), Sileo (cooblg's port) |
| gpu | works | Mali-G72 MP18 (mali=N), OpenGL ES through Panfrost; Metal through the Vulkan path in apps (cooblg's port; his Mali work, Scion |
| audio | works | the speakers (MAX98512) and the microphone (CS47L93) (cooblg's port) |
| battery | works | the MAX77705's gauge and charger, this phone's 4000 mAh battery (max77705=1); 10 W charging (cooblg's port; in Scion: the charger guard, max77705_chg=2, which on this phone also asks a fast charger for 9 V unless max77705_afc=0) |
| wifi | works | BCM4361 on PCIe channel 0 as on the S9 (cooblg's port; its screen-off savings, Scion |
| bluetooth | works | on and off from Settings and Control Centre, pairing, A2DP (cooblg's port; its userland hooks are in his branch) |
| cellular | no |  |
| haptic | works | the MAX77705's haptic block and PWM channel 1 (max77705_haptic=1), at the S9's strength (at most 70 % duty; Samsung drives this motor harder): felt on an SM-N960F and an SM-N960N (scion-crownlte |
| thermal | no | the TMU (tmu=N), the same SoC; the CPU governor's limits (cpufreq_gov=1): not seen on a Note9 |
| camera | partly | rear wide (S5K2L3), rear tele (S5K3M3) and front (S5K3H1) through the S9+'s driver (hakios.exynos_camera_star2.c), slow software autofocus; video recorded with the MFC's H.264 encoder, its sound breaks up (cooblg's port; the encoder is in his branch) |
| torch | no | the S2MPB02's flash block, as on the S9 (torch=N): not seen on a Note9 |
| usb | no | USB serial log and console (usb_gadget=5 max77705_usbsw=1), the same PHY and MUIC: not seen on a Note9 |

The state is what the original port reported seeing on this device, written down in `devices/crownlte/device.conf`; Scion has not run this device yet. A part the table does not name has not been looked at.
