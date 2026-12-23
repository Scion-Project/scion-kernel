# SPDX-License-Identifier: MIT-0
"""What the Pixel 10's biggest unit (LUN 0) looks like, and the changes to it this tool knows.

Facts, from Google's public factory image (the names and order) and a table published for the Pixel 10 Pro (Anders Madsen,
ios-on-pixel-10, docs/DUALBOOT.md): userdata is last and ends at the last usable block; userdata_exp.ai, 8 GiB, lies right before it.

    stock:  ... userdata_exp.ai | userdata .......................
    ours:   ... ios_system      | userdata ............ | ios_data

Only userdata ever loses or gains space, and only at its end.
"""
import uuid

from gpt import BS, Refused

GIB = (1 << 30) // BS
SEGMENT = 512                   # blocks of an f2fs segment (2 MiB): both borders lie on one, counted from userdata's start
AI, SYSTEM, DATA, USER = 'userdata_exp.ai', 'ios_system', 'ios_data', 'userdata'
LEAST_USER = 32 * GIB           # below this Android has no room to live and to take an update
LEAST_IOS = 24 * GIB            # with ios_system 32 GiB: iOS 27.3's root holds 21 GB of files
IOS = 32                        # GiB of ios_data unless told otherwise; with ios_system iOS has 40, Android 69 of a 128 GB phone
APFS = uuid.UUID('7c3457ef-0000-11aa-aa11-00306543ecac').bytes_le     # Apple's type for an APFS container (TN2166, diskutil)


def known(t):
    """userdata, and ios_data or None, when the table's end is one of the two above; anything else is refused."""
    u, d = t.find(USER), t.find(DATA)
    if u is None:
        raise Refused('no userdata')
    last = d or u
    if t.parts[-1].raw != last.raw or (d and t.parts[-2].raw != u.raw):
        raise Refused('userdata is not the last of Android\'s entries')
    if last.end != t.header.last:
        raise Refused('%s does not end at the last usable block' % last.name)
    if d and not 0 < d.start - u.end <= SEGMENT:
        raise Refused('userdata and ios_data do not meet')
    slot = t.parts[-3 if d else -2]
    if slot.name not in (AI, SYSTEM) or slot.end + 1 != u.start:
        raise Refused('%s lies before userdata, not %s or %s' % (slot.name, AI, SYSTEM))
    for p in t.parts:
        if p.name.lower().startswith(('ios', 'darwin', 'scion')) and p.name not in (SYSTEM, DATA):
            raise Refused('a partition this tool did not make: ' + p.name)
    if d and slot.name == AI:
        raise Refused('%s is still Android\'s, so its data has two devices and cannot give up space' % AI)
    return u, d


def split(t, gib, least_user=LEAST_USER, least_ios=LEAST_IOS):
    """The table with ios_data of gib GiB (0: none), and userdata's new length in blocks."""
    u, d = known(t)
    if t.find(AI):
        raise Refused('%s is still Android\'s: "claim" comes first, with a wipe of Android' % AI)
    want = int(gib * GIB)
    if want == 0:
        parts = t.parts[:-1] if d else list(t.parts)
        return t.but([p.but(end=t.header.last) if p.name == USER else p for p in parts]), t.header.last - u.start + 1
    if want < least_ios:
        raise Refused('less than %d GiB for iOS' % (least_ios // GIB))
    size = (t.header.last + 1 - want - u.start) // SEGMENT * SEGMENT
    if size < least_user:
        raise Refused('less than %d GiB would be left to Android' % (least_user // GIB))
    start = u.start + size
    if d:
        ios = d.but(start=start)
    else:
        ios = u.but(name=DATA, type=APFS, guid=uuid.uuid4().bytes_le, start=start)
    parts = [p.but(end=start - 1) if p.name == USER else p for p in t.parts if p.name != DATA]
    return t.but(parts + [ios]), size


def claim(t):
    """userdata_exp.ai's entry as ios_system: same place, same size, another name and type. Android's data must be made again after
    it: it was made of two devices, and one is gone."""
    known(t)
    if not t.find(AI):
        raise Refused('there is no %s' % AI)
    return t.but([p.but(name=SYSTEM, type=APFS) if p.name == AI else p for p in t.parts])


def changed(old, new):
    """What differs, in words; and proof that nothing but the entries above does."""
    out, was = [], {p.guid: p for p in old.parts}
    for p in new.parts:
        q = was.pop(p.guid, None)
        if q is None:
            if p.name != DATA:
                raise Refused('%s would be new' % p.name)
            out.append('new     %-16s blocks %d to %d (%.2f GiB)' % (p.name, p.start, p.end, p.blocks / GIB))
        elif q.raw != p.raw:
            if q.name not in (AI, SYSTEM, USER, DATA) or q.attr != p.attr:
                raise Refused('%s would change' % q.name)
            out.append('changed %-16s blocks %d to %d (%.2f GiB), was %s, blocks %d to %d (%.2f GiB)' % (
                p.name, p.start, p.end, p.blocks / GIB, q.name, q.start, q.end, q.blocks / GIB))
    for q in was.values():
        if q.name != DATA:
            raise Refused('%s would go' % q.name)
        out.append('gone    %-16s blocks %d to %d (%.2f GiB)' % (q.name, q.start, q.end, q.blocks / GIB))
    return out
