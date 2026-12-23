#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Dual boot on the Pixel 10 (tools/lga-split): the partition table's change and the f2fs volume's growing, on made-up disks, cut after
# every write (tools/lga_split_test.py). Then the same with one mistake in each copy of the tool: every one has to fail, or the
# test would not have caught that mistake. No phone, no image of one, no network.
# usage: tools/lga-split-test.sh
set -e
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 lga_split_test.py lga-split
n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp lga-split/*.py "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-split-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	if timeout 120 python3 lga_split_test.py "$tmp/m$n" >/dev/null 2>&1; then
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
mistake $L "if last.end != t.header.last:" "if False:" "space after userdata not noticed"
mistake $L "if slot.name not in (AI, SYSTEM) or" "if" "an unknown partition before userdata taken"
mistake $L "if t.find(AI):" "if False:" "space taken from a volume of two devices"
mistake $L "// SEGMENT * SEGMENT" "" "a border that is not a segment's"
mistake $L "if size < least_user:" "if False:" "Android left without room"
mistake $L "if want < least_ios:" "if False:" "too little for iOS"
mistake $L "p.but(end=start - 1)" "p.but(end=start)" "userdata ending in iOS's first block"
mistake $L "ios = d.but(start=start)" "ios = d.but(start=start, guid=uuid.uuid4().bytes_le)" "a new number for a partition that stays"
mistake $L "if q.name not in (AI, SYSTEM, USER, DATA) or q.attr != p.attr:" "if False:" "a change to another partition let through"
mistake $L "if p.name != DATA:" "if False:" "a partition nobody knows let through"
mistake $L "p.name.lower().startswith(('ios', 'darwin', 'scion'))" "False" "another tool's iOS partition not noticed"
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
mistake $S "if not stat.S_ISREG(s.st_mode):" "if False:" "a device opened for writing"
mistake $S "if (now[0].guid, now[0].first, now[0].last) != (old.header.guid, old.header.first, old.header.last):" "if False:" "the saved table of another disk written"
mistake $S "    layout.changed(old, gpt.Table(*now)) " "    pass " "the saved table of a disk with another partition written"
mistake $S "gpt.read_copy(disk, 1) or gpt.read_copy(disk, blocks - 1)" "gpt.read_copy(disk, 1)" "a disk with only its backup table given up"
mistake $S "new = _same_guid(new, gpt.Table(*now))" "pass" "going on after a cut makes another partition"
mistake $S "a.used * GIB * 1.1 > size:" "False:" "Android's data not fitting not noticed"
echo "lga-split-test: $n mistakes, each caught"
