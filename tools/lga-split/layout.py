# SPDX-License-Identifier: MIT-0
"""What the Pixel 10's biggest unit (LUN 0) looks like, and the changes to it this tool knows.

    stock:  ... userdata_exp.ai (8 GiB) | userdata ..............................
    ours:   ... userdata ............................ | ios_system | ios_data

The first change needs a wipe of Android: its data was made of two partitions, and userdata begins 8 GiB earlier. After that only
the border between userdata and ios_system moves. Everything of iOS's lies together at the end, so how it is divided between
ios_system and ios_data is never Android's business. Everything before userdata_exp.ai stays as it is, bit for bit.
"""
import uuid

from gpt import BS, Refused, Table

GIB = (1 << 30) // BS
SEGMENT = 512                   # blocks of an f2fs segment (2 MiB): the borders lie on one, counted from userdata's start
AI, SYSTEM, DATA, USER = 'userdata_exp.ai', 'ios_system', 'ios_data', 'userdata'
OURS = (AI, USER, SYSTEM, DATA)
LEAST_USER = 32 * GIB           # below this Android has no room to live and to take an update
LEAST_IOS = 32 * GIB            # in all: iOS 27.3's root holds 21 GB of files
IOS, SYSTEM_SIZE = 40, 8        # GiB unless told otherwise: all of iOS's, and ios_system's part of it; Android keeps 69 of a 128 GB phone
APFS = uuid.UUID('7c3457ef-0000-11aa-aa11-00306543ecac').bytes_le     # Apple's type for an APFS container (TN2166, diskutil)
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
    """(userdata, ios_system, ios_data), the last two None on Google's table; an end that is neither of the two above is refused."""
    names = [p.name for p in t.parts]
    ours = names[-3:] == [USER, SYSTEM, DATA] and AI not in names
    if not ours and names[-2:] != [AI, USER]:
        raise Refused('the table ends neither in %s, %s nor in %s, %s, %s' % (AI, USER, USER, SYSTEM, DATA))
    end = t.parts[-3:] if ours else t.parts[-2:]
    if end[-1].end != t.header.last:
        raise Refused('%s does not end at the last usable block' % end[-1].name)
    if any(a.end + 1 != b.start for a, b in zip(end, end[1:])):
        raise Refused('there is room between the last partitions')
    for n in names[:-len(end)]:
        if n.lower().startswith(('ios', 'darwin', 'scion', USER)):
            raise Refused('a partition this tool did not make: ' + n)
    return tuple(end) if ours else (end[1], None, None)


def number(t, name):
    """A new partition's own number: the same each time on the same disk, so that a plan made twice is the same plan."""
    return uuid.uuid5(uuid.UUID(bytes_le=t.header.guid), 'scion ' + name).bytes_le


def split(t, gib, system=SYSTEM_SIZE, least_user=LEAST_USER, least_ios=LEAST_IOS):
    """(the table with gib GiB for iOS in all, userdata's length in blocks, whether Android's data has to be made again).

    system is ios_system's part of it, of use the first time only: later the border to Android alone moves."""
    u, s, d = known(t)
    begin = u.start if s else t.find(AI).start
    want, sys_ = int(gib * GIB), int(system * GIB)
    if want == 0 and s:
        return t.but([*t.parts[:-3], u.but(end=t.header.last)]), t.header.last + 1 - begin, False
    if want < least_ios:
        raise Refused('less than %d GiB for iOS' % (least_ios // GIB))
    size = (t.header.last + 1 - want - begin) // SEGMENT * SEGMENT
    if size < least_user:
        raise Refused('less than %d GiB would be left to Android' % (least_user // GIB))
    at = begin + size
    if s:
        if at > s.end:
            raise Refused('the border would lie behind ios_system: its owner has to divide iOS\'s room again first')
        return t.but([*t.parts[:-3], u.but(end=at - 1), s.but(start=at), d]), size, False
    if not 0 < sys_ < want:
        raise Refused('ios_system does not fit in iOS\'s room')
    new = [u.but(start=begin, end=at - 1),
           u.but(name=SYSTEM, type=APFS, guid=number(t, SYSTEM), start=at, end=at + sys_ - 1),
           u.but(name=DATA, type=APFS, guid=number(t, DATA), start=at + sys_, end=t.header.last)]
    return t.but([*t.parts[:-2], *new]), size, True


def changed(old, new):
    """What differs, in words; and proof that nothing but the entries at the end does."""
    if [p.raw for p in old.parts if p.name not in OURS] != [p.raw for p in new.parts if p.name not in OURS]:
        raise Refused('a partition that is not this tool\'s business would change')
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
