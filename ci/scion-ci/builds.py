"""scion-ci build jobs (the Mac mini only): does main actually BUILD?

  build/kernel-s9-ios27   the S9 iOS 27 kernel (OS_PROFILE=ios-27 make kernel), as the integrator builds it
  build/kernel-p10-ios27  the Pixel 10's iOS 27 kernel (MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel), then started in QEMU
                          through the phone's own chain to process 1 (qemu/frankel-ios27-gate.sh): it stopped compiling on
                          20 Dec 2026 and nobody saw, because nothing built it
  build/metal-bundle      StarbiteMetal.bundle with the native driver (build-host.sh, rust.sh, bridge.sh, mk-panvk27.sh,
                          NATIVE_METAL=1 mk-bundle27.sh)
  build/ksyntax-s9-ios16  the S9's ios-16.5 kernel, for its compile pack only (low priority: last, at most every 6 hours)
  build/ksyntax-s8-ios16  the same for the S8 (dreamlte)

Run on main's new heads (one build per job per head; a head that moved on before its build is "superseded").
Each posts its own commit status and keeps only the last good artefact with its sha256 under ~/scion-ci/artefacts/<job>/.
Toolchains: Xcode 16.4 and KDK 26.5 are used read-only from ~/s9/stable (SCION_STABLE, or SCION_DEVELOPER_DIR and
SCION_KDKROOT; tools/ios27/s9/stable-inputs.sh); nothing under ~/s9 is written.
A build is not started while an agent's build runs on the mini (busy: pending "waiting for an agent's build", retried
at the next pass); builds run under nice 15 with background I/O priority.
"""
import datetime as dt
import glob
import hashlib
import json
import os
import shutil
import subprocess
import time

# Xcode 16.4 and the KDK 26.5 from the build Mac's own inputs directory, not an agent's scratch space (the old
# ~/s9/agents/s9-phone-ios27 was removed with a cleanup on 12 Dec 2026): tools/ios27/s9/stable-inputs.sh's layout
STABLE = os.path.expanduser(os.environ.get("SCION_STABLE", "~/s9/stable"))
DEVELOPER_DIR = os.environ.get("SCION_DEVELOPER_DIR", STABLE + "/xcode-16.4/Xcode.app/Contents/Developer")
KDKROOT = os.environ.get("SCION_KDKROOT", STABLE + "/kdk/KDK_26.5_25F71.kdk")

KERNEL = r'''
set -eo pipefail
export PATH=/opt/homebrew/bin:$HOME/s9/prefix/bin:/usr/bin:/bin:/usr/sbin:/sbin
export DEVELOPER_DIR="$DEVELOPER_DIR" KDKROOT="$KDKROOT"
cd "$SRC"
grep fork_commit profiles/ios-27.conf
if ! OS_PROFILE=ios-27 make kernel JOBS=4 2>&1 | tee "$OUT.klog"; then
	# the profile's xnu tree moved since the build dir was made: the recipe asks for FRESH=1
	grep -q 'run with FRESH=1' "$OUT.klog" || exit 2
	echo "== the xnu tree changed: again with FRESH=1"
	FRESH=1 OS_PROFILE=ios-27 make kernel JOBS=4
fi
rm -f "$OUT.klog"
ls -la hakios-kernel
mkdir -p "$OUT" && cp hakios-kernel "$OUT/hakios-kernel"
# the compile pack for scion-ci/check-linux (tools/ios27/ksyntax.py): each unit's arguments and the headers it reads, so the
# VPS compiles a pull request's kernel files before the merge; a failure here does not fail the kernel's build
if [ -f tools/ios27/ksyntax.py ]; then
	python3 tools/ios27/ksyntax.py pack --base build/dxb-12377 --tree xnu --obj build/xnu-ios.obj/DEVELOPMENT_ARM64_STARLTE \
		--objroot build --profile ios-27 --device starlte -o "$OUT/ksyntax/starlte-ios-27.tgz" --jobs 3 ||
		{ echo "== ksyntax pack failed (check-linux keeps the last one)"; rm -rf "$OUT/ksyntax"; }
fi
'''

