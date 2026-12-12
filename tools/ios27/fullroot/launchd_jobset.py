# SPDX-License-Identifier: MIT-0
"""launchd_jobset.py : which launchd jobs of an iOS 27 root for the S9 are off, and how the two plists get there. Imported, never run.

The rule has one home. Its two callers differ only in which lists they read and in what they print:
  steps.d/edit-launchd.py   the full-root build (20-launchd.sh): DAEMON_SET, the CPU-hog list, the stop-gaps
  ../speed/edit-s1.py       an existing root image: the build's default set plus one more list of Labels

A root has two job plists in /System/Library/xpc: launchd.plist ('LaunchDaemons': job key -> job; what launchd loads) and
launchd-disabled.plist (job key -> job; the jobs taken out, kept so that they can go back). A job is named by
  hw      a substring of its key or its Label   (lists/daemons-hw.list: hardware the S9 does not have)
  keys    its key                               (lists/daemons-bp.keys: the job plist's path; Labels are not unique)
  labels  its Label                             (lists/daemons-stopgap.list, daemons-crashloop.list, daemons-hogs.list, a trim list)
and is off when it is named and not kept (keep: an exact Label or key). A job without a Label goes by its key.

settle() is declarative and idempotent: named jobs leave launchd.plist, every other job launchd-disabled.plist holds goes back.
Two cases are left exactly as they are, because a later feature step made them:
  - a job key present in BOTH plists (the launchd.plist copy was put there by that step),
  - a job started through /usr/libexec/hakios-inject (92-audio-bt's bluetoothd: the hardware list names Apple's, not this one).
"""
import os

INJECT = '/usr/libexec/hakios-inject'
SETS = ('bp', 'min')


def read_list(path):
    """The entries of a list file: one per line, '#' starts a comment, blank lines are nothing."""
    with open(path) as f:
        return [e for e in (line.split('#')[0].strip() for line in f) if e]


def label(key, job):
    """A job's Label; its key when it has none (or is not a dictionary)."""
    return (job.get('Label') if isinstance(job, dict) else None) or key


def started_by_step(job):
    """True for a job a feature step starts through hakios-inject: the lists name Apple's job, not this one."""
    return isinstance(job, dict) and (job.get('ProgramArguments') or [None])[0] == INJECT


class JobSet:
    """The jobs that are off: hw substrings, exact keys, exact Labels, minus keep (exact Label or key)."""

    def __init__(self, hw=(), keys=(), labels=(), keep=()):
        self.hw, self.keys, self.labels, self.keep = list(hw), set(keys), set(labels), set(keep)

    @classmethod
    def from_lists(cls, lists, daemon_set='bp', hogs=False, stopgap=True, more_labels=(), keep=()):
        """The set the lists directory describes. daemon_set 'bp': daemons-bp.keys; 'min': daemons-crashloop.list, and
        daemons-hogs.list with hogs. Both: daemons-hw.list, and daemons-stopgap.list unless stopgap is false."""
        if daemon_set not in SETS:
            raise ValueError('daemon set %r: one of %s' % (daemon_set, ', '.join(SETS)))
        f = lambda name: read_list(os.path.join(lists, name))
        keys, labels = set(), set(more_labels)
        if daemon_set == 'bp':
            keys |= set(f('daemons-bp.keys'))
        else:
            labels |= set(f('daemons-crashloop.list'))
            if hogs:
                labels |= set(f('daemons-hogs.list'))
        if stopgap:
            labels |= set(f('daemons-stopgap.list'))
        return cls(f('daemons-hw.list'), keys, labels, keep)

    def named(self, key, job):
        lab = label(key, job)
        return any(h in key or h in lab for h in self.hw) or key in self.keys or lab in self.labels

    def kept(self, key, job):
        return label(key, job) in self.keep or key in self.keep

    def off(self, key, job):
        return self.named(key, job) and not self.kept(key, job)


def settle(jobs, disabled, jobset):
    """Put launchd.plist's jobs and launchd-disabled.plist's in the state jobset describes, in place.
    Returns (keys moved out of jobs, keys put back into jobs). A job put back loses _PanicOnCrash."""
    out = [k for k, j in jobs.items() if jobset.off(k, j) and k not in disabled and not started_by_step(j)]
    back = [k for k, j in disabled.items() if not jobset.off(k, j) and k not in jobs]
    for k in out:
        disabled[k] = jobs.pop(k)
    for k in back:
        j = disabled.pop(k)
        if isinstance(j, dict):
            j.pop('_PanicOnCrash', None)
        jobs[k] = j
    return out, back


def drop_panic_on_crash(jobs):
    """_PanicOnCrash off every job (a crash loop must never panic the kernel on this port). Returns how many had it."""
    n = 0
    for j in jobs.values():
        if isinstance(j, dict) and '_PanicOnCrash' in j:
            del j['_PanicOnCrash']
            n += 1
    return n


def overrides(lists):
    """lists/launchd-override-disabled.list as launchctl's disabled.plist has it: Label -> True (disabled) or False."""
    want = {}
    for line in read_list(os.path.join(lists, 'launchd-override-disabled.list')):
        lab, val = line.split()
        want[lab] = (val == 'true')
    return want
