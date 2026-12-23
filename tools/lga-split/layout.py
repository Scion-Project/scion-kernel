# SPDX-License-Identifier: MIT-0
"""What the Pixel 10's biggest unit (LUN 0) looks like, and the changes to it this tool knows.

    stock:  ... userdata_exp.ai (8 GiB) | userdata ..............................
    ours:   ... userdata_exp.ai (8 GiB) | userdata ................ | ios

userdata_exp.ai holds Google's packages for the AI features. Its entry stays as it is, bit for bit, like every one before it, and nothing
here writes into it. userdata only ends earlier. That needs a wipe of Android, and so does every later move of the border: Android's
/data is one volume of both partitions, which the kernel cannot make smaller. `drop_ai` gives the AI partition's room to userdata: then
Android makes /data of userdata alone, and the border can move without a wipe.
One partition for iOS, because the kernel mounts one HFS volume with the root and all of iOS's data (ufs_root=ios ufs_native_allow=ios);
it writes only where the name begins with ios, scion or darwin.
"""
import uuid

from gpt import BS, Refused, Table

GIB = (1 << 30) // BS
SEGMENT = 512                   # blocks of an f2fs segment (2 MiB). Google's userdata does not end on one either
MIB = 256                       # blocks: iOS's partition begins on a whole MiB of the disk, as every one its kernel has run from
AI, USER, IOS = 'userdata_exp.ai', 'userdata', 'ios'
OURS = (AI, USER, IOS)
LEAST_USER = 32 * GIB           # below this Android has no room to live and to take an update
LEAST_IOS = 32 * GIB            # the root's volume as it is built today, with 21 GB of files in it
ROOM = 32                       # GiB for iOS unless told otherwise; Android keeps 69 of a 128 GB phone, beside the AI partition
HFS = uuid.UUID('48465300-0000-11aa-aa11-00306543ecac').bytes_le      # Apple's type for an HFS Plus volume (TN2166)
BASIC = uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le    # "basic data", what Google gives every entry but bl_data

# LUN 0 of a 128 GB phone as Google ships it: name, first and last block. The names, their order and sizes are the same in the
# table of the Pixel 10's factory image; the numbers as read from a Pixel 10 Pro by Anders Madsen (ios-on-pixel-10, tools/persist_check.py).
STOCK_BLOCKS = 31147008
STOCK = [(n, int(a), int(b)) for n, a, b in (r.split(':') for r in (
    'persist:6:32773 klog:32774:36869 misc:36870:37125 frp:37126:37253 efs:37254:53637 efs_backup:53638:70021 '
    'modem_userdata:70022:86405 trusty_persist:86406:102789 trusty_userdata:102790:135557 metadata:135558:151941 '
    'boot_a:151942:168325 init_boot_a:168326:170373 vendor_boot_a:170374:186757 vendor_kernel_boot_a:186758:203141 '
    'dtbo_a:203142:207237 vbmeta_a:207238:207253 vbmeta_system_a:207254:207269 vbmeta_vendor_a:207270:207285 '
    'pvmfw_a:207286:207541 modem_a:207542:284341 boot_b:284342:300725 init_boot_b:300726:302773 '
    'vendor_boot_b:302774:319157 vendor_kernel_boot_b:319158:335541 dtbo_b:335542:339637 vbmeta_b:339638:339653 '
    'vbmeta_system_b:339654:339669 vbmeta_vendor_b:339670:339685 pvmfw_b:339686:339941 modem_b:339942:416741 '
    'super:416742:2499557 ufs_internal:2499558:2500581 bl_data:2500582:2500837 userdata_exp.ai:2500838:4597989 '
    'userdata:4597990:31147002').split())]


