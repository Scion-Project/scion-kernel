# Reading daemon logs on the iOS 27 root

On the Pixel 10's root `logd` runs, and a root that may be written keeps its log, as an iPhone does. After the run, on a Mac:

```
cp -c ROOT.img CLONE.img; mkdir -p /tmp/r
hdiutil attach -nomount -owners off -imagekey diskimage-class=CRawDiskImage CLONE.img    # says /dev/diskN
mount -t hfs -o nobrowse,noowners /dev/diskN /tmp/r
python3 tools/ios27/oslog/root-logarchive.py /tmp/r run.logarchive && log show --archive run.logarchive --info > run.txt
```

A clone, writable: a read-only attach fails while the volume's journal waits for its replay.
`/Library/Preferences/Logging/com.apple.system.logging.plist` with `Enable-Private-Data` true, on a test root only, shows what is
otherwise `<private>`. With `ufs_root=ram:` (writes kept in RAM) the log is gone with the run.

`logd` is off on Scion's S9 roots, so there `log stream`/`log show` have nothing to read and a daemon's
`os_log` messages go nowhere. These are the ways to see them, from least to most effort.

## 1. A running job, no root change: `joblog`

`tools/ios27/oslog/joblog.c` (own code). It restarts one launchd job with its `os_log` going to a file:

```
joblog on  com.apple.fileindexerd      # restart it with logging; log in /private/var/local/oslog/com.apple.fileindexerd.log
joblog off com.apple.fileindexerd      # restart it as it was (or leave it stopped if it was not enabled)
joblog plist com.apple.homed           # print the job description, where it was found, and any launchctl override
joblog on com.apple.fseventsd -n       # print the launchctl commands only
```

How it works: `libsystem_trace` prints every `os_log` message of a process whose environment has
`OS_ACTIVITY_DT_MODE=YES` to that process's stderr, one line per message
(`date process[pid:tid] [subsystem:category] text`, default level and up). launchd passes a job's
`EnvironmentVariables` through (it drops only `DYLD_*`). `joblog` takes the job's description from
`/System/Library/xpc/launchd.plist` (enabled jobs), `/System/Library/xpc/launchd-disabled.plist` (jobs a
Scion root keeps off) or `/System/Library/LaunchDaemons/LABEL.plist`, saves it to
`/private/var/local/oslog/jobs/LABEL.plist`, adds the variable and `StandardErrorPath`/`StandardOutPath`,
boots the running job out (from `system/` or `user/foreground/`, waiting until it is gone), then
bootstraps the copy into `system/` and kickstarts it. A job disabled by a launchctl override
(`/private/var/db/com.apple.xpc.launchd/disabled.plist`) is refused, because launchd would not load it;
`launchctl enable system/LABEL` lifts the override (and it stays lifted across reboots). Nothing on the root changes; a reboot restores every
job. A disabled job can be run this way for a test, which is how a stop-gap daemon is looked at without a
root rebuild.

Build on the Mac and copy to the phone (`/usr/local/bin/joblog`); it needs `/var/jb/usr/bin/launchctl`:

```
xcrun -sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -Wall -framework CoreFoundation \
    -o joblog tools/ios27/oslog/joblog.c && codesign -f -s - joblog
```

Example (fileindexerd, which exits at once after start):

```
... fileindexerd: failed to subscribe to events in .../File Provider Storage with NSError: ... Code=19
... fileindexerd: Fatal error: Failed to init after preparing dependencies: Error Domain=NSPOSIXErrorDomain Code=19
```

Limits: only the job's own process (not XPC services it starts); a job that is restarted runs as a fresh
process, so this does not catch what happened at boot (use 2).

## 2. From boot: `starlte-job-log.py`

Same variable, written into an attached root's `launchd.plist`, for jobs whose boot-time messages matter:

```
tools/ios27/starlte-job-log.py /Volumes/IOSROOT com.apple.homed com.apple.locationd       # on
tools/ios27/starlte-job-log.py /Volumes/IOSROOT com.apple.homed com.apple.locationd --off # off
```

Logs go to `/private/var/tmp/<last label component>.log`. Take it out again before a root is shipped.

## 3. Processes with an injected library: `oslog-clients`

Processes that already get `sbmtlc.dylib` through `kern.exec_inject` (SpringBoard, PosterBoard, ...) can
log without a restart of their job: list the process name in `/private/var/local/oslog-clients` and its
messages are written to `/private/var/local/oslog/<name>.log` (see METAL.md, VOLUME.md).

## 4. Below the log: the kernel's syscall trace

When the messages say nothing useful (or the process dies before it logs), the kernel can print what
the process asks of it, on the console log (boot args, `bsd/dev/arm/systemcalls.c`):

- `sweettracename=<p_comm> sweettrace=N`: the first N syscalls of every process with that name, with
  arguments and results, and its failing calls with the path (capped);
- `sweeteacces=1`: every process's filesystem calls that fail with EACCES or EPERM, with the path (first 300).

Both are off by default and cost a boot; use 1 first.
