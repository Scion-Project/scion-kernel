#!/bin/sh
# tools/ios27/metal/oslog-mask-test.sh: sbmtlc.c's formatter of os_log's argument buffer (the capture that
# /private/var/local/oslog-clients turns on) against buffers made here, on the host.
# A "%{..., mask.hash}" conversion puts an item of type 7 (8 bytes, the mask's name) in front of its own argument. Read as
# the argument, its bytes were followed as an object's address under %@: MobileSafari died in the formatter 3 s after its
# launch on 12 December (fault address = the bytes "hash" + 8).
#   1. a mask item is passed over: the conversion prints its own argument, and the arguments after it stay in step;
#   2. %@ follows an address only when the item says it is an object; anything else is printed as a number;
#   3. what worked before still does (%d %s %@ %.*s %x, a null object, an argument that is missing).
# The formatter is taken out of sbmtlc.c as it stands (from the enum of item types to capture()) and built with a stand-in
# for CoreFoundation that knows the test's own objects and stops the run on any other address (what the phone answers with
# a fault).
# The twins: the same checks on a copy without the mask rule, and on a copy without the object rule; each must fail (else
# the checks check nothing).
# Linux or macOS; needs a C compiler, awk and sed.   sh tools/ios27/metal/oslog-mask-test.sh
set -u
M=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/sb-oslog-mask.XXXXXX"); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}

cat > "$T/head.c" <<'H'
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef const void *CFTypeRef;
typedef const void *CFStringRef;
enum { kCFStringEncodingUTF8 = 0x08000100 };
struct obj { unsigned long magic; int is_string; const char *text; };
#define MAGIC 0x5c10bULL
static struct obj a_string = { MAGIC, 1, "a string" }, a_thing = { MAGIC, 0, "<thing 1>" };
static const struct obj *known(CFTypeRef p)
{
	if (p != (CFTypeRef)&a_string && p != (CFTypeRef)&a_thing) {
		printf("FOLLOWED an address that is no object: %p\n", p);
		exit(3);
	}
	return p;
}
static unsigned long CFStringGetTypeID(void) { return 7; }
static unsigned long CFGetTypeID(CFTypeRef p) { return known(p)->is_string ? 7 : 1; }
static int CFStringGetCString(CFStringRef s, char *out, long cap, int enc)
{
	(void)enc;
	snprintf(out, (size_t)cap, "%s", known(s)->text);
	return 1;
}
static CFStringRef CFCopyDescription(CFTypeRef p) { return known(p); }
static void CFRelease(CFTypeRef p) { (void)p; }
H

cat > "$T/tail.c" <<'E'
static uint8_t buf[256];
static uint32_t used;
static void start(void) { used = 2; buf[0] = 0; buf[1] = 0; }
static void item(int type, const void *bytes, int size)
{
	buf[used] = (uint8_t)(type << 4 | 2); /* 2: the public flag */
	buf[used + 1] = (uint8_t)size;
	memcpy(buf + used + 2, bytes, (size_t)size);
	used += 2 + (uint32_t)size;
	buf[1]++;
}
static void mask(void) { item(7, "hash\0\0\0", 8); }
static void object(const void *p) { item(4, &p, 8); }
static void string(const char *s) { item(2, &s, 8); }
static void i32(int v) { item(0, &v, 4); }
static void i64(long long v) { item(0, &v, 8); }
static void count(int v) { item(1, &v, 4); }
static int bad;
static void expect(const char *what, const char *fmt, const char *want)
{
	char out[512];
	format(out, sizeof(out), fmt, buf, used);
	if (strcmp(out, want)) {
		printf("  %s\n    format  %s\n    got     %s\n    wanted  %s\n", what, fmt, out, want);
		bad = 1;
	}
}
int main(void)
{
	/* 1. the mask item */
	start(); mask(); object(&a_string);
	expect("a masked object", "name %{public, mask.hash}@", "name a string");
	start(); mask(); object(&a_thing); i32(42); string("tail");
	expect("the arguments after a masked object", "%{mask.hash}@ then %d and %s", "<thing 1> then 42 and tail");
	start(); i32(7); mask(); string("word"); mask(); object(&a_string); i32(9);
	expect("two masks in one line", "%d %{mask.hash}s %{private, mask.hash}@ %d", "7 word a string 9");
	start(); mask(); i64(0x1234);
	expect("a masked number", "%{mask.hash}llx", "0x1234");
	/* 2. %@ and an item that is no object */
	start(); i64(0x68736168);
	expect("%@ given a number", "%@", "<arg type 0: 0x68736168>");
	{
		char want[64];
		const char *s = "text";
		snprintf(want, sizeof(want), "<arg type 2: 0x%llx>", (unsigned long long)(uintptr_t)s);
		start(); string(s);
		expect("%@ given a C string", "%@", want);
	}
	/* 3. as before */
	start(); i32(-5); string("s"); object(&a_thing); count(3); string("abcdef"); i32(255);
	expect("the plain conversions (a %.*s count is passed over, the string printed whole)", "%d %s %@ %.*s %x", "-5 s <thing 1> abcdef 0xff");
	start(); object(NULL);
	expect("a null object", "%@", "(null)");
	start(); i32(1);
	expect("an argument that is missing", "%d %d 100%%", "1 <?> 100%");
	return bad;
}
E

# build <sbmtlc.c> <name>: the formatter of that source, with the stand-in and the cases; prints the binary's path
build() {
	awk '/^enum \{ T_SCALAR = 0/ { on=1 } /^static void capture\(/ { on=0 } on' "$1" > "$T/$2-mid.c"
	[ -s "$T/$2-mid.c" ] || { echo "  no formatter found in $1" >&2; return 1; }
	cat "$T/head.c" "$T/$2-mid.c" "$T/tail.c" > "$T/$2.c"
	$CC -std=c11 -O1 -Wall -Wno-unused-function -o "$T/$2" "$T/$2.c" || return 1
}

fail=0
echo "sbmtlc.c's os_log formatter: mask items, and %@ only on objects"
if build "$M/sbmtlc.c" now && "$T/now"; then echo "  ok"; else echo "  FAILED"; fail=1; fi

echo "twin 1: without the mask rule (must fail)"
sed 's/ || args\[ai\].type == T_MASK)/ || 0)/' "$M/sbmtlc.c" > "$T/nomask.c"
cmp -s "$M/sbmtlc.c" "$T/nomask.c" && { echo "  the twin is the same as the source: the mask rule is not where this test looks"; fail=1; }
if build "$T/nomask.c" twin1 && timeout 60 "$T/twin1" > "$T/twin1.out" 2>&1; then echo "  the twin passes: the checks check nothing"; fail=1; else sed 's/^/  | /' "$T/twin1.out" | head -6; echo "  fails, as it must"; fi

echo "twin 2: %@ follows whatever the item holds (must fail)"
sed 's/if (a->type != T_OBJECT) {/if (0) {/' "$M/sbmtlc.c" > "$T/noobj.c"
cmp -s "$M/sbmtlc.c" "$T/noobj.c" && { echo "  the twin is the same as the source: the object rule is not where this test looks"; fail=1; }
if build "$T/noobj.c" twin2 && timeout 60 "$T/twin2" > "$T/twin2.out" 2>&1; then echo "  the twin passes: the checks check nothing"; fail=1; else sed 's/^/  | /' "$T/twin2.out" | head -6; echo "  fails, as it must"; fi

[ $fail = 0 ] && echo "oslog-mask-test: all passed" || echo "oslog-mask-test: FAILED"
exit $fail