def stock(t, blocks):
    """Refuses unless the table is exactly the one Google ships on a 128 GB phone."""
    if blocks != STOCK_BLOCKS:
        raise Refused('LUN 0 has %d blocks, not the %d of a 128 GB phone' % (blocks, STOCK_BLOCKS))
    have = [(p.name, p.start, p.end) for p in t.parts]
    if have != STOCK:
        at = next((i for i, (a, b) in enumerate(zip(have, STOCK)) if a != b), min(len(have), len(STOCK)))
        raise Refused('this is not Google\'s table: entry %d is %s, not %s' % (
            at + 1, *('%s, blocks %d to %d' % x[at] if at < len(x) else 'nothing' for x in (have, STOCK))))
    if any(p.type != BASIC for p in t.parts if p.name != 'bl_data') or any(p.attr for p in t.parts):
        raise Refused('this is not Google\'s table: a partition\'s type or attributes differ')


def known(t):
    """(the AI partition, userdata, ios): the last None on Google's table, the first None where it was dropped; another end is refused."""
    names = [p.name for p in t.parts]
    end = next((e for e in ([AI, USER, IOS], [USER, IOS], [AI, USER]) if names[-len(e):] == e), None)
    if not end:
        raise Refused('the table does not end in %s, with or without %s after it' % (USER, IOS))
    last = t.parts[-len(end):]
    if last[-1].end != t.header.last:
        raise Refused('%s does not end at the last usable block' % last[-1].name)
    if any(a.end + 1 != b.start for a, b in zip(last, last[1:])):
        raise Refused('there is room between the last partitions')
    for n in names[:-len(end)]:
        if n.lower().startswith(('ios', 'darwin', 'scion', USER)):
            raise Refused('a partition this tool did not make: ' + n)
    return tuple(next((p for p in last if p.name == n), None) for n in OURS)


def number(t, name):
    """A new partition's own number: the same each time on the same disk, so that a plan made twice is the same plan."""
    return uuid.uuid5(uuid.UUID(bytes_le=t.header.guid), 'scion ' + name).bytes_le


def split(t, gib, drop_ai=False, least_user=LEAST_USER, least_ios=LEAST_IOS):
    """(the table with gib GiB for iOS, userdata's length in blocks, whether Android's data has to be made again)."""
    ai, u, i = known(t)
    first = [p for p in t.parts if p.name not in OURS] + ([ai] if ai and not drop_ai else [])
    begin, want = ai.start if ai and drop_ai else u.start, int(gib * GIB)
    if want < least_ios:
        raise Refused('less than %d GiB for iOS' % (least_ios // GIB))
    border = (t.header.last + 1 - want) // MIB * MIB
    size = border - begin
    if size < least_user:
        raise Refused('less than %d GiB would be left to Android' % (least_user // GIB))
    user = u.but(start=begin, end=border - 1)
    new = i.but(start=border) if i else u.but(name=IOS, type=HFS, guid=number(t, IOS), start=border, end=t.header.last)
    return t.but([*first, user, new]), size, bool(ai or not i)


def changed(old, new):
    """What differs, in words; and proof that nothing but the entries at the end does."""
    if [p.raw for p in old.parts if p.name not in OURS] != [p.raw for p in new.parts if p.name not in OURS]:
        raise Refused('a partition that is not this tool\'s business would change')
    if new.find(AI) and old.find(AI) and new.find(AI).raw != old.find(AI).raw:
        raise Refused('%s would change' % AI)
    out = []
    for n in OURS:
        a, b = old.find(n), new.find(n)
        if a and b and a.raw != b.raw:
            if (a.type, a.guid, a.attr) != (b.type, b.guid, b.attr):
                raise Refused('%s would become another partition' % n)
            out.append('changed %s, was %s' % (words(b), words(a, False)))
        elif a and not b:
            out.append('gone    ' + words(a))
        elif b and not a:
            out.append('new     ' + words(b))
    return out


def words(p, name=True):
    return '%sblocks %d to %d (%.2f GiB)' % ('%-16s ' % p.name if name else '', p.start, p.end, p.blocks / GIB)


def same_disk(old, now):
    """Refuses when `now`, a (header, entries) of read_copy, is not the disk `old` was saved from."""
    if (now[0].guid, now[0].first, now[0].last) != (old.header.guid, old.header.first, old.header.last):
        raise Refused('it was saved from another disk')
    changed(old, Table(*now))