# The Pixel 10's kernel from the same tree (another machine configuration of it: its objects go to their own directory,
# the S9's stay), then the gate: the kernel through the Tensor G5's shim and xnuloader in QEMU, to process 1 off QEMU's UFS
# device. The loader's identity comes from the build Mac's own inputs ($ADT, tools/ios27/s9/stable-inputs.sh's layout) and
# stays in the worktree, which is cleaned after the job; only the kernel is kept.
KERNEL_P10 = r'''
set -eo pipefail
export PATH=/opt/homebrew/bin:$HOME/s9/prefix/bin:/usr/bin:/bin:/usr/sbin:/sbin
export DEVELOPER_DIR="$DEVELOPER_DIR" KDKROOT="$KDKROOT"
cd "$SRC"
grep fork_commit profiles/ios-27.conf
if ! MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel JOBS=4 2>&1 | tee "$OUT.klog"; then
	grep -q 'run with FRESH=1' "$OUT.klog" || exit 2
	echo "== the xnu tree changed: again with FRESH=1"
	FRESH=1 MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel JOBS=4
fi
rm -f "$OUT.klog"
ls -la hakios-kernel
mkdir -p "$OUT" && cp hakios-kernel "$OUT/hakios-kernel"
echo "== the gate: does it start? (qemu/frankel-ios27-gate.sh)"
[ -f "$ADT" ] || { echo "no $ADT: the loader cannot be made, so the kernel cannot be started"; exit 3; }
bash qemu/frankel-ios27-gate.sh "$OUT/hakios-kernel" || { tail -n 60 out-frankel-gate/panic.log out-frankel-gate/timed.log 2>/dev/null; exit 4; }
'''

# A device's ios-16.5 kernel (xnu-8796 with Scion's drivers), built only for its compile pack: check-linux compiles a pull
# request's kernel files against it (the 16.5 kernels are the ones the overnight compile breaks reached: #917 the S9's,
# #915 the S8's). Low priority: the last jobs, each at most every 6 hours (KSYN16_EVERY), so the ios-27 builds are not held
# up behind them. $DEV is the device.
# The host's own toolchain (xnu-deps/setup.sh builds macOS host tools: Xcode 16.4's ld cannot read the macOS 27 SDK).
KSYN16 = r'''
set -eo pipefail
unset DEVELOPER_DIR SDKROOT
export PATH=/opt/homebrew/bin:$HOME/s9/prefix/bin:/usr/bin:/bin:/usr/sbin:/sbin
cd "$SRC"
[ -d "devices/$DEV" ] || python3 tools/hakios-device.py sync "$DEV"
OS_PROFILE=ios-16.5 make "${DEV}_defconfig"
OS_PROFILE=ios-16.5 make kernel JOBS=4
# the compile database: XNU's make again with BUILD_JSON_COMPILATION_DATABASE=1 (every unit's command, nothing rebuilt)
x=$(ls -d xnu-src/xnu-8796* | head -1)
OS_PROFILE=ios-16.5 ./xnu-build.sh -k BUILD_JSON_COMPILATION_DATABASE=1 JOBS=4 >/dev/null 2>&1 || true
db=$(ls -t "$x"/BUILD/obj/DEVELOPMENT_ARM64_*/compile_commands.json | head -1)
obj=${db#$x/}; obj=${obj%/compile_commands.json}
echo "== compile database $db"
PATH=$PWD/xnu-deps/host/bin:$PATH python3 tools/ios27/ksyntax.py pack --base "$x" --tree . --obj "$obj" --objroot BUILD \
	--profile ios-16.5 --device "$DEV" --target arm64-apple-ios16.5 -o "$OUT/ksyntax/$DEV-ios-16.5.tgz" --jobs 3
'''

