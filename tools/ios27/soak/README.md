# A long run of iOS, and what grows in it

Hours of use under QEMU, written down so that two kernels can be compared. Three parts:

| File | Where it runs | What it does |
|---|---|---|
| `soakd.c`, `regions.c`, `openfiles.c`, `build.sh` | in the system | every 60 s prints the numbers of the system and of every process to the console, so they are in the serial log between the kernel's own lines |
| `../../../qemu/soak.py` | on the host | uses the system by touch: opens and closes every app, scrolls, types, Control Centre, Notification Centre, App Library, switcher, lock and unlock; writes `marks.jsonl` and pictures |
| `soak-report.py` | on the host | reads the serial log and the marks: what grows and by how much an hour, what crashed or was started again and again, which log lines there are most of, clock drift |

## A run

`soakd` is started by the root's own `com.herolte.autorun` job (`/private/var/herolte/autorun`, as root, once at the start):

```sh
tools/ios27/soak/build.sh soakd                        # on a Mac with Xcode; arm64e, signed ad hoc
# copy it to private/var/herolte/autorun of a clone of the root, mode 755, and start the system as usual
python3 qemu/soak.py RUNDIR 21600                      # six hours; RUNDIR holds QEMU's "qmp" socket and the log "log"
tools/ios27/soak/soak-report.py RUNDIR/log RUNDIR/marks.jsonl --from 20
```

`--from 20` leaves the first 20 minutes out of the growth: a start fills caches, and that is not a leak.

### With a slow clock

A Mac emulates eight cores at a fraction of a phone's speed, so whatever iOS gives a number of seconds for comes too late: extensions are killed
at the check-in, services at their first answer. `QEMU_SLOW=N` of the loader's `shim/qemu-test.sh` (scion-soc-lga) lets the system's clock run N
times slower than the wall's; each time limit then has N times the work done in it. `soak.py --slow N` waits accordingly. What still fails
with N at 4 to 8 is worth a look, what no longer does was the emulator. When the Mac has other work, `cpus=3` in the boot arguments does more
than eight: cores that wait for each other's locks burn what the others need.

## The lines of the log

Memory is in MB in `SOAK T`, in KB elsewhere; a round is one reading.

| Line | Fields |
|---|---|
| `SOAK T` | uptime, calendar time, free, active, inactive, wired, compressor, zones, open files, vnodes |
| `SOAK S`, `SOAK O` | `kern.hakios.sweetsurf` (surfaces) and `kern.hakios.overlay` (writes held in memory) as they are |
| `SOAK P` | pid, parent, footprint, threads, open files, Mach ports, processor seconds, state and priority of the first thread (R runs or wants to, S stopped, W waits, U waits in the kernel; H before it: the whole process is suspended), jetsam band and limit in MB, jetsam coalition (to the scheduler its threads are one group), name |
| `SOAK M` | after a process that has 70 % of its jetsam limit: pid, KB, what fills it (a file's private pages, or the tag malloc and others ask with) |
| `SOAK F` | every fifth round, after a process with 200 open files or more: pid, how many, in which directory (or socket, kqueue, pipe) |
| `SOAK Z`, `SOAK W`, `SOAK C` | every tenth round: zones, wired memory by owner, IOKit objects by class |
| `SOAK E` | the end of a round |

## Reading it

- Emulation is ten to fifty times slower than a phone. A process killed by a time limit (check-in, watchdog, RPC) is only a bug of ours
  when it stood still: compare its processor seconds with the limit, its state, and see where its threads were.
- Growth counts when it goes on for hours at the same rate. A Theil-Sen slope (the median of all pairs) is not moved by one large app.
- `ufs_root=ios` writes to the clone of the root, `ufs_root=ram:ios` to memory, as on the phone: only the second one shows how much of it a day
  of writes takes.
