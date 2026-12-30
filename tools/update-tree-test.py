#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""xnu/update-tree.sh: a kernel tree follows the profile's fork_commit, and nothing of its owner's is lost. A small made-up
fork and profile; then copies of the script each with one rule broken on purpose: every one must fail this test. No network;
temporary directories only."""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
BEGIN = "# HakiOS drivers: made by tools/hakios-config.py kernel from drivers/*/conf. Edit those, not these lines."
END = "# end of the HakiOS drivers"
SCRIPTS = ("update-tree.sh", "generated-edits.py", "fork.sh")
# the profile, from the file "profile" next to tools/ ("key value" lines)
PROFILE = """import sys
rows = dict(l.rstrip("\\n").split(" ", 1) for l in open(__file__[:-len("tools/os-profile.py")] + "profile"))
v = rows.get(sys.argv[2]) if sys.argv[1] == "get" else "test"
print(v) if v else sys.exit(1)
"""


def git(where, *args):
    env = {**os.environ, "GIT_CONFIG_GLOBAL": "/dev/null", "GIT_CONFIG_SYSTEM": "/dev/null"}
    who = ["-c", "user.name=t", "-c", "user.email=t@t", "-c", "init.defaultBranch=main"]
    return subprocess.run(["git", *who, "-C", str(where), *args], check=True, capture_output=True, text=True, env=env).stdout.strip()


def files(extra="", block=()):
    return "\n".join(["bsd/a.c standard" + extra, BEGIN, *block, END, "bsd/z.c standard", ""])


class World:
    """a fork with commits a and b, a repository whose profile pins one of them, and a tree made at a"""

    def __init__(self, root, scripts):
        self.root, self.fork, self.repo = root, root / "fork", root / "repo"
        for d in (self.fork / "bsd/conf", self.fork / "iokit/conf", self.fork / "iokit/Kernel", self.repo / "tools", self.repo / "xnu/patches"):
            d.mkdir(parents=True)
        git(self.fork, "init", "-q")
        git(self.fork, "config", "uploadpack.allowAnySHA1InWant", "true")
        handoff = (REPO / "xnu/patches/display-handoff/apply.py").read_text()
        anchor = {}
        exec("\n".join(line for line in handoff.split("\n") if line.startswith("ANCHOR")), anchor)
        (self.fork / "iokit/Kernel/MiniIOMobileFramebuffer.cpp").write_text("one\n" + anchor["ANCHOR"] + "\ntwo\n")
        (self.fork / "bsd/conf/files").write_text(files())
        (self.fork / "iokit/conf/files").write_text(files())
        (self.fork / "Makefile").write_text("all:\n")
        self.a = self.commit("a")
        # b changes each file that a build writes into, and has a new header
        (self.fork / "bsd/conf/files").write_text(files(" # b"))
        (self.fork / "iokit/conf/files").write_text(files(" # b"))
        (self.fork / "iokit/Kernel/MiniIOMobileFramebuffer.cpp").write_text("ONE\n" + anchor["ANCHOR"] + "\ntwo\n")
        (self.fork / "new.h").write_text("b\n")
        self.b = self.commit("b")
        (self.repo / "tools/os-profile.py").write_text(PROFILE)
        shutil.copytree(REPO / "xnu/patches/display-handoff", self.repo / "xnu/patches/display-handoff")
        for name in SCRIPTS:
            (self.repo / "xnu" / name).write_text(scripts[name])
        self.tree = self.repo / "tree"
        self.pin(self.a)
        self.sh("HERE=$PWD/xnu; . xnu/fork.sh; fork_checkout $PWD/tree")

    def commit(self, name):
        git(self.fork, "add", "-A")
        git(self.fork, "commit", "-qm", name)
        return git(self.fork, "rev-parse", "HEAD")

    def pin(self, commit, **more):
        rows = {"src": "tree", "xnu_fork": "file://%s" % self.fork, "fork_branch": "main", "fork_commit": commit, **more}
        (self.repo / "profile").write_text("".join("%s %s\n" % r for r in rows.items()))

    def sh(self, script):
        subprocess.run(["bash", "-ec", script], cwd=self.repo, check=True, capture_output=True, text=True)

    def build(self):
        """what tools/make-kernel.sh writes into the tree's tracked files"""
        for c in ("bsd", "iokit"):
            p = self.tree / c / "conf/files"
            p.write_text(p.read_text().replace(END, "%s/dev/hakios.x.c standard\n%s" % (c, END)))
        self.sh("python3 xnu/patches/display-handoff/apply.py tree")

    def update(self, **env):
        p = subprocess.run(["bash", "xnu/update-tree.sh"], cwd=self.repo, capture_output=True, text=True,
                           env={**{k: v for k, v in os.environ.items() if k != "XNU_SRC"}, **env})
        return p.returncode, p.stdout + p.stderr

    def head(self):
        return git(self.tree, "rev-parse", "HEAD")


