<!-- Made by tools/docs-gen.py from devices/x1slte/device.conf. Do not edit: change that, then run tools/docs-gen.py. -->


# Galaxy S20 (x1slte) (`x1slte`)

| | |
|---|---|
| Vendor | Samsung |
| SoC | `exynos990` |
| Configuration | `make x1slte_defconfig` |
| Maintainer | Scion (no phone; Jesvi-iOS's author has not been asked to maintain it here) |
| Repository | [`devices/x1slte/`](https://github.com/Scion-Project/scion-kernel/tree/main/devices/x1slte) |
| Original port by | jesvi-eulah, on the HakiOS authors' kernel, github.com/jesvi-eulah/Jesvi-iOS@1b184e5b (APSL-2.0 (kernel files), MIT (device layer, docs)) |

## What works

| Part | State | |
|---|---|---|
| display | works | FHD+ up to 120 Hz (real ProMotion), factory brightness, auto-brightness, AOD (off by default) |
| touch | works | multitouch, pocket rejection on the lock screen |
| buttons | works | power, volume |
| cpu | works | Samsung's DVFS tables; idle on small cores with the screen off |
| gpu | works | Metal on the Mali-G77; OpenGL ES games through Mesa (named apps) |
| storage | works | system in super, all of userdata as HFS+ (TurboWrite on) |
| audio | works | speaker, earpiece, microphone; video and calls with sound |
| battery | works | MAX77705 charging and gauge; 9 V fast charge untested |
| haptic | works | vibration (haptic=5), strength haptic_max_pct |
| camera | works | front + three rear lenses by zoom, photo and video, autofocus on the main lens |
| torch | works | flash LED |
| wifi | works | 2.4 and 5 GHz |
| bluetooth | works | A2DP audio verified (Galaxy Buds2 Pro) |
| cellular | works | 4G data, VoLTE calls both ways, SMS in Messages |
| network | works | USB networking (CDC-ECM), Finder/usbmux file access |
| thermal | works | kernel throttling and thermal steps |
| usb | works | serial console, networking, Finder |
| sensors | works | accelerometer, gyro, compass, proximity, light; GPS partial (real fixes host-assisted, Core Location on the phone alone pending); fingerprint missing |

The state is what the original port reported seeing on this device, written down in `devices/x1slte/device.conf`; Scion has not run this device yet. A part the table does not name has not been looked at.
