#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/extern-check.py: which lines are extern declarations, what they are named, and the list that only shrinks.
Synthetic sources and diffs; no network."""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("extern_check", os.path.join(HERE, "extern-check.py"))
ec = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ec)

failed = []


def expect(what, got, want):
    if got != want:
        failed.append(f"{what}: got {got!r}, expected {want!r}")


# names
for decl, name in [
    ("extern void foo(void);", "foo"),
    ("extern kern_return_t attach(uint32_t intid, void (*handler)(void *c), void *context);", "attach"),
    ("extern int (**hfs_vnodeop_p) (void *);", "hfs_vnodeop_p"),
    ("extern lck_grp_t *  group;", "group"),
    ("extern unsigned char iso_font[256 * 16];", "iso_font"),
    ("extern void panic(const char *s, ...) __printflike(1,2) __dead2;", "panic"),
    ("extern uint32_t x __attribute__((section(\"a\")));", "x"),
    ("extern struct made { uint64_t address, size; } gMade[32];", "gMade"),
    ('extern "C" void flush_dcache64(addr64_t addr, unsigned count, int phys);', "flush_dcache64"),
    ("extern int sweet_copy_cas128(user_addr_t a,\n\tconst uint64_t e[2]);", "sweet_copy_cas128"),
]:
    expect(decl, ec.symbol(decl), name)

# what is a declaration
lines = [
    'extern "C" {',                         # a block, not a declaration
    'extern "C"',
    "/* extern void in_comment(void);",
    "   extern void still_comment(void); */",
    "// extern void line_comment(void);",
    "\textern int block_scope;",
    "extern int split(int a,",
    "                 int b);",
    "static int not_extern(void);",
]
expect("declarations", ec.declarations(lines), [(5, "block_scope"), (6, "split")])

# the fork: only the lines it adds, only sources, not Apple's ports
diff = """diff --git a/bsd/dev/a.c b/bsd/dev/a.c
--- a/bsd/dev/a.c
+++ b/bsd/dev/a.c
@@ -10,0 +11,2 @@
+extern void added(void);
+int x;
@@ -20,1 +22,0 @@
-extern void removed(void);
diff --git a/bsd/sys/a.h b/bsd/sys/a.h
--- /dev/null
+++ b/bsd/sys/a.h
@@ -0,0 +1 @@
+extern void in_a_header(void);
diff --git a/bsd/sweet_hfs/core/hfs_cnode.c b/bsd/sweet_hfs/core/hfs_cnode.c
--- /dev/null
+++ b/bsd/sweet_hfs/core/hfs_cnode.c
@@ -0,0 +1 @@
+extern int prtactive;
diff --git a/iokit/K.cpp b/iokit/K.cpp
--- a/iokit/K.cpp
+++ b/iokit/K.cpp
@@ -1,0 +2,3 @@
+extern "C" void start(void);
+extern int two_lines(int a,
+                     int b);
"""
expect("fork", ec.fork_found(diff),
       {("fork:bsd/dev/a.c", "added"), ("fork:iokit/K.cpp", "start"), ("fork:iokit/K.cpp", "two_lines")})

# the list: a new extern fails, a stale entry fails, --shrink drops the stale entry and keeps comments and notes
found = {("fork:bsd/dev/a.c", "added"), ("drivers/x/y.c", "kept"), ("drivers/x/y.c", "new")}
lines = ["# header", "fork:bsd/dev/a.c added  # a note", "drivers/x/y.c kept", "drivers/x/y.c gone", ""]
allow = {(l.split()[0], l.split()[1]): n for n, l in enumerate(lines, 1) if l and not l.startswith("#")}
errors = ec.check(found, allow)
expect("errors", len(errors), 2)
expect("new extern", any("drivers/x/y.c: `extern` new" in e for e in errors), True)
expect("stale entry", any(":4: drivers/x/y.c no longer declares gone" in e for e in errors), True)
kept, gone = ec.shrink(lines, allow, found)
expect("shrink", (kept, gone), (["# header", "fork:bsd/dev/a.c added  # a note", "drivers/x/y.c kept", ""], 1))
expect("clean", ec.check(found - {("drivers/x/y.c", "new")}, {k: n for k, n in allow.items() if k[1] != "gone"}), [])

for f in failed:
    print("FAIL", f)
print("extern-check-test: %s" % ("FAILED" if failed else "ok"))
sys.exit(1 if failed else 0)