METAL = r'''
set -eo pipefail
export DEVELOPER_DIR="$DEVELOPER_DIR"
export W=$HOME/scion-ci/builds/metal27
mkdir -p "$W"
cd "$SRC"
if [ ! -x "$W/venv/bin/meson" ]; then
	/opt/homebrew/bin/python3.14 -m venv "$W/venv"
	"$W/venv/bin/pip" install -q 'meson>=1.4' mako pyyaml packaging
fi
export PATH=$W/venv/bin:/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin
d_host=$(shasum -a 256 tools/ios27/metal/build-host.sh | cut -c1-16)
if [ ! -f "$W/host/.scion-ci-$d_host" ]; then
	# host tools are macOS binaries: the system's own toolchain and SDK, not the iOS Xcode 16.4 (whose ld cannot read the macOS 27 SDK)
	echo "== build-host.sh (once per its digest $d_host)"; env -u DEVELOPER_DIR -u SDKROOT bash tools/ios27/metal/build-host.sh || {
		# the script sends cmake and ninja output to /dev/null: show why it stopped
		echo "== build-host.sh failed; first errors:"
		for b in b-hdr b-tools b-tr; do [ -f "$W/src/$b/build.ninja" ] && (cd "$W/src" && env -u DEVELOPER_DIR ninja -C $b 2>&1 | grep -m4 -E 'error:|FAILED' || true) ; done
		exit 1; }; touch "$W/host/.scion-ci-$d_host"
fi
[ -x "$W/rust/cargo/bin/rustc" ] || { echo "== rust.sh"; env -u DEVELOPER_DIR bash tools/ios27/metal/rust.sh; }
# the bridge's digest: its build scripts and every file under tools/ios27/metal2/bridge (the Rust/C sources and their patches:
# a descriptor layout changed there must rebuild it, or the frontend links against the old one)
d_br=$(cat tools/ios27/metal/bridge.sh tools/ios27/metal2/build-m2v-bridge.sh $(git ls-files tools/ios27/metal2/bridge | sort) 2>/dev/null | shasum -a 256 | cut -c1-16)
if [ ! -f "$W/bridge-$d_br/libnative_metal_bridge.a" ]; then
	echo "== bridge.sh (digest $d_br)"; bash tools/ios27/metal/bridge.sh
	rm -rf "$W"/bridge-*; mkdir -p "$W/bridge-$d_br"
	cp build/m2v-bridge/ios/libnative_metal_bridge.a "$W/bridge-$d_br/"
fi
echo "== mk-panvk27.sh"
# The CI's Mesa tree is its own: when the tree was patched with another PATCHES set (another branch's patches),
# mk-panvk27 refuses it; remove that tree (only inside $W) and build once more from this commit's patches.
if ! bash tools/ios27/metal/mk-panvk27.sh 2>&1 | tee "$W/mk-panvk27.log"; then
	stale=$(sed -n 's/^mk-panvk27: \(.*\) was patched with another PATCHES set.*/\1/p' "$W/mk-panvk27.log" | head -1)
	case "$stale" in
	"$W"/*) echo "== mk-panvk27.sh: $stale was made from other patches; removed, building again"; rm -rf "$stale"
		bash tools/ios27/metal/mk-panvk27.sh ;;
	*) exit 1 ;;
	esac
fi
echo "== mk-bundle27.sh (NATIVE_METAL=1)"
BRIDGE="$W/bridge-$d_br/libnative_metal_bridge.a" NATIVE_METAL=1 sh tools/ios27/metal/mk-bundle27.sh
codesign -v --strict "$W/stage/StarbiteMetal.bundle"
echo "== mk-pvr-metal.sh (the Pixel 10's driver: it has to build and link, and goes into nothing)"
SCION_ARCH=arm64e SCION_PAGE_SIZE=16384 sh tools/ios27/metal2/mk-pvr-metal.sh
rm -f "$W/stage/libpvr_metal.dylib" "$W/sym/libpvr_metal.dylib"
mkdir -p "$OUT" && rm -rf "$OUT/StarbiteMetal.bundle" && cp -R "$W/stage/StarbiteMetal.bundle" "$OUT/"
(cd "$OUT" && tar czf StarbiteMetal.bundle.tgz StarbiteMetal.bundle && rm -rf StarbiteMetal.bundle)
'''

JOBS = [
    {"name": "kernel-s9-ios27", "context": "scion-ci/build/kernel-s9-ios27", "script": KERNEL, "timeout": 90 * 60,
     "artefact": "hakios-kernel"},
    {"name": "kernel-p10-ios27", "context": "scion-ci/build/kernel-p10-ios27", "script": KERNEL_P10, "timeout": 90 * 60,
     "env": {"ADT": STABLE + "/ios27-24B156/n104ap.adt"}, "artefact": "hakios-kernel"},
    {"name": "metal-bundle", "context": "scion-ci/build/metal-bundle", "script": METAL, "timeout": 240 * 60,
     "artefact": "StarbiteMetal.bundle.tgz"},
    {"name": "ksyntax-s9-ios16", "context": "scion-ci/build/ksyntax-s9-ios16", "script": KSYN16, "timeout": 120 * 60,
     "env": {"DEV": "starlte"}, "artefact": "ksyntax/starlte-ios-16.5.tgz",
     "every": int(os.environ.get("KSYN16_EVERY", 6 * 3600))},
    {"name": "ksyntax-s8-ios16", "context": "scion-ci/build/ksyntax-s8-ios16", "script": KSYN16, "timeout": 120 * 60,
     "env": {"DEV": "dreamlte"}, "artefact": "ksyntax/dreamlte-ios-16.5.tgz",
     "every": int(os.environ.get("KSYN16_EVERY", 6 * 3600))},
]

