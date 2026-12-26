# Galaxy S9: changing a program on the running phone, without flashing

Building an image, going to TWRP, flashing and starting again takes minutes for every small change. On this branch a user space
program can be replaced while iOS runs, over the USB cable, in seconds. Used on an SM-G960F for the work on `telephonyd`
(Settings, the mobile data list, network selection).

> **Development only.** With `devsh=1`, whoever holds the USB cable runs programs on the phone as root. Leave it out of any
> image for daily use. Nothing listens on a network.

## What can be replaced

| | without flashing |
|---|---|
| `telephonyd` | yes: it looks for a newer copy of itself when it starts |
| a program of your own, a test tool | yes: put on the phone and started with `run` |
| the SpringBoard library (`inject_sb.c`: the call screen, the status bar) | not yet: needs an image |
| the kernel and its drivers | no: needs an image |

## How to

1. Boot an image with `devsh=1` once.
2. Build only the program, with its line from `userland/build.sh`. For `telephonyd`:

```sh
source ./xnu-env.sh && cd userland
xnu-clang -arch arm64 -isysroot ${THEOS:-$HOME/theos}/sdks/iPhoneOS16.5.sdk -O1 -fobjc-arc -framework Foundation \
	-framework CoreTelephony -o obj/telephonyd src/telephonyd.m
```

3. From Windows, with no other program holding the console's port:

```powershell
.\tools\starlte-push.ps1 -Port COM7 -File telephonyd -Kill telephonyd
.\tools\starlte-push.ps1 -Port COM7 -Sh 'kill Preferences 9'     # after telephonyd: Settings may wait for the old one
.\tools\starlte-push.ps1 -Port COM7 -File mytest -Sh 'run /private/var/db/hakios-dev/mytest'
.\tools\starlte-push.ps1 -Port COM7 -Sh 'ls','ps telephonyd'
```

4. **Back to the image's own copy:** `-Sh 'rm telephonyd','kill telephonyd 9'`. Do this before you flash a new image, or the old
   copy goes on being used, without `devsh=1` too: it is in `/private/var` and stays there.

## How it works

`put N` on the console takes N raw bytes (4 MB at most) into the kernel (`drivers/usb/function/hakios.usb_devsh.c`) and answers
with their FNV-1a sum, which the script compares. `hakdevd` (`userland/src/hakdevd.c`, root, does nothing without `devsh=1`)
writes them to `/private/var/db/hakios-dev/NAME`. Ending the program makes launchd start it again, and it runs the copy. Ended twice
within some seconds, it comes back only after about ten: launchd holds back a job that ends too soon.

To give another program of ours the same: at the start of `main()`, `execv()` the copy in that directory if there is one, as
`userland/src/telephonyd.m` does. The verbs: `save`, `rm`, `ls`, `kill NAME [SIG]`, `ps [WORD]`, `run PATH ARGS`.
