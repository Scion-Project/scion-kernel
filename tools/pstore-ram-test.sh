#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The kernel's log in one of Linux's persistent RAM zones (drivers/soc/pstore/hakios.pstore_ram.h; what the Pixel 10's
# kernel leaves for Android's pstore to show after a restart) on this machine: tools/pstore_ram_test.c built against
# it under the address and undefined-behaviour sanitizers and run against a zone read back the way Linux reads it
# (fs/pstore/ram_core.c), with the header checked after every single store. The header is plain C. Then the same test
# against copies of it with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/pstore-ram-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/pstore_ram_test.c -o "$2"
}
build drivers/soc/pstore "$tmp/pstore_ram_test"
"$tmp/pstore_ram_test"

n=0
H=hakios.pstore_ram.h
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/pstore/$H "$tmp/m$n/"
	python3 - "$tmp/m$n/$H" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pstore-ram-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pstore-ram-test: NOT CAUGHT: $3" >&2
		[ -n "$ALL" ] || exit 1
	else
		echo "pstore-ram-test: caught: $3"
	fi
}
mistake '#define PSTORE_RAM_SIG          0x43474244u' '#define PSTORE_RAM_SIG          0x44424743u' 'the signature in the other byte order'
mistake '#define PSTORE_RAM_HEADER       12u' '#define PSTORE_RAM_HEADER       8u' 'the bytes begun inside the header'
mistake '#define PSTORE_RAM_START_AT     4u' '#define PSTORE_RAM_START_AT     8u' 'start stored where size is'
mistake '#define PSTORE_RAM_SIZE_AT      8u' '#define PSTORE_RAM_SIZE_AT      4u' 'size stored where start is'
mistake '#define PSTORE_RAM_MIN_ZONE     (PSTORE_RAM_HEADER + 16u)' '#define PSTORE_RAM_MIN_ZONE     1u' 'a zone smaller than its header opened'
mistake 'return sig == PSTORE_RAM_SIG && size <= ring && start <= size;' 'return sig != 0 && size <= ring && start <= size;' 'any signature taken for a zone'
mistake 'return sig == PSTORE_RAM_SIG && size <= ring && start <= size;' 'return sig == PSTORE_RAM_SIG && ring != 0 && start <= size;' 'a size over the ring kept'
mistake 'return sig == PSTORE_RAM_SIG && size <= ring && start <= size;' 'return sig == PSTORE_RAM_SIG && size <= ring && start <= ring;' 'a start over the size kept'
mistake 'return sig == PSTORE_RAM_SIG && size <= ring && start <= size;' 'return sig == PSTORE_RAM_SIG && size < ring && start <= size;' 'a full ring thrown away'
mistake '	if (zone_size < PSTORE_RAM_MIN_ZONE) {
		return -1;
	}' '' 'too small a zone opened'
mistake 'ring = zone_size - PSTORE_RAM_HEADER;' 'ring = zone_size;' 'the ring as long as the zone: the last bytes past its end'
mistake '		p->used = size;' '		p->used = 0;' 'what was there forgotten: the shim'"'"'s lines lost'
mistake 'p->at = size == ring ? start % ring : size;' 'p->at = start;' 'the shim'"'"'s form (start 0) written over from its first byte'
mistake 'p->at = size == ring ? start % ring : size;' 'p->at = size == ring ? 0 : size;' 'a full ring gone on at its first byte, not its oldest'
mistake '		p->used = p->at = 0;' '		p->used = 0;' 'a new zone begun wherever the last writer was'
mistake '		p->wr32(p->ctx, PSTORE_RAM_SIG_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_START_AT, 0);' '		p->wr32(p->ctx, PSTORE_RAM_START_AT, 0);' 'a new zone made under the old signature: a restart then shows rubbish as a log'
mistake '		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_SIG_AT, PSTORE_RAM_SIG);' '		p->wr32(p->ctx, PSTORE_RAM_SIG_AT, PSTORE_RAM_SIG);
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, 0);' 'the signature stored before the size is'
mistake '		p->wr32(p->ctx, PSTORE_RAM_START_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, 0);' '		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, 0);' 'a new zone with the old start'
mistake '	p->ring = ring;
	return p->used;' '	return p->used;' 'the zone never opened: nothing is written'
mistake '	if (p->ring == 0) {
		return;
	}
	p->wr8' '	p->wr8' 'a writer not opened writes'
mistake 'p->wr8(p->ctx, PSTORE_RAM_HEADER + p->at, c);' 'p->wr8(p->ctx, p->at, c);' 'the bytes written over the header'
mistake 'p->at = p->at + 1 == p->ring ? 0 : p->at + 1;' 'p->at = p->at + 1;' 'the ring never wraps: bytes past the zone'
mistake 'p->at = p->at + 1 == p->ring ? 0 : p->at + 1;' 'p->at = p->at == p->ring ? 0 : p->at + 1;' 'the ring wraps a byte late'
mistake '	if (p->used < p->ring) {' '	if (p->used <= p->ring) {' 'the size grown past the ring'
mistake '		p->used++;
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, p->used);
	}
	p->wr32(p->ctx, PSTORE_RAM_START_AT, p->at);' '		p->used++;
		p->wr32(p->ctx, PSTORE_RAM_START_AT, p->at);
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, p->used);
		return;
	}
	p->wr32(p->ctx, PSTORE_RAM_START_AT, p->at);' 'start stored before size: a restart between the two leaves a zone Linux throws away'
mistake '		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, p->used);
	}' '	}' 'the size never stored: Linux sees an empty log'
mistake '	}
	p->wr32(p->ctx, PSTORE_RAM_START_AT, p->at);
}' '	}
}' 'start never stored: a wrapped log read from the wrong byte'
echo "pstore-ram-test: all $n mistakes were caught"