# what an agent's build looks like in `ps` (anything under ~/s9 compiling): the runner then waits
BUSY = ("/s9/agents/", "s9/agents")
BUSY_CMDS = ("make kernel", "make-kernel", "xnu-build", "mk-bundle27", "mk-panvk27", "build-host.sh", "bridge.sh",
             "ninja", "cargo", "xcodebuild", "kbuild.sh")


def agent_busy():
    try:
        out = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True).stdout
    except OSError:
        return None
    for line in out.splitlines():
        if "scion-ci" in line:
            continue
        if any(b in line for b in BUSY) and any(c in line for c in BUSY_CMDS):
            return line.strip()[:160]
    return None


def state_path(ci):
    return os.path.join(ci.STATE, "builds.json")


def load(ci):
    try:
        return json.load(open(state_path(ci)))
    except (OSError, ValueError):
        return {}


def save(ci, s):
    with open(state_path(ci) + ".tmp", "w") as f:
        json.dump(s, f, indent=1)
    os.replace(state_path(ci) + ".tmp", state_path(ci))


def worktree(ci, sha):
    src = os.path.join(ci.HOME, "builds/src")
    if not os.path.isdir(src):
        os.makedirs(os.path.dirname(src), exist_ok=True)
        ci.git("worktree", "add", "--detach", src, sha)
    ci.sh("git", "-C", src, "checkout", "-q", "-f", "--detach", sha)
    # keep the expensive downloads (xnu-deps: SDK and toolchain; xnu-src: the fork) and the bridge's build between builds
    ci.sh("git", "-C", src, "clean", "-q", "-xffd", "-e", "/xnu-deps", "-e", "/xnu-src", "-e", "/build")
    return src


