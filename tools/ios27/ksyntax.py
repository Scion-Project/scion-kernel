#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/ios27/ksyntax.py: the S9 iOS 27 kernel's C and C++ compiled again on a host without Apple's toolchain (scion-ci/check-linux).

The kernel links only on a Mac (Xcode, the Kernel Debug Kit), and the Mac builds main after a merge: a change that stopped the
kernel compiling was seen only once it was on main (#915, #917). This puts the compile in front of the merge. It catches what
the compiler catches (an undeclared function, a wrong type, a missing header); it does not link, so a symbol defined nowhere
is still the Mac build's to find.

  ksyntax.py pack --dxb DIR -o PACK.tgz [--machine STARLTE] [--jobs N] [--only SUBSTR]
      On the Mac, after `OS_PROFILE=ios-27 make kernel` (DIR = build/dxb-12377). Every translation unit of the object directory's
      compile_commands.json with its arguments made relative (@B@ = DIR, @S@ = outside it), and every file the preprocessor reads
      for it (-M): DIR's files under B/, the SDK's and the Kernel Debug Kit's under S/, plus every header of the source tree. A
      generated header that is a copy of one tree header (EXPORT_HDRS) is kept as a link to it, so a change to the tree's header
      reaches it. The compiler's own headers are left out (the host clang's are used). The pack holds Apple's headers: it is
      kept on the build hosts, never in a repository.
  ksyntax.py check [--pack PACK.tgz] [--repo DIR] [--work DIR] [--jobs N] [--all] [--clang CLANG]
      The pack's tree with this repository's files laid over it (drivers/map, `hakios-config.py external-files`, the profile's
      fork_copy list; a fork_commit other than the pack's: the fork's files that differ between the two commits). Every unit that
      reads a file that is now different is compiled with -fsyntax-only (--all: every unit); a source new to drivers/map with
      the arguments of a unit in its tree directory. Exit 0 all compiled, 1 a compile error, 2 no pack or a broken setup.
      Without --pack: every pack in $KSYNTAX_DIR (~/scion-ci/cache/ksyntax/<device>-<profile>.tgz), each checked; the newest
      pack of each name a Mac build published under $KSYNTAX_RUNS (~/private/scion-ci/runs/*/ksyntax/<name>.tgz) is
      moved there first, and older ones removed (a pack holds the SDK's headers: it does not stay in the published runs).
  ksyntax.py selftest
      Made-up units and pack, no Apple file: a clean tree passes, and each broken variant (an undeclared function, a changed
      header reaching an exported copy, a broken new driver, a missing pack) is caught.
"""
import argparse
import concurrent.futures
import fcntl
import glob
import hashlib
import io
import json
import os
import pwd
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# (the user's own home, not $HOME: scion-ci runs a step with HOME=~/scion-ci/home, emptied before every run)
USER_HOME = pwd.getpwuid(os.getuid()).pw_dir
PACK_DIR = os.environ.get("KSYNTAX_DIR", os.path.join(USER_HOME, "scion-ci/cache/ksyntax"))
# where the Mac's kernel builds arrive on the VPS (rsync): a run's ksyntax/<device>-<profile>.tgz is taken out of there into PACK_DIR
RUNS = os.environ.get("KSYNTAX_RUNS", os.path.join(USER_HOME, "private/scion-ci/runs"))
FORK_URL = "https://github.com/Scion-Project/xnu.git"

# Arguments only Apple's clang knows (or that mean nothing without linking): dropped on the host. A flag with a value is
# (flag, 1). Everything else is passed as Xcode passed it.
DROP = [("-o", 1), ("-arch", 1), ("-c", 0), ("-mlinker-version", 0), ("-mno-implicit-sme", 0), ("-Wxnu-typed-allocators", 0),
        ("-fno-odr-hash-protocols", 0), ("-clang-vendor-feature", 0), ("-MD", 0), ("-MMD", 0), ("-MF", 1), ("-MT", 1),
        ("-MQ", 1), ("-mios-version-min", 0), ("-g", 0),
        # the ios-16.5 build's (xnu-deps/host/bin/xnu-clang drops them for the clang it runs, as here)
        ("-fapple-kext-vtable-verify", 0), ("-Wno-vla-cxx-extension", 0), ("-Werror", 0),
        ("-enable-trivial-auto-var-init-zero-knowing-it-will-be-removed-from-clang", 0)]
HEADER_EXT = (".h", ".hpp", ".hh", ".inc", ".def", ".modulemap")


def die(msg):
    print("ksyntax: " + msg)
    sys.exit(2)


# Apple clang builtins the host clang lacks, as macros good enough for a syntax check (the values are not the build's)
HOST_DEFINES = [
    "-D__builtin_xnu_type_signature(...)=((const char *)0)",
    "-D__builtin_xnu_type_summary(...)=((unsigned long)0)",
    "-D__builtin_xnu_types_compatible(...)=1",
    "-D__builtin_clzg(x, ...)=((int)__builtin_clzll((unsigned long long)(x)))",
    "-D__builtin_ctzg(x, ...)=((int)__builtin_ctzll((unsigned long long)(x)))",
]


def host_args(args, base, outside, clang, target="arm64-apple-ios18.5"):
    """The unit's packed arguments as the host clang runs them: paths put back, Apple-only flags dropped, syntax only."""
    out = [clang, "--target=" + target, "-fsyntax-only", "-w", "-ferror-limit=20"] + HOST_DEFINES
    i = 1
    while i < len(args):
        a = args[i]
        if a == "-Xclang" and i + 1 < len(args) and any(args[i + 1].startswith(d) for d, _ in DROP):
            i += 2
            continue
        hit = next((n for d, n in DROP if a == d or a.startswith(d + "=")), None)
        if hit is not None:
            i += 1 + (hit if "=" not in a else 0)
            continue
        if not a.startswith("-ferror-limit"):
            out.append(a.replace("@B@", base).replace("@S@", outside))
        i += 1
    return out


# ---------------------------------------------------------------------------------------------------------------- pack (Mac)
def is_conf(rel_in_tree):
    """The build's configuration files, which the check rewrites as the build does (kept in the pack whatever reads them)."""
    return (rel_in_tree.endswith("/conf/files") or rel_in_tree.endswith("/conf/files.arm64")
            or rel_in_tree.startswith("config/MASTER"))


def pack(opt):
    base = os.path.abspath(opt.base)
    tree_rel = os.path.normpath(opt.tree)
    objroot = os.path.normpath(opt.objroot)
    tree = os.path.normpath(os.path.join(base, tree_rel))
    cc_path = os.path.join(base, opt.obj, "compile_commands.json")
    if not os.path.isfile(cc_path):
        die("no %s: build the kernel (and its compile_commands.json) first" % cc_path)
    units = json.load(open(cc_path))
    units = [u for u in units if u["file"].endswith((".c", ".cpp")) and (not opt.only or opt.only in u["file"])]
    tmp = tempfile.mkdtemp(prefix="ksyntax-pack.")
    gen_prefix = "B/" + objroot + "/"

    def rel(p):
        p = os.path.normpath(p)
        if p.startswith(base + "/"):
            return "B/" + p[len(base) + 1:]
        if "/Toolchains/" in p or "/lib/clang/" in p:
            return None  # the compiler's own headers: the host's are used
        return "S" + os.path.realpath(p)  # a framework's symlinked directories are not kept: the real path

    def to_pack_arg(a):
        for flag in ("-I", "-F", "-isystem", "-iframework", "-iquote", "-idirafter", "-include", ""):
            path = a[len(flag):]
            if a.startswith(flag) and path.startswith("/") and not path.startswith(base) and os.path.exists(path):
                a = flag + os.path.realpath(path)  # as rel(): the real path, which the pack keeps
                break
        a = a.replace(base + "/", "@B@/").replace(base, "@B@")
        m = re.match(r"^(-[A-Za-z_-]*=?)?(/.*)$", a)
        if m and "@B@" not in a:
            a = (m.group(1) or "") + "@S@" + m.group(2)  # once, at the path's start
        return a

    def deps_of(u):
        cmd, i, args = [], 0, u["arguments"] if "arguments" in u else shlex.split(u["command"])
        while i < len(args):
            if args[i] in ("-o", "-MF", "-MT", "-MQ"):
                i += 2
                continue
            if args[i] in ("-MD", "-MMD", "-MP"):
                i += 1
                continue
            cmd.append("-E" if args[i] == "-c" else args[i])
            i += 1
        fd, depf = tempfile.mkstemp(dir=tmp, suffix=".d")
        os.close(fd)
        r = subprocess.run(cmd + ["-M", "-MF", depf], cwd=u["directory"], capture_output=True, text=True)
        text = open(depf).read().replace("\\\n", " ").split("\n")[0]  # the unit's rule (not -MP's empty ones)
        os.unlink(depf)
        if r.returncode != 0:
            return u, args, None, r.stderr[-400:]
        return u, args, [os.path.normpath(os.path.join(u["directory"], p)) for p in text.split()[1:]], None

    meta = {"version": 2, "made": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "profile": opt.profile,
            "device": opt.device, "tree": "B/" + tree_rel if tree_rel != "." else "B", "objroot": gen_prefix,
            "fork_commit": opt.fork_commit or profile_get(ROOT, "fork_commit", opt.profile), "target": opt.target, "units": [], "links": {}, "hashes": {}}
    wanted = {}
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(opt.jobs) as ex:
        for u, args, files, err in ex.map(deps_of, units):
            if files is None:
                print("ksyntax pack: no dependency list for %s: %s" % (u["file"], err))
                bad += 1
                continue
            deps = []
            for f in files:
                r = rel(f)
                if r:
                    wanted[r] = f
                    deps.append(r)
            src = os.path.normpath(os.path.join(u["directory"], u["file"]))
            wrapper = shutil.which(args[0]) if os.path.basename(args[0]).startswith("xnu-clang") else None
            if wrapper:
                # the ios-16.5 build's compiler wrapper puts a header of its own before each unit
                compat = os.path.normpath(os.path.join(os.path.dirname(wrapper), "..", "..", "hostinc", "xnu_clang_compat.h"))
                if os.path.isfile(compat):
                    wanted[rel(compat)] = compat
                    args = [args[0], "-include", compat] + list(args[1:])
            args = [to_pack_arg(src) if os.path.normpath(os.path.join(u["directory"], a)) == src else to_pack_arg(a)
                    for a in args]
            meta["units"].append({"file": rel(src), "dir": rel(u["directory"]), "args": args, "deps": deps})
    if bad:
        die("%d units without a dependency list" % bad)
    # every header and configuration file of the source tree (not the object directory): an include a change adds is
    # found, and the check can redo the configuration as the build does
    for top, dirs, files in os.walk(tree):
        dirs[:] = [d for d in dirs if d != ".git" and not rel(os.path.join(top, d)).startswith(gen_prefix.rstrip("/"))]
        for f in files:
            p = os.path.join(top, f)
            if f.endswith(HEADER_EXT) or is_conf(os.path.relpath(p, tree)):
                wanted[rel(p)] = p
            elif not os.path.islink(p):
                # a file the pack leaves out (a source this configuration does not build): its hash, so the check
                # tells an unchanged one from a changed one
                meta["hashes"][rel(p)] = file_hash(p)
    # a generated header that is one tree header's copy: a link to it
    by_hash = {}
    for r, p in wanted.items():
        if not r.startswith(gen_prefix) and r.startswith("B/") and r.endswith(HEADER_EXT):
            by_hash.setdefault((os.path.basename(p), hashlib.sha256(open(p, "rb").read()).hexdigest()), []).append(r)
    os.makedirs(os.path.dirname(os.path.abspath(opt.out)), exist_ok=True)
    with tarfile.open(opt.out + ".tmp", "w:gz", dereference=True) as tf:
        for r, p in sorted(wanted.items()):
            if r.startswith(gen_prefix) and r.endswith(HEADER_EXT):
                same = by_hash.get((os.path.basename(p), hashlib.sha256(open(p, "rb").read()).hexdigest()), [])
                if len(same) == 1:
                    meta["links"][r] = same[0]
                    continue
            tf.add(p, arcname=r, recursive=False)
        blob = json.dumps(meta).encode()
        ti = tarfile.TarInfo("meta.json")
        ti.size = len(blob)
        ti.mtime = int(time.time())
        tf.addfile(ti, io.BytesIO(blob))
    os.replace(opt.out + ".tmp", opt.out)
    shutil.rmtree(tmp, ignore_errors=True)
    print("ksyntax pack: %s: profile %s, %d units, %d files, %d links to tree headers, %d bytes" % (
        opt.out, opt.profile, len(meta["units"]), len(wanted) - len(meta["links"]), len(meta["links"]),
        os.path.getsize(opt.out)))


def file_hash(p):
    return hashlib.sha256(open(p, "rb").read()).hexdigest()[:20]


# ------------------------------------------------------------------------------------------------------------- check (host)
def unpack(pk, work):
    """The pack unpacked once per its sha256 under work/; returns (directory, meta)."""
    sha = hashlib.sha256(open(pk, "rb").read()).hexdigest()[:16]
    d = os.path.join(work, "pack-" + sha)
    if not os.path.isfile(os.path.join(d, ".done")):
        for old in os.listdir(work):
            if old.startswith("pack-"):
                shutil.rmtree(os.path.join(work, old), ignore_errors=True)
        os.makedirs(d)
        with tarfile.open(pk) as tf:
            for m in tf.getmembers():
                if not (m.isfile() or m.isdir()) or m.name.startswith("/") or ".." in m.name.split("/"):
                    die("the pack has an entry it should not: %s" % m.name)
            tf.extractall(d)
        for link, target in json.load(open(os.path.join(d, "meta.json")))["links"].items():
            p = os.path.join(d, link)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            if not os.path.lexists(p):
                os.symlink(os.path.relpath(os.path.join(d, target), os.path.dirname(p)), p)
        open(os.path.join(d, ".done"), "w").write(sha + "\n")
    return d, json.load(open(os.path.join(d, "meta.json")))


def profile_get(repo, key, profile):
    r = subprocess.run([sys.executable, os.path.join(repo, "tools", "os-profile.py"), "get", key], cwd=repo,
                       capture_output=True, text=True, env=dict(os.environ, OS_PROFILE=profile, OS_PROFILE_QUIET="1"))
    return r.stdout.strip() if r.returncode == 0 else ""


def fork_changes(work, old, new):
    """{tree path: bytes or None (deleted)} between two of the fork's commits (a blobless fetch, cached in work/fork.git)."""
    g = os.path.join(work, "fork.git")
    if not os.path.isdir(g):
        subprocess.run(["git", "init", "-q", "--bare", g], check=True)
    url = os.environ.get("XNU_FORK_URL", FORK_URL)
    for c in (old, new):
        if subprocess.run(["git", "-C", g, "cat-file", "-e", c + "^{commit}"], capture_output=True).returncode != 0:
            r = subprocess.run(["git", "-C", g, "fetch", "-q", "--filter=blob:none", url, c], capture_output=True, text=True)
            if r.returncode != 0:
                die("cannot fetch the fork's %s: %s" % (c, r.stderr[-300:]))
    r = subprocess.run(["git", "-C", g, "diff", "--no-renames", "--name-status", old, new], capture_output=True, text=True,
                       check=True)
    ch = {}
    for line in r.stdout.splitlines():
        st, path = line.split("\t", 1)
        ch[path] = None if st == "D" else subprocess.run(["git", "-C", g, "show", "%s:%s" % (new, path)],
                                                          capture_output=True, check=True).stdout
    return ch


def run(cmd, repo, profile, what):
    r = subprocess.run(cmd, cwd=repo, capture_output=True, text=True, env=dict(os.environ, OS_PROFILE=profile))
    if r.returncode != 0:
        print("ksyntax: %s failed (exit %d), as the build would:\n%s%s" % (what, r.returncode, r.stdout[-1500:],
                                                                         r.stderr[-1500:]))
        return False
    return True


def lay_over(repo, meta, tree, work):
    """This repository's files put into the tree as the profile's build does (tools/make-kernel.sh, dxb-common.sh)."""
    profile = meta["profile"]
    fc = profile_get(repo, "fork_commit", profile)
    old = meta.get("fork_commit") or ""
    if fc and old and fc != old:
        print("ksyntax: the profile pins the fork at %s, the pack was made at %s: the fork's changes between them laid over"
              % (fc[:12], old[:12]))
        for path, data in fork_changes(work, old, fc).items():
            p = os.path.join(tree, path)
            if os.path.lexists(p):
                os.unlink(p)
            if data is not None:
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "wb") as f:
                    f.write(data)
    if profile_get(repo, "drivers", profile) == "none":
        # ios-27 (dxb_copies): the fork_copy list's files, and their build lines in conf/files
        lst = profile_get(repo, "fork_copy", profile)
        if lst:
            for line in open(os.path.join(repo, lst)):
                parts = line.split()
                if len(parts) < 2 or parts[0].startswith("#"):
                    continue
                src = os.path.join(repo, parts[0])
                if not os.path.isfile(src):
                    print("ksyntax: %s names %s, which is missing" % (lst, parts[0]))
                    return False
                os.makedirs(os.path.dirname(os.path.join(tree, parts[1])), exist_ok=True)
                shutil.copyfile(src, os.path.join(tree, parts[1]))
            return run([sys.executable, "tools/fork-conf-files.py", lst, tree, "--again"], repo, profile, "fork-conf-files.py")
    # the profiles with Scion's drivers (make-kernel.sh): the drivers, the configuration's choice of them, the patches
    cfg = os.path.join(work, "device.config")
    dev = os.path.join(repo, "devices", meta["device"])
    if not os.path.isdir(dev) and os.path.isfile(os.path.join(repo, "tools", "hakios-device.py")):
        # a device of its own repository (devices/manifest.conf): cloned into place at the manifest's revision, as the
        # build's checkout does
        if not run([sys.executable, "tools/hakios-device.py", "sync", meta["device"]], repo, profile, "hakios-device.py sync"):
            return False
    ok = (run(["bash", "xnu/sync-drivers.sh", tree], repo, profile, "xnu/sync-drivers.sh") and
          run([sys.executable, "tools/hakios-config.py", "--config", cfg, "defconfig", meta["device"]], repo, profile,
              "make %s_defconfig" % meta["device"]) and
          run([sys.executable, "tools/hakios-config.py", "--config", cfg, "kernel", "--tree", tree], repo, profile,
              "hakios-config.py kernel"))
    if ok:
        # the files it writes name the configuration file they come from: the build's is .config
        shown = os.path.relpath(cfg, repo)
        for f in ("bsd/dev/hakios.drivers.h", "config/MASTER.hakios"):
            p = os.path.join(tree, f)
            if os.path.isfile(p):
                text = open(p).read()
                open(p, "w").write(text.replace(" from %s." % shown, " from .config.").replace('"%s"' % shown, '".config"'))
    if ok and os.path.isfile(os.path.join(repo, "xnu/patches/display-handoff/apply.py")):
        ok = run([sys.executable, "xnu/patches/display-handoff/apply.py", tree], repo, profile, "display-handoff/apply.py")
    return ok


def conf_sources(tree):
    """The C/C++ files conf/files names (a build line's first word)."""
    out = set()
    for top in os.listdir(tree):
        for name in ("files", "files.arm64"):
            p = os.path.join(tree, top, "conf", name)
            if os.path.isfile(p):
                for line in open(p, errors="replace"):
                    w = line.split()
                    if w and not w[0].startswith("#") and w[0].endswith((".c", ".cpp")):
                        out.add(w[0])
    return out


def switched_off(tree, objroot):
    """The sources the pack's configuration leaves out: "FILE optional OPTION" in conf/files, and config wrote NOPTION 0 for it."""
    zero = set()
    for top, _, files in os.walk(objroot):
        for f in files:
            if f.startswith("hakios_") and f.endswith(".h"):
                m = re.match(r"#define\s+N(\w+)\s+0\s*$", open(os.path.join(top, f), errors="replace").read())
                if m and m.group(1).lower() == f[:-2]:
                    zero.add(f[:-2])
    out = set()
    for top in os.listdir(tree):
        p = os.path.join(tree, top, "conf", "files")
        if os.path.isfile(p):
            words = [line.split() for line in open(p, errors="replace")]
            out |= {w[0] for w in words if len(w) == 3 and w[1] == "optional" and w[2] in zero}
    return out


def adopt(runs, dest_dir):
    """For each pack name (<device>-<profile>), move its newest published one (by run id, which starts with its time) to dest_dir;
    remove the others. Returns the packs taken."""
    found = sorted(glob.glob(os.path.join(runs, "*", "ksyntax", "*.tgz")), key=lambda f: f.split(os.sep)[-3])
    newest = {}
    for f in found:
        newest[os.path.basename(f)] = f
    for name, f in newest.items():
        dest = os.path.join(dest_dir, name)
        os.makedirs(dest_dir, exist_ok=True)
        shutil.move(f, dest + ".new")
        os.replace(dest + ".new", dest)
        with open(dest + ".from", "w") as fh:
            fh.write(f.split(os.sep)[-3] + "\n")
    for f in found:
        if os.path.isfile(f):
            os.unlink(f)
        try:
            os.rmdir(os.path.dirname(f))
        except OSError:
            pass
    return sorted(newest.values())


def check(opt):
    repo = os.path.abspath(opt.repo)
    if opt.pack:
        packs = [os.path.expanduser(opt.pack)]
        if not os.path.isfile(packs[0]):
            die("no pack at %s" % packs[0])
    else:
        for took in adopt(RUNS, PACK_DIR):
            print("ksyntax: took the %s pack of %s" % (os.path.basename(took)[:-4], took.split(os.sep)[-3]))
        packs = sorted(glob.glob(os.path.join(PACK_DIR, "*.tgz")))
        if not packs:
            die("no pack in %s: the Mac's builds make them (scion-ci build/kernel-s9-ios27, build/ksyntax-s9-ios16, build/ksyntax-s8-ios16)" % PACK_DIR)
    rc = 0
    for pk in packs:
        work = os.path.join(os.path.abspath(os.path.expanduser(opt.work)), os.path.basename(pk)[:-4])
        rc = max(rc, check_one(opt, repo, pk, work))
    if len(packs) > 1:
        print("ksyntax: %d packs, %s" % (len(packs), "all compiled" if rc == 0 else "a compile error" if rc == 1 else "a broken setup"))
    return rc


def check_one(opt, repo, pk, work):
    """One pack checked, alone in its work directory: a second check of it on this machine would remove the view the
    first is compiling in, so it waits. The lock goes with the process."""
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(work, ".lock"), "w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("ksyntax: another check of %s is running here; waiting for it" % os.path.basename(pk), flush=True)
            fcntl.flock(lock, fcntl.LOCK_EX)
        return check_locked(opt, repo, pk, work)


def check_locked(opt, repo, pk, work):
    clang = opt.clang or shutil.which("clang-18") or shutil.which("clang")
    if not clang:
        die("no clang on PATH")
    base, meta = unpack(pk, work)
    view = os.path.join(work, "view")
    shutil.rmtree(view, ignore_errors=True)
    shutil.copytree(base, view, symlinks=True)
    # The pack's files carry the time of the build that made them, and xnu/sync-drivers.sh copies a driver only when the
    # repository's file is newer than the tree's: a pack built after this checkout was written would keep its own, older
    # text of a file this commit changed. The view is no working tree with edits to protect, so its files are made
    # older than anything checked out.
    for top, _, files in os.walk(os.path.join(view, meta.get("tree", "B/xnu"))):
        for f in files:
            p = os.path.join(top, f)
            if not os.path.islink(p):
                os.utime(p, (0, 0))
    for link, target in meta["links"].items():
        p = os.path.join(view, link)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        if not os.path.lexists(p):
            os.symlink(os.path.relpath(os.path.join(view, target), os.path.dirname(p)), p)
    tree_rel = meta.get("tree", "B/xnu")
    tree = os.path.join(view, tree_rel)
    conf_before = conf_sources(tree)
    off = switched_off(tree, os.path.join(view, meta["objroot"]))
    if not lay_over(repo, meta, tree, work):
        return 1
    # what differs from the pack now (the object directory is the build's, not compared)
    changed = set()
    hashes = meta.get("hashes", {})
    for top, dirs, files in os.walk(tree):
        dirs[:] = [d for d in dirs if not os.path.relpath(os.path.join(top, d), view).startswith(meta["objroot"].rstrip("/"))]
        for f in files:
            p = os.path.join(top, f)
            r = os.path.relpath(p, view)
            if os.path.islink(p):
                continue
            q = os.path.join(base, r)
            if not os.path.isfile(q) and r in hashes:
                if hashes[r] != file_hash(p):
                    changed.add(r)
                continue
            if not os.path.isfile(q) or os.path.getsize(q) != os.path.getsize(p) or open(q, "rb").read() != open(p, "rb").read():
                changed.add(r)
    for link, target in meta["links"].items():
        if target in changed:
            changed.add(link)
    units = meta["units"]
    known = {u["file"] for u in units}
    todo = [u for u in units if opt.all or u["file"] in changed or changed.intersection(u["deps"])]
    prefix = tree_rel + "/"
    for t in sorted(conf_sources(tree)):
        f = prefix + t
        if f in known or not os.path.isfile(os.path.join(view, f)):
            continue
        if t in conf_before and (f not in changed or t in off):
            continue  # a file the build does not compile for this configuration (another machine's), unchanged
        ext = os.path.splitext(f)[1]
        ref = (next((u for u in units if os.path.dirname(u["file"]) == os.path.dirname(f) and u["file"].endswith(ext)
                     and "hakios." in u["file"]), None) or
               next((u for u in units if os.path.dirname(u["file"]) == os.path.dirname(f) and u["file"].endswith(ext)), None))
        if ref is None:
            print("ksyntax: %s is built now and no unit of its directory shows its arguments: not compiled" % t)
            continue
        args = [a.replace("@B@/" + ref["file"][2:], "@B@/" + f[2:]) for a in ref["args"]]
        todo.append({"file": f, "dir": ref["dir"], "args": args, "deps": [], "new": ref["file"]})
    print("ksyntax: pack %s (profile %s, %s, fork %s), %d units; %d files differ from it; %d units to compile with %s" % (
        os.path.basename(base), meta.get("profile", "?"), meta.get("made", "?"), (meta.get("fork_commit") or "?")[:12],
        len(units), len(changed), len(todo), clang))
    if changed and len(changed) <= 30:
        print("ksyntax: changed: " + " ".join(sorted(c[len(prefix):] if c.startswith(prefix) else c for c in changed)))

    def compile_in(root, u):
        cmd = host_args(u["args"], os.path.join(root, "B"), os.path.join(root, "S"), clang,
                        meta.get("target", "arm64-apple-ios18.5"))
        src = os.path.join(root, u["file"])
        if src not in cmd:
            cmd.append(src)
        r = subprocess.run(cmd, cwd=os.path.join(root, u["dir"]), capture_output=True, text=True)
        return r.returncode, r.stderr

    def errors(text, root):
        # file and message of each error, without line numbers (an edit moves them)
        return {re.sub(r":\d+:\d+:", ":", l.replace(root + "/", "")).strip() for l in text.splitlines() if "error:" in l
                and "errors generated" not in l}

    def one(u):
        rc, err = compile_in(view, u)
        if rc == 0 or u.get("new"):
            return u, rc, err, False
        # the host clang does not take every unit of the Apple build: a unit that fails on the pack itself fails only
        # with an error the pack does not have
        brc, berr = compile_in(base, u)
        if brc != 0:
            new = errors(err, view) - errors(berr, base)
            if not new:
                return u, 0, err, True
            err = "errors the pack does not have:\n" + "\n".join(sorted(new)) + "\n\n" + err
        return u, rc, err, False

    bad = known = 0
    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(opt.jobs) as ex:
        for u, rc, err, same in ex.map(one, todo):
            known += same
            if rc == 0:
                continue
            bad += 1
            name = u["file"][len(prefix):] if u["file"].startswith(prefix) else u["file"]
            print("FAIL %s%s" % (name, " (new to the build; arguments of %s)" % u["new"][len(prefix):] if u.get("new") else ""))
            lines = [l.replace(tree + "/", "").replace(view + "/", "") for l in err.splitlines()]
            print("\n".join(("     " + l) for l in lines[:40]))
    print("ksyntax: %d of %d units compiled, %d failed (%.0f s)%s" % (
        len(todo) - bad, len(todo), bad, time.time() - t0,
        "; %d of the passes fail on the pack too, with no new error (the host clang's limits)" % known if known else ""))
    if not os.environ.get("KSYNTAX_KEEP"):
        shutil.rmtree(view, ignore_errors=True)  # (KSYNTAX_KEEP=1: kept, to look at)
    return 1 if bad else 0


# ---------------------------------------------------------------------------------------------------------------- selftest
STUB_PROFILE = """#!/usr/bin/env python3
import os, sys
v = {"ios-27": {"fork_commit": "f" * 40, "drivers": "none", "fork_copy": "profiles/t.copy"},
     "ios-16.5": {"fork_commit": "e" * 40}}[os.environ["OS_PROFILE"]]
sys.exit(0 if sys.argv[2] in v and not print(v[sys.argv[2]]) else 1)
"""
STUB_SYNC = """#!/bin/bash
# drivers/map: SUB TREEPATH -> copied as sync-drivers.sh does
while read -r sub t; do
	[ -n "$sub" ] || continue
	src="drivers/$sub/$(basename "$t")"
	# as xnu/sync-drivers.sh: only a file newer than the tree's is copied
	if [ ! -e "$1/$t" ] || { [ "$src" -nt "$1/$t" ] && ! cmp -s "$src" "$1/$t"; }; then mkdir -p "$1/$(dirname "$t")" && cp "$src" "$1/$t"; fi
done < drivers/map
"""
STUB_CONFIG = """#!/usr/bin/env python3
import sys
a = sys.argv[1:]
if "kernel" in a:  # the configuration's drivers into conf/files: every .c of drivers/map
    tree = a[a.index("--tree") + 1]
    lines = ["bsd/dev/apple.c standard\\n"] + ["%s optional hakios\\n" % l.split()[1] for l in open("drivers/map")
                                                if l.split() and l.split()[1].endswith(".c")]
    open(tree + "/bsd/conf/files", "w").write("".join(lines))
"""


def selftest(_opt):
    clang = shutil.which("clang-18") or shutil.which("clang")
    if not clang:
        die("selftest needs clang")
    t = tempfile.mkdtemp(prefix="ksyntax-test.")
    fails = 0

    def mk_pack(name, profile, files, links, units, tree):
        p = os.path.join(t, name)
        meta = {"version": 2, "made": "test", "profile": profile, "device": "testlte", "tree": tree, "objroot": "B/build/",
                "fork_commit": ("f" if profile == "ios-27" else "e") * 40, "units": units, "links": links}
        with tarfile.open(p, "w:gz") as tf:
            for arc, text in list(files.items()) + [("meta.json", json.dumps(meta))]:
                b = text.encode()
                ti = tarfile.TarInfo(arc)
                ti.size = len(b)
                ti.mtime = int(time.time())     # a pack is made by a build: its files are of that moment
                tf.addfile(ti, io.BytesIO(b))
        return p

    def mk_repo(name, drv_c, drv_h, extra=None, checked_out_before_the_pack=False):
        r = os.path.join(t, name)
        for d in ("drivers/soc", "tools", "xnu", "profiles"):
            os.makedirs(os.path.join(r, d))
        files = {"tools/os-profile.py": STUB_PROFILE, "xnu/sync-drivers.sh": STUB_SYNC, "tools/hakios-config.py": STUB_CONFIG,
                 "tools/fork-conf-files.py": "import sys\n", "drivers/soc/drv.c": drv_c, "drivers/soc/drv.h": drv_h,
                 "drivers/map": "soc bsd/dev/drv.c\nsoc bsd/sys/drv.h\n",
                 "profiles/t.copy": "# test\ndrivers/soc/drv.c bsd/dev/drv.c\ndrivers/soc/drv.h bsd/sys/drv.h\n"}
        files.update(extra or {})
        for f, text in files.items():
            os.makedirs(os.path.dirname(os.path.join(r, f)), exist_ok=True)
            open(os.path.join(r, f), "w").write(text)
            if checked_out_before_the_pack:
                os.utime(os.path.join(r, f), (1000000000, 1000000000))
        return r

    hdr = "int drv_get(void);\n"
    good_c = '#include "../sys/drv.h"\nint drv_get(void) { return 1; }\n'
    args = ["cc", "-xc", "-I@B@/build/EXPORT_HDRS/bsd", "-arch", "arm64", "-c", "-o", "x.o", "-mlinker-version=1",
            "-Xclang", "-clang-vendor-feature=+x", "-D", "KERNEL"]

    def tree_files(tree):
        return {tree + "/bsd/dev/drv.c": good_c, tree + "/bsd/sys/drv.h": hdr,
                tree + "/bsd/dev/user.c": "#include <drv.h>\nint user(void) { return drv_get(); }\n",
                tree + "/bsd/dev/apple.c": "int apple(void) { return 2; }\n",
                tree + "/bsd/conf/files": "bsd/dev/apple.c standard\nbsd/dev/drv.c optional hakios\n"}

    def units_of(tree):
        def unit(f, deps):
            return {"file": f, "dir": tree + "/bsd/dev", "args": args[:1] + ["@B@/" + f[2:]] + args[1:], "deps": deps}
        return [unit(tree + "/bsd/dev/drv.c", [tree + "/bsd/dev/drv.c", tree + "/bsd/sys/drv.h"]),
                unit(tree + "/bsd/dev/user.c", [tree + "/bsd/dev/user.c", "B/build/EXPORT_HDRS/bsd/drv.h"]),
                unit(tree + "/bsd/dev/apple.c", [tree + "/bsd/dev/apple.c"])]

    packs = {}
    for profile, tree in (("ios-27", "B/xnu"), ("ios-16.5", "B")):
        if tree == "B":  # the 16.5 layout: the object directory inside the tree
            pass
        packs[profile] = mk_pack(profile + ".tgz", profile, tree_files(tree),
                                 {"B/build/EXPORT_HDRS/bsd/drv.h": tree + "/bsd/sys/drv.h"}, units_of(tree), tree)
    new_drv = {"drivers/soc/drv2.c": "int f(void) { return nope; }\n",
               "drivers/map": "soc bsd/dev/drv.c\nsoc bsd/sys/drv.h\nsoc bsd/dev/drv2.c\n",
               "profiles/t.copy": "drivers/soc/drv.c bsd/dev/drv.c\ndrivers/soc/drv.h bsd/sys/drv.h\n"
                                  "drivers/soc/drv2.c bsd/dev/drv2.c optional x\n"}
    cases = [
        ("the pack's own tree", "r0", good_c, hdr, None, [], 0, "0 files differ"),
        ("--all compiles every unit", "r1", good_c, hdr, None, ["--all"], 0, "3 units to compile"),
        ("a driver calling an undeclared function", "r2",
         '#include "../sys/drv.h"\nint drv_get(void) { return drv_other(); }\n', hdr, None, [], 1, "FAIL bsd/dev/drv.c"),
        ("a header change reaching its exported copy", "r3", good_c, "long drv_get(int);\n", None, [], 1,
         "FAIL bsd/dev/user.c"),
    ]
    for profile in ("ios-27", "ios-16.5"):
        for name, rname, c, h, extra, more, want_rc, want_text in cases:
            repo = mk_repo(rname + profile, c, h, extra)
            r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", packs[profile], "--repo", repo,
                                "--work", os.path.join(t, "w-" + rname + profile), "--jobs", "2"] + more,
                               capture_output=True, text=True)
            ok = r.returncode == want_rc and want_text in r.stdout
            print(("ok   " if ok else "FAIL ") + profile + ": " + name +
                  ("" if ok else ": rc %d\n%s%s" % (r.returncode, r.stdout, r.stderr)))
            fails += not ok
    # a checkout written before the pack was built (the pack of an older commit, published after this one was
    # checked out): the commit's header is still the one compiled against
    repo = mk_repo("rold", good_c, "long drv_get(int);\n", None, True)
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", packs["ios-16.5"], "--repo", repo,
                        "--work", os.path.join(t, "w-old"), "--jobs", "2"], capture_output=True, text=True)
    ok = r.returncode == 1 and "FAIL bsd/dev/user.c" in r.stdout
    print(("ok   " if ok else "FAIL ") + "ios-16.5: a header checked out before the pack was built still reaches the compile" +
          ("" if ok else ": rc %d\n%s" % (r.returncode, r.stdout)))
    fails += not ok
    # a driver the pack's configuration leaves out is no new one, though it changed
    d = os.path.join(t, "off")
    for name, text in (("tree/bsd/conf/files", "bsd/dev/a.c optional hakios_a\nbsd/dev/b.c optional hakios_b\nbsd/dev/c.c standard\n"),
                       ("obj/K/bsd/D/hakios_a.h", "#define NHAKIOS_A 0\n"), ("obj/K/bsd/D/hakios_b.h", "#define NHAKIOS_B 1\n")):
        os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
        open(os.path.join(d, name), "w").write(text)
    ok = switched_off(os.path.join(d, "tree"), os.path.join(d, "obj")) == {"bsd/dev/a.c"}
    print(("ok   " if ok else "FAIL ") + "a driver the configuration leaves out is told from one it builds")
    fails += not ok
    # a new driver the build now compiles (16.5: in drivers/map, so in conf/files; ios-27: the copy list's build line;
    # the stub fork-conf-files.py writes nothing, so on ios-27 the conf line is added by hand below)
    repo = mk_repo("rnew", good_c, hdr, new_drv)
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", packs["ios-16.5"], "--repo", repo,
                        "--work", os.path.join(t, "w-new"), "--jobs", "2"], capture_output=True, text=True)
    ok = r.returncode == 1 and "FAIL bsd/dev/drv2.c (new to the build" in r.stdout
    print(("ok   " if ok else "FAIL ") + "ios-16.5: a new driver that does not compile" + ("" if ok else ": %s" % r.stdout))
    fails += not ok
    repo = mk_repo("rnew27", good_c, hdr, dict(new_drv, **{"tools/fork-conf-files.py":
        "import sys\nopen(sys.argv[2] + '/bsd/conf/files', 'a').write('bsd/dev/drv2.c optional x\\n')\n"}))
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", packs["ios-27"], "--repo", repo,
                        "--work", os.path.join(t, "w-new27"), "--jobs", "2"], capture_output=True, text=True)
    ok = r.returncode == 1 and "FAIL bsd/dev/drv2.c (new to the build" in r.stdout
    print(("ok   " if ok else "FAIL ") + "ios-27: a new copied driver that does not compile" + ("" if ok else ": %s" % r.stdout))
    fails += not ok
    # an unbuilt file (not in conf/files) that does not compile is not this check's business
    repo = mk_repo("runbuilt", good_c, hdr, {"drivers/soc/other.c": "int x = nope;\n",
                                             "drivers/map": "soc bsd/dev/drv.c\nsoc bsd/sys/drv.h\nsoc bsd/dev/other.h\n"})
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", packs["ios-27"], "--repo", repo,
                        "--work", os.path.join(t, "w-unbuilt"), "--jobs", "2"], capture_output=True, text=True)
    ok = r.returncode == 0
    print(("ok   " if ok else "FAIL ") + "ios-27: drivers/map is not the ios-27 tree's" + ("" if ok else ": %s" % r.stdout))
    fails += not ok
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "check", "--pack", os.path.join(t, "none.tgz"), "--repo",
                        os.path.join(t, "r0ios-27"), "--work", os.path.join(t, "w-none")], capture_output=True, text=True)
    ok = r.returncode == 2 and "no pack" in r.stdout
    print(("ok   " if ok else "FAIL ") + "a missing pack is an error, not a pass")
    fails += not ok
    # two checks of one pack on one machine: the second waits for the first, then passes
    w = os.path.join(t, "w-lock")
    held = os.path.join(w, os.path.basename(packs["ios-27"])[:-4])
    os.makedirs(held)
    with open(os.path.join(held, ".lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        pr = subprocess.Popen([sys.executable, os.path.abspath(__file__), "check", "--pack", packs["ios-27"], "--repo",
                               os.path.join(t, "r0ios-27"), "--work", w, "--jobs", "2"], stdout=subprocess.PIPE, text=True)
        first = pr.stdout.readline()
        waited = "waiting for it" in first and pr.poll() is None and not os.path.exists(os.path.join(held, "view"))
    rest = pr.communicate()[0]
    ok = waited and pr.returncode == 0
    print(("ok   " if ok else "FAIL ") + "a second check of the same pack waits for the first" + ("" if ok else ": rc %s\n%s%s" % (pr.returncode, first, rest)))
    fails += not ok
    runs = os.path.join(t, "runs")
    for rid, prof in (("20261219-0900-aaa-build-kernel-s9-ios27", "ios-27"), ("20261220-0700-bbb-build-kernel-s9-ios27", "ios-27"),
                      ("20261219-0800-ccc-build-ksyntax-s9-ios16", "ios-16.5")):
        os.makedirs(os.path.join(runs, rid, "ksyntax"))
        shutil.copy(packs[prof], os.path.join(runs, rid, "ksyntax", "starlte-" + prof + ".tgz"))
    dest = os.path.join(t, "cache")
    took = adopt(runs, dest)
    ok = bool(len(took) == 2 and os.path.isfile(os.path.join(dest, "starlte-ios-27.tgz")) and os.path.isfile(os.path.join(dest, "starlte-ios-16.5.tgz"))
              and not glob.glob(os.path.join(runs, "*", "ksyntax")) and "0700-bbb" in open(os.path.join(dest, "starlte-ios-27.tgz.from")).read())
    print(("ok   " if ok else "FAIL ") + "each profile's newest published pack is taken out of the runs, the older removed")
    fails += not ok
    a = host_args(["cc", "-arch", "arm64", "-o", "x.o", "-c", "-mlinker-version=1167.5", "-Xclang",
                   "-clang-vendor-feature=+a", "-I@B@/x", "-isysroot", "@S@/sdk", "-mios-version-min=18.5", "-g", "-MF", "d",
                   "y.c"], "/b", "/s", "clang")
    ok = a == ["clang", "--target=arm64-apple-ios18.5", "-fsyntax-only", "-w", "-ferror-limit=20"] + HOST_DEFINES + [
        "-I/b/x", "-isysroot", "/s/sdk", "y.c"]
    print(("ok   " if ok else "FAIL ") + "Apple-only arguments dropped, paths put back" + ("" if ok else ": %s" % a))
    fails += not ok
    shutil.rmtree(t, ignore_errors=True)
    print("ksyntax selftest: %s" % ("PASS" if not fails else "%d FAILED" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack")
    p.add_argument("--base", required=True, help="the build's top directory (@B@)")
    p.add_argument("--tree", required=True, help="the kernel source tree, relative to --base")
    p.add_argument("--target", default="arm64-apple-ios18.5", help="the host clang's target (ios-16.5: arm64-apple-ios16.5)")
    p.add_argument("--obj", required=True, help="the object directory with compile_commands.json, relative to --base")
    p.add_argument("--objroot", required=True, help="where the build's generated files are, relative to --base")
    p.add_argument("--profile", required=True)
    p.add_argument("--device", default="")
    p.add_argument("-o", "--out", required=True)
    p.add_argument("--fork-commit", default="")
    p.add_argument("--jobs", type=int, default=4)
    p.add_argument("--only", default="")
    c = sub.add_parser("check")
    c.add_argument("--pack")
    c.add_argument("--repo", default=ROOT)
    c.add_argument("--work", default=os.environ.get("KSYNTAX_WORK", os.path.join(PACK_DIR, "work")))
    c.add_argument("--jobs", type=int, default=max(1, min(4, os.cpu_count() or 1)))
    c.add_argument("--all", action="store_true")
    c.add_argument("--clang")
    sub.add_parser("selftest")
    opt = ap.parse_args()
    if opt.cmd == "pack":
        return pack(opt)
    if opt.cmd == "check":
        return check(opt)
    return selftest(opt)


if __name__ == "__main__":
    sys.exit(main() or 0)