def check(scripts):
    """the failures of one copy of the scripts"""
    failed = []

    def world(name, act):
        with tempfile.TemporaryDirectory() as d:
            w = World(Path(d).resolve(), scripts)
            try:
                bad = [what for what, ok in act(w) if not ok]
            except (OSError, subprocess.CalledProcessError) as e:
                bad = [str(e)]
            failed.extend("%s: %s" % (name, b) for b in bad)

    def same(w):
        w.build()
        before = (w.tree / "bsd/conf/files").read_text()
        rc, out = w.update(XNU_FORK_URL="file:///nowhere")
        yield "a tree at the pin: nothing done, no network", rc == 0 and out == "" and (w.tree / "bsd/conf/files").read_text() == before

    def moved(w):
        w.build()
        w.pin(w.b)
        rc, out = w.update()
        yield "moved: " + out, rc == 0 and w.head() == w.b and (w.tree / "new.h").is_file()
        yield "the new commit's own text", git(w.tree, "status", "--short", "-uno") == ""
        w.build()
        w.pin(w.a)
        rc, out = w.update()
        yield "and back, to an older pin: " + out, rc == 0 and w.head() == w.a

    def before_record(w):
        (w.tree / ".git/scion-fork-commit").unlink()
        w.build()
        w.pin(w.b)
        rc, out = w.update()
        yield "a tree from before the record is moved: " + out, rc == 0 and w.head() == w.b

    def own_commit(w):
        for record in (True, False):
            if not record:
                (w.tree / ".git/scion-fork-commit").unlink()
            (w.tree / "Makefile").write_text("mine %s\n" % record)
            git(w.tree, "commit", "-qam", "mine")
            mine = w.head()
            w.pin(w.b)
            rc, out = w.update()
            yield "a commit of one's own stays (record %s): %s" % (record, out), rc == 0 and w.head() == mine and "your own" in out

    def own_checkout(w):
        # a commit of the fork that was fetched and checked out by hand, to try it
        git(w.tree, "fetch", "-q", "--depth", "1", "origin", w.b)
        git(w.tree, "checkout", "-q", "-B", "hakios", w.b)
        rc, out = w.update()
        yield "a commit checked out by hand stays: " + out, rc == 0 and w.head() == w.b

    def edit_elsewhere(w):
        w.build()
        (w.tree / "Makefile").write_text("edited\n")
        w.pin(w.b)
        rc, out = w.update()
        yield "an edit is carried over: " + out, rc == 0 and w.head() == w.b and (w.tree / "Makefile").read_text() == "edited\n"

    def edit_in_the_way(w):
        for name in ("bsd/conf/files", "iokit/Kernel/MiniIOMobileFramebuffer.cpp"):
            w.build()
            p = w.tree / name
            p.write_text(p.read_text() + "bsd/mine.c standard\n")
            text = p.read_text()
            w.pin(w.b)
            rc, out = w.update()
            yield "an edit in the way stops it (%s): %s" % (name, out), rc == 1 and w.head() == w.a and p.read_text() == text
            git(w.tree, "checkout", "-q", "HEAD", "--", ".")

    def untracked_in_the_way(w):
        (w.tree / "new.h").write_text("mine\n")
        w.pin(w.b)
        rc, out = w.update()
        yield "a new file in the way stops it: " + out, rc == 1 and w.head() == w.a and (w.tree / "new.h").read_text() == "mine\n"

    def offline(w):
        w.pin(w.b)
        rc, out = w.update(XNU_FORK_URL="file:///nowhere")
        yield "not fetched: the build stops: " + out, rc == 1 and w.head() == w.a and "XNU_TREE_KEEP=1" in out
        rc, out = w.update(XNU_TREE_KEEP="1")
        yield "XNU_TREE_KEEP=1: " + out, rc == 0 and w.head() == w.a

    def staged(w):
        w.pin(w.b, fork_copy="profiles/x.copy")
        rc, out = w.update()
        yield "a profile that stages files is refused: " + out, rc == 1 and w.head() == w.a

    for act in (same, moved, before_record, own_commit, own_checkout, edit_elsewhere, edit_in_the_way, untracked_in_the_way, offline, staged):
        world(act.__name__, act)
    return failed


MUTANTS = [
    ("the tree is never moved", "update-tree.sh", 'if [ "$AT" = "$FORK_COMMIT" ]; then', "if true; then"),
    ("every tree is taken for ours", "update-tree.sh", "ours=0\n", "ours=1\n"),
    ("a tree without the record is not known", "update-tree.sh", 'elif grep -qx "$AT" "$GITDIR/shallow" 2>/dev/null &&', "elif false &&"),
    ("local edits thrown away", "update-tree.sh", "git checkout -q -B hakios", "git checkout -q -f -B hakios"),
    ("the build's own text counts as an edit", "generated-edits.py", "    if generated:", "    if False:"),
    ("any edit counts as the build's text", "generated-edits.py", "    if generated:", "    if True:"),
    ("the record is not renewed after a move", "update-tree.sh", 'fork_record\necho "update-tree: $DIR', 'echo "update-tree: $DIR'),
    ("a failed fetch goes on", "update-tree.sh", 'builds the tree as it is" >&2\n\texit 1\n}\n# What', 'builds the tree as it is" >&2\n\texit 0\n}\n# What'),
    ("a profile that stages files is moved", "update-tree.sh", "|| true)$(_scion_profile_get fork_copy || true)\" ]", "|| true)\" ]"),
]

scripts = {name: (REPO / "xnu" / name).read_text() for name in SCRIPTS}
failed = check(scripts)
for f in failed:
    print("update-tree-test: FAILED: %s" % f)
if failed:
    sys.exit(1)
for i, (why, name, old, new) in enumerate(MUTANTS, 1):
    if scripts[name].count(old) != 1:
        print("update-tree-test: wrong copy %d (%s): its text is not in %s once" % (i, why, name))
        sys.exit(1)
    if not check({**scripts, name: scripts[name].replace(old, new)}):
        print("update-tree-test: wrong copy %d (%s): NOT CAUGHT" % (i, why))
        sys.exit(1)
    print("update-tree-test: wrong copy %d (%s): caught" % (i, why))
print("update-tree-test: ok (%d wrong copies caught)" % len(MUTANTS))
