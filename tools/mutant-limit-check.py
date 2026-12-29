#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Every broken variant a host test runs has a time limit.

A rule broken on purpose can make a loop endless. Without a limit that variant runs until somebody notices, and it goes
on after the test that started it was stopped. A variant that runs out of time counts as caught, like one that fails.

The other half is that `timeout` has to be there and work: where it is missing the shell answers 127, and every broken
variant looks caught although none was run (a Mac has it from Homebrew's coreutils only).

usage: tools/mutant-limit-check.py [--self-test]
"""
import re
import subprocess
import sys

# a program the test built, in one of the names the tests give their scratch directory, run for its answer alone (its output
# goes to a file or nowhere): `if "$tmp/m$n/test" >/dev/null` and its kin
RUN = re.compile(r'(?:^\s*|\bif\s+|&&\s*)(?:[A-Z_]+=\S+\s+)*"\$\{?(?:tmp|TMP|T|t|W|m|d|V)\}?/[^"\s]*"[^|;]*?(?:\d?>\s*(?:/dev/null|"\$))')


def unlimited(text):
    """The lines (number, text) that run a broken variant with no limit. A variant is what an `if` hopes will fail: the
    program as it should be is run bare, or with `if !`."""
    found = []
    lines = text.split("\n")
    for number, line in enumerate(lines, 1):
        code = line.split(" #")[0]
        of_if = re.match(r"^\s*if\s+(?!!)", code) or (number > 1 and re.match(r"^\s*if\s+(?!!).*\\$", lines[number - 2]))
        if of_if and RUN.search(code) and not re.search(r"\btimeout\s+\d", code):
            found.append((number, line.strip()))
    return found


def limit_works():
    """None, or why `timeout` cannot be relied on."""
    try:
        rc = subprocess.run(["timeout", "1", "sleep", "10"]).returncode
    except FileNotFoundError:
        return "there is no `timeout` in PATH (on a Mac: brew install coreutils): every broken variant would count as caught"
    return None if rc == 124 else "`timeout 1 sleep 10` answered %d, not 124" % rc


def self_test():
    bad = ['\tif "$tmp/m$n/test" >/dev/null 2>&1; then', '\tif "$tmp/broken" > "$tmp/out" 2>&1; then',
           '\tif FIRST_FAILURE=1 "$tmp/broken" > "$tmp/out" 2>&1; then', '\tif ASAN_OPTIONS=detect_leaks=0 "$tmp/m$n/t" >/dev/null 2>&1; then',
           '\tif build "$W/v" "$W/v/t" >/dev/null 2>&1 && "$W/v/t" >/dev/null 2>&1; then',
           '\tif build "$a" && \\\n\t    "$tmp/m$n/t" > "$tmp/m$n/run.log" 2>&1; then']
    good = ['\tif timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then', '\tif X=1 timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then',
            '\tif cmp -s "$h" "$tmp/$h"; then', '"$tmp/test"', '\tif ! build "$tmp/m" >"$tmp/m.log" 2>&1; then',
            'if ! "$tmp/test" > "$tmp/log" 2>&1; then', 'if "$HERE/build-tool.sh" "$TMP/tool" > /dev/null; then',
            '\tif [ -f "$tmp/x" ]; then echo y > "$tmp/z"; fi']
    wrong = [t for t in bad if not unlimited(t)] + [t for t in good if unlimited(t)]
    for t in wrong:
        print("mutant-limit-check: self-test: wrong answer for:", t)
    print("mutant-limit-check: self-test: %d of %d right" % (len(bad + good) - len(wrong), len(bad + good)))
    return 1 if wrong else 0


def main():
    if "--self-test" in sys.argv[1:]:
        return self_test()
    status = 0
    why = limit_works()
    if why:
        print("mutant-limit-check:", why)
        status = 1
    files = subprocess.run(["git", "ls-files", "*.sh"], capture_output=True, text=True, check=True).stdout.split("\n")
    for path in filter(None, files):
        with open(path, encoding="utf-8", errors="replace") as f:
            for number, line in unlimited(f.read()):
                print("%s:%d: a broken variant without a time limit (put `timeout 60` in front): %s" % (path, number, line))
                status = 1
    if not status:
        print("mutant-limit-check: every broken variant has a time limit, and `timeout` works")
    return status


if __name__ == "__main__":
    sys.exit(main())
