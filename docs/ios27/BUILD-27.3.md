# Build iOS 27.3 for the Galaxy S9: the short page

This is the one page to read first if you want iOS **27.3** (build **24C69**) on a Galaxy S9 (SM-G960F). It is the same
build as [iOS 27 on a Galaxy S9: build it and install it yourself](INSTALL-S9.md), which is written for 27.2.1 (24B156,
still the default build), with one thing added to every step: **`IOS27_BUILD=24C69`**. That page has the explanations,
what works and the known problems; this one has the commands in order and what is different for 27.3.

**It erases the phone's Android data.** Nothing of Apple's is in this repository: you build from your own restore image,
and what you build is yours alone, not to be shared.

## Where 27.3 stands (20 December 2026)

- 24C69 is a **candidate** build (`tools/ios27/builds/24C69.conf`); `tools/ios27/builds/DEFAULT` is still 24B156. Without
  `IOS27_BUILD=24C69` every tool builds 27.2.1 and refuses a 27.3 restore image.
- It has started on a phone: the first boot was on a test phone on 19 December 2026. That root was built on the project's
  Mac mini from its private layout, not by running this page from a fresh clone. **Nobody has run these commands end to
  end for 24C69 yet.** If a step stops, the message and the step are worth an issue.
- The kernel is the same one for 27.2.1 and 27.3 (`profiles/ios-27.conf`). The pieces that belong to a build are in the
  tree for 24C69: the five cache patch words (`tools/ios27/s9/patches-24C69.txt`) and the compositor's QuartzCore table
  (`tools/ios27/builds/24C69-sbca.txt`).
- Known on 27.3: Wi-Fi's address arrives about five and a half minutes after boot (pull request #921). Apple ID and the
  App Store are being worked on ([APPLE-SERVICES.md](APPLE-SERVICES.md)) and do not work yet.

## 0. Check the Mac first

    export IOS27_BUILD=24C69
    export DEVELOPER_DIR=/Applications/Xcode_16.4.app/Contents/Developer
    export KDKROOT=$HOME/kdk/KDK_26.5_25F71.kdk
    python3 -m venv venv && venv/bin/pip install numpy ziglang && export PY=$PWD/venv/bin/python
    git clone https://github.com/Scion-Project/scion-kernel.git && cd scion-kernel
    python3 tools/hakios-device.py sync starlte
    tools/ios27/s9/doctor.sh ~/Downloads/iPhone12,1_27.3_24C69_Restore.ipsw

`doctor.sh` reads only. It prints one line for each thing the build needs (Xcode 16.4, the Kernel Debug Kit, the tools,
the Python environment, the disk, the S9's firmware, your restore image against `24C69.conf`) and, for each one that is
missing, what stops without it and how to get it. Go on when it says `no FAIL`. `DOCTOR_HASH=1` also checks the restore
image's SHA-256.

What you need is the table in [INSTALL-S9.md](INSTALL-S9.md#what-you-need), with the restore image
`iPhone12,1_27.3_24C69_Restore.ipsw` (11 113 171 918 bytes) in place of the 27.2.1 one, and about 110 GB free.

The S9's vendor firmware (Wi-Fi, Bluetooth, the sensor hub and the rest) comes with `hakios-device.py sync starlte`: since
20 December 2026 the files are in the device repository, and the build downloads nothing for them.

## 1 to 6. The commands

Each line is the one [INSTALL-S9.md](INSTALL-S9.md) explains in the section of the same number. `$SERIAL` is your phone's
serial as `adb devices` prints it, with the phone in TWRP.

    # 1. the kernel (about 5 minutes); the same for 27.2.1 and 27.3
    OS_PROFILE=ios-27 make kernel JOBS=4

    # 2. your inputs from the restore image (about 15 minutes)
    tools/ios27/s9/fetch-apple-inputs.sh ~/Downloads/iPhone12,1_27.3_24C69_Restore.ipsw inputs

    # 3. the loader and the boot image
    tools/ios27/s9/build-loader.sh
    tools/ios27/s9/flash.sh $SERIAL pull-template inputs/recovery.img
    tools/ios27/s9/flash.sh $SERIAL backup-boot  inputs/android-boot.img     # keep this file: it is how Android boots
    tools/ios27/s9/make-boot-image.sh --kernel hakios-kernel --donor-adt inputs/n104ap.adt --template inputs/recovery.img

    # 4. the userland the root needs (the compositor's libraries; 20 minutes to hours)
    tools/ios27/s9/build-overlay.sh inputs overlay

    # 5. the root image (about an hour)
    hdiutil attach -readonly -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint /tmp/sysos inputs/systemos.dmg
    tools/ios27/s9/prepare-root-inputs.sh /tmp/sysos/System/Library/Caches/com.apple.dyld overlay
    hdiutil detach /tmp/sysos
    sudo IOS27_BUILD=24C69 PY=$PY DEVELOPER_DIR=$DEVELOPER_DIR tools/ios27/s9/build-root.sh inputs

    # 3 again: the boot image must name the libraries the root build recorded
    tools/ios27/s9/make-boot-image.sh --kernel hakios-kernel --donor-adt inputs/n104ap.adt --template inputs/recovery.img

    # 6. install (about half an hour); the phone in TWRP
    tools/ios27/s9/flash.sh $SERIAL info
    tools/ios27/s9/flash.sh $SERIAL root tools/ios27/fullroot/out/root-full.img   # asks for the word ERASE
    tools/ios27/s9/flash.sh $SERIAL boot out/xnu-boot-ios27.img reboot

## What is different from 27.2.1, and what bites

- **`sudo` drops your environment.** Name `IOS27_BUILD=24C69` on `sudo`'s own line, with `PY` and `DEVELOPER_DIR`, as
  above. Without it `build-root.sh` takes the build `fetch-apple-inputs.sh` recorded in `inputs/SOURCE.txt`, which is
  right when the inputs are 24C69's, and it refuses a mixture of builds rather than build one.
- **One build per directory.** `inputs/`, `overlay/` and the private directory `prepare-root-inputs.sh` makes each belong to the build they
  were made for. Coming from a 27.2.1 build, use new directories (or remove the old ones): `prepare-root-inputs.sh`
  and `build-root.sh` refuse a mixture, and a compositor library built for 24B156 on a 24C69 root leaves the screen
  black (`tools/ios27/fullroot/check-root.sh` names that case).
- **Features that are left out without stopping the build.** The root build's feature steps
  (`tools/ios27/fullroot/steps.d/`) skip with one line when something only your Mac can supply is missing, and the root
  is then built without that feature. `STRICT=1` on `sudo`'s line makes a failed feature stop the build instead. One
  step says nothing: without `go` on `PATH`, `88-appstore.sh` leaves the App Store's signer out, or keeps an older one
  from `build/cache`. `doctor.sh` warns about it.
- **The warm Metal shader cache is per build.** A cache made on a 27.2.1 root is not used on a 27.3 one
  ([NATIVE-METAL.md](NATIVE-METAL.md)); without one the first opening of Control Centre compiles its pipelines and stalls
  for some seconds.
- **Getting back** is the same: [INSTALL-S9.md, "Getting back"](INSTALL-S9.md#getting-back).

## More

- [INSTALL-S9.md](INSTALL-S9.md): every step explained, what works, known problems.
- [UPDATING-IOS.md](UPDATING-IOS.md): how a new iOS build is brought up, and what `tools/ios27/builds/` holds.
- [FULLROOT.md](FULLROOT.md): the root build's steps and the daemon policy.