def run_job(ci, job, sha, was_busy=False, was_refused=False):
    busy = agent_busy()
    if busy:
        if not was_busy:  # once per head, not every pass
            ci.post_status(sha, "pending", "waiting: an agent's build is running on the mini", None, context=job["context"])
        ci.log(f"build {job['name']}: busy ({busy})")
        return "busy"
    ok, why = ci.disk_ok(ci.BUILD_MIN_FREE)
    if not ok:
        if not was_refused:  # once per head (GitHub takes at most 1000 statuses per commit and context)
            ci.post_status(sha, "error", "CI host: " + why + " (will build when there is room)", None, context=job["context"])
        ci.log(f"build {job['name']}: refused ({why})")
        return "refused"
    run_id = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%d-%H%M%S") + "-" + sha[:8] + "-build-" + job["name"]
    out_dir = os.path.join(ci.PUBLISH, "runs", run_id)
    os.makedirs(out_dir)
    url = f"{ci.PUBLIC_URL}/runs/{run_id}/"
    ci.post_status(sha, "pending", f"building ({job['name']})", url, context=job["context"])
    src = worktree(ci, sha)
    stage = os.path.join(ci.HOME, "builds/out-" + job["name"])
    shutil.rmtree(stage, ignore_errors=True)
    env = {"HOME": os.path.expanduser("~"), "SRC": src, "OUT": stage, "DEVELOPER_DIR": DEVELOPER_DIR, "KDKROOT": KDKROOT,
           "PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "LANG": "en_US.UTF-8", "TMPDIR": os.path.join(ci.HOME, "tmp-builds"), **job.get("env", {})}  # (not tmp/: a check run removes that while a build uses it, 10 Dec)
    os.makedirs(env["TMPDIR"], exist_ok=True)
    t0 = time.time()
    logf = os.path.join(out_dir, "build.txt")
    with open(logf + ".raw", "w") as lf:
        lf.write(f"# scion-ci build {job['name']} of {sha}\n")
        lf.flush()
        p = subprocess.Popen(["nice", "-n", "15", "taskpolicy", "-b", "bash", "-c", job["script"]], cwd=src, env=env,
                             stdout=lf, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, start_new_session=True)
        try:
            rc = p.wait(timeout=job["timeout"])
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, 15)
            time.sleep(10)
            try:
                os.killpg(p.pid, 9)
            except OSError:
                pass
            rc = -1
    secs = time.time() - t0
    raw = open(logf + ".raw", errors="replace").read()
    os.remove(logf + ".raw")
    if len(raw) > 3_000_000:
        raw = raw[:300_000] + "\n[... cut ...]\n" + raw[-1_500_000:]
    art = os.path.join(stage, job["artefact"])
    good = rc == 0 and os.path.isfile(art)
    digest = None
    if good:
        digest = hashlib.sha256(open(art, "rb").read()).hexdigest()
        keep = os.path.join(ci.HOME, "artefacts", job["name"])
        shutil.rmtree(keep, ignore_errors=True)
        shutil.move(stage, keep)
        with open(os.path.join(keep, "SHA256SUMS"), "w") as f:
            f.write(f"{digest}  {job['artefact']}\n")
        with open(os.path.join(keep, "commit"), "w") as f:
            f.write(sha + "\n")
        # a kernel's compile pack (ksyntax/<profile>.tgz) goes to the VPS with the run (rsync); check-linux takes it out of
        # the published runs into its cache at its next run (tools/ios27/ksyntax.py check): it holds the SDK's headers
        for pk in sorted(glob.glob(os.path.join(keep, "ksyntax", "*.tgz"))):
            os.makedirs(os.path.join(out_dir, "ksyntax"), exist_ok=True)
            shutil.copy(pk, os.path.join(out_dir, "ksyntax", os.path.basename(pk)))
    else:
        shutil.rmtree(stage, ignore_errors=True)
    dur = ci.fmt_dur(secs)
    desc = (f"built {job['artefact']} sha256 {digest[:12]} ({dur})" if good
            else f"FAILED (exit {rc}{', timed out' if rc == -1 else ''}) after {dur}")
    with open(logf, "w") as f:
        f.write(ci.scrub(raw) + f"\n# exit {rc} after {dur}\n")
    tail = "\n".join(raw.rstrip().splitlines()[-40:])
    rec = {"id": run_id, "sha": sha, "ref": "main", "build": job["name"], "context": job["context"], "runner": "mini",
           "state": "success" if good else "failure", "summary": desc, "secs": round(secs, 1), "sha256": digest,
           "started": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "url": url, "steps": []}
    with open(os.path.join(out_dir, "run.json"), "w") as f:
        json.dump(rec, f, indent=1)
    import html
    with open(os.path.join(out_dir, "index.html"), "w") as f:
        f.write(f"<!doctype html><meta charset=utf-8><title>{job['name']} {sha[:8]}</title><style>{ci.CSS}</style>"
                f"<p><a href='../../'>scion-ci</a></p><h1 class='{rec['state']}'>{job['name']}: {html.escape(desc)}</h1>"
                f"<p>commit <code>{sha}</code> &middot; <a href='build.txt'>full log</a></p><pre>{html.escape(ci.scrub(tail))}</pre>")
    ci.publish(out_dir)
    ci.post_status(sha, rec["state"], desc, url, context=job["context"])
    ci.log(f"build {job['name']} {sha[:8]}: {rec['state']} - {desc}")
    # the worktree's build output goes; the caches stay
    ci.sh("git", "-C", src, "clean", "-q", "-xffd", "-e", "/xnu-deps", "-e", "/xnu-src", "-e", "/build", check=False)
    return rec["state"]


def run_pending(ci, main_sha):
    """Build main's head for each job that has no result for it (newest head only)."""
    s = load(ci)
    for job in JOBS:
        js = s.setdefault(job["name"], {})
        if main_sha in js and js[main_sha] in ("success", "failure"):
            continue
        if job.get("every") and time.time() - js.get("_last", 0) < job["every"]:
            continue  # a low-priority job: not again before its interval (main's head then is built)
        st = run_job(ci, job, main_sha, was_busy=js.get(main_sha) == "busy", was_refused=js.get(main_sha) == "refused")
        js[main_sha] = st
        if st in ("success", "failure"):
            js["_last"] = time.time()
        if len(js) > 100:
            for k in [k for k in js if k != "_last"][:-100]:
                del js[k]
        save(ci, s)
        if st == "busy":
            break
