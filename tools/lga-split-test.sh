#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Dual boot on the Pixel 10 (tools/lga-split): the partition table's change and the f2fs volume's growing, on made-up disks, cut after
# every write (tools/lga_split_test.py); and split.py as the owner runs it, against a phone made of files (tools/lga_split_phone_test.py);
# and every state that commands cut again and again can leave (tools/lga_split_closure_test.py).
# Then the same with one mistake in each copy of the tool: every one has to fail, or the
# test would not have caught that mistake. No phone, no image of one, no network.
# usage: tools/lga-split-test.sh
set -e
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 lga_split_test.py lga-split
python3 lga_split_phone_test.py lga-split
python3 lga_split_closure_test.py lga-split
n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is> [<part of the phone's test>]
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp lga-split/*.py lga-split/phone-write.sh "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-split-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	if [ -n "$5" ]; then set -- "$@" lga_split_phone_test.py; else set -- "$@" "" lga_split_test.py; fi
	if timeout 300 python3 "$6" "$tmp/m$n" $5 >/dev/null 2>&1; then
		echo "lga-split-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-split-test: caught: $4"
	rm -rf "$tmp/m$n"
}
G=gpt.py
L=layout.py
F=f2fs.py
S=split.py
P=phone.py
W=phone-write.sh
mistake $G "return (h, a) if crc(a) == h.arraycrc else None" "return (h, a)" "entries taken without their CRC"
mistake $G "if crc(b[:16] + bytes(4) + b[20:92]) != h.crc or" "if" "a header taken without its CRC"
mistake $G "if a[1] != b[1] or" "if" "two copies that differ taken"
mistake $G "p.start <= at:" "p.start < at:" "partitions that overlap by a block taken"
mistake $G "p.start < h.first or" "" "a partition over the table taken"
mistake $G "if any(any(array[i:i + ENTRY])" "if False and any(any(array[i:i + ENTRY])" "a hole in the entries taken"
mistake $G "spare = ARRAY + blocks_of(HALF)" "spare = ARRAY" "the new entries written over the ones in use"
mistake $G "return [(1, primary_header(h, ARRAY, HALF, Table(h, a)), 'the old table, said to be 64 entries long')]" "return [(x, b, '') for x, b in _put(ARRAY, new.array())] + [(1, primary_header(h, ARRAY, FULL, new), '')]" "the table written in place"
mistake $G "return [(x, b, 'the new entries, beside the old ones') for x, b in _put(spare, new.array(HALF)) if disk.read(x) != b] + \\
               [(1, primary_header(h, spare, HALF, new), 'THE CHANGE: the header points at the new entries')]" "return [(1, primary_header(h, spare, HALF, new), '')] + [(x, b, '') for x, b in _put(spare, new.array(HALF)) if disk.read(x) != b]" "the header before its entries"
mistake $G "if raw[92:512] == array[92:512] else raw[92:]" "" "the bytes after the backup's header made up"
mistake $G "h.my, h.alt, h.array, h.count, h.arraycrc = disk.blocks - 1, 1," "h.my, h.alt, h.array, h.count, h.arraycrc = disk.blocks - 1, disk.blocks - 1," "a backup that does not name the primary"
mistake $G "if len(self.parts) > HALF:" "if len(self.parts) > 1:" "a phone's number of partitions refused"
mistake $L "if last[-1].end != t.header.last:" "if False:" "space after the last partition not noticed"
mistake $L "if any(a.end + 1 != b.start for a, b in zip(last, last[1:])):" "if False:" "room between the last partitions not noticed"
mistake $L "n.lower().startswith(('ios', 'darwin', 'scion', USER))" "False" "another tool's iOS partition not noticed"
mistake $L "if names[-len(e):] == e)" "if names[-1:] == e[-1:])" "a table with another end taken"
mistake $L "([ai] if ai and not drop_ai else [])" "[]" "the AI partition dropped without being told to"
mistake $L "size, bool(ai or not i)" "size, not i" "a later change with the AI partition said to need no wipe"
mistake $L "new.find(AI).raw != old.find(AI).raw:" "False:" "an AI partition that changes let through"
mistake $L "// MIB * MIB" "" "a border that is not on a whole MiB"
mistake $L "if size < least_user:" "if False:" "Android left without room"
mistake $L "if want < least_ios:" "if False:" "too little for iOS"
mistake $L "u.but(start=begin, end=border - 1)" "u.but(start=begin, end=border)" "userdata ending in iOS's first block"
mistake $L "u.but(start=begin, end=border - 1)" "u.but(end=border - 1)" "the AI partition's room left empty"
mistake $L "i.but(start=border) if i" "i.but(start=border, guid=uuid.uuid4().bytes_le) if i" "a new number for a partition that stays"
mistake $L "uuid.uuid5(uuid.UUID(bytes_le=t.header.guid), 'scion ' + name).bytes_le" "uuid.uuid4().bytes_le" "another plan each time"
mistake $L "if (a.type, a.guid, a.attr) != (b.type, b.guid, b.attr):" "if False:" "a partition turned into another"
mistake $L "[p.raw for p in old.parts if p.name not in OURS] != [p.raw for p in new.parts if p.name not in OURS]" "False" "a change to another partition let through"
mistake $F "for lba in (1, 0):" "for lba in (0,):" "one superblock of two"
mistake $F "cp.user + more * SEG)" "cp.user + more)" "blocks and segments mixed up"
mistake $F "struct.pack_into('<QQ', head, 0, cp.version + 1," "struct.pack_into('<QQ', head, 0, cp.version," "a checkpoint no newer than the old one"
mistake $F "other = sb.cp_at + sb.cp_at + SEG - cp.at" "other = cp.at" "the checkpoint in use written over"
mistake $F "if i in (0, cp.total - 1) else" "if i == 0 else" "a checkpoint without its end"
mistake $F "'<I', head, 32, free)" "'<I', head, 32, cp.free)" "the new segments not counted as free"
mistake $F "'<I', head, 32, free)" "'<I', head, 32, cp.free + more)" "the new segments counted as free twice, after Android had started"
mistake $F "if cp.user <= user and cp.free not in (free, free - more):" "if False:" "a wrong count of free segments taken"
mistake $F "and s not in cp.open" "" "a segment being written counted as free"
mistake $F "cp.journal.get(s, n)" "n" "the checkpoint's list of changed segments not counted"
mistake $F "half * second" "0" "the segment table's other copy read"
mistake $F ">> (7 - b % 8) & 1" ">> (b % 8) & 1" "the bits of the copy counted from the wrong end"
mistake $F "if not cp.flags & UMOUNT:" "if False:" "a volume still in use grown"
mistake $F "if cp.flags & (FSCK | ERROR | DISABLED):" "if False:" "a volume that wants a check grown"
mistake $F "if sb.devices:" "if False:" "a volume of two devices grown"
mistake $F "if blocks > most(disk):" "if False:" "a volume grown past its own tables"
mistake $F "if [s for c in cps for s in c.journal if s >= sb.main]:" "if False:" "a record of a segment that is gone taken along"
mistake $F "return sorted({s for c in checkpoints(disk, sb) for s in c.journal if s >= sb.main})" "return sorted({s for c in checkpoints(disk, sb) for s in c.journal if s > sb.main})" "the first segment past the end not noticed"
mistake $F "struct.pack_into('<I', s, 3068, fcrc(bytes(s[:3068])))" "pass" "the superblock's CRC left as it was"
# what the owner runs, against the made-up phone: the part of the test that has to notice is named
mistake $L "if blocks != STOCK_BLOCKS:" "if False:" "a larger phone taken" others
mistake $L "    if have != STOCK:" "    if False:" "a table that is not Google's taken" others
mistake $L "if (now[0].guid, now[0].first, now[0].last) != (old.header.guid, old.header.first, old.header.last):" "if False:" "the saved table of another disk written" wrong
mistake $S "if set(sums) != {ENDS, USER, USER8} or any(" "if any([] and " "a damaged save taken" wrong
mistake $S "put(os.path.join(where, n), b)" "put(os.path.join(where, n), b[:-1])" "a save that is short" wrong
mistake $S "        os.rmdir(where)" "        pass" "half a save left behind" full
mistake $S "== f2fs.MAGIC:" "!= f2fs.MAGIC:" "whether the AI packages are there said the wrong way round" full
mistake $S "layout.split(old, a.ios, a.drop_ai)[0]" "layout.split(old, a.ios, True)[0]" "the AI partition dropped by the command" wrong
mistake $S "    if a.yes != plan:" "    if False:" "any number taken for the plan's" wrong
mistake $S "    if a.yes is None:" "    if False:" "written without being told to" wrong
mistake $S "raise Refused('the phone\\'s table is not the saved one')" "pass" "a rehearsal on another table" wrong
mistake $S "if split and have.array() not in (old.array(), split.array()):" "if False:" "divided a second time, in another way" wrong
mistake $S "        raise Refused('the table is already so')" "        pass" "a second run that does not refuse" wrong
mistake $S "at = old.find(layout.USER).start" "at = old.find(layout.AI).start" "the wrong partition's beginning saved" wrong
mistake $S "for lba, b, _ in gpt.restore_primary(disk):" "for lba, b, _ in []:" "a broken primary table not mended" broken
mistake $P "if len(found) != 1:" "if not found:" "one of two phones taken" wrong
mistake $P "if prop['ro.product.device'] != MODEL:" "if False:" "another model taken" wrong
mistake $P "if prop['ro.build.id'] not in self.builds:" "if False:" "another build taken" wrong
mistake $P "if prop['ro.boot.flash.locked'] != '0':" "if False:" "a locked phone taken" wrong
mistake $P "if prop['sys.boot_completed'] != '1':" "if False:" "a phone that is still starting taken" wrong
mistake $P "int(level[1]) < BATTERY" "int(level[1]) < BATTERY - 1" "a battery of 59 % taken" wrong
mistake $P "r'^Update state: none\$'" "r'^Update state: '" "an unfinished update of Android taken" wrong
mistake $P "r'\\d+:0:0:0'" "r'\\d+:0:0:\\d'" "another unit taken" wrong
mistake $P "if size != BS or sectors % 8:" "if False:" "a unit with blocks of 512 bytes taken" wrong
mistake $P "if self.sh('cat %s/%s' % (THERE, name)) != b:" "if False:" "a bad copy on the phone not noticed" wrong
mistake $P "if not stat.S_ISREG(s.st_mode) or" "if" "a device opened as an image" wrong
mistake $W '[ "$(blockdev --getsz "$D")" = $((N * 8)) ] ||' 'true ||' "the phone's script not looking at the size" script
mistake $W '[ "$(ends)" = "$(cat "$W/before")" ] ||' 'true ||' "the phone's script writing over another table" script
mistake $W '{ [ "$at" -ge 1 ] && [ "$at" -le 5 ]; } || { [ "$at" -ge $((N - 5)) ] && [ "$at" -lt "$N" ]; } ||' 'true ||' "the phone's script writing outside the table" script
mistake $W '| sum)" = "$want" ] ||' '| sum)" = "$want" ] || true ||' "a write that did not arrive not noticed" wrong
mistake $W '[ "$(ends)" = "$(cat "$W/after")" ] ||' 'true ||' "the phone's script not looking at the end" script
mistake $W 'seek="$at" count=1' 'seek="$at" count=2' "two blocks written for one" cuts
mistake $G "w = [x for x in w if disk.read(x[0]) != x[1]]
    if w:                       # first" "w = [x for x in w if disk.read(x[0]) != x[1]]
    if w and same:              # first" "the backup table written last" order
echo "lga-split-test: $n mistakes, each caught"
