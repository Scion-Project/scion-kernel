#!/usr/bin/env python3
"""gate analyze.py: counts from the phone's console log (lines "HH:MM:SS text") over a window of lines.

  analyze.py window LOG FIRST LAST            -> JSON counts for lines FIRST..LAST (1-based, inclusive; LAST 0 = end)
  analyze.py boot LOG FIRST LAST ALLOW MARKERS -> JSON: native check of every Metal client since boot
  analyze.py crashsigs LOG FIRST LAST         -> JSON list of crash signatures (name, signal, pc - slide)
  analyze.py crashtimes LOG FIRST LAST        -> JSON: the log's first time and every crash with its time and signature
  analyze.py lock MARKS                        -> JSON of the lock suite's RESULT lines
  analyze.py stalls LOG FIRST LAST             -> JSON: render stalls and synchronous shader compiles per process (cc leg)

The patterns are the ones the agents' scripts used (gpufault-1215, lockhang-1214, lag-fix-1214, fadeoff-1216).
"""
import collections, json, re, sys

FAULT = re.compile(r'as_fault=0x[0-9a-f]+')
FAILED_CHAIN = re.compile(r'STARLTE GPU[^:]*:.*\bFAILED\b')
FAILED_CB = re.compile(r'native-metal: a command buffer failed on the GPU|nmb_command_buffer_commit: .*failed on the GPU')
CRASH_HEAD = re.compile(r'CRASH (\S+)\[(\d+)\] sig (\d+) .*slide (0x[0-9a-f]+)')
CRASH_PC = re.compile(r'CRASH (\S+) pc (0x[0-9a-f]+)')
EXIT = re.compile(r'SWEET EXIT: (.+?)\[(\d+)\] signal (\d+) exit (\d+) reason ns (-?\d+)')
DEVICE = re.compile(r'MTL2\[(\d+) ([^\]]+)\]: device (Mali-G72 \S+)( \(mali-metal\))?')
TEMP = re.compile(r'temp big (\d+\.\d)')
CRASH_SIGNALS = {4, 5, 6, 8, 10, 11}


def lines(log, a, b):
    with open(log, errors='replace') as f:
        out = f.read().splitlines()
    return out[a - 1:(b if b > 0 else len(out))]


def window(ls):
    c = collections.Counter(); kills = collections.Counter(); crashx = collections.Counter(); temps = []
    bridge = set(); native = set(); deaths = {}
    for l in ls:
        if FAULT.search(l): c['as_fault'] += 1
        if FAILED_CHAIN.search(l): c['failed_chain'] += 1
        if FAILED_CB.search(l): c['failed_cb'] += 1
        m = CRASH_HEAD.search(l) if 'CRASH ' in l else None
        if m:
            c['crash'] += 1; deaths[(m.group(1)[:16], m.group(2))] = int(m.group(3))
        m = EXIT.search(l)
        if m: deaths[(m.group(1)[:16], m.group(2))] = int(m.group(3))
        if 'FIRST FRAME' in l: c['first_frame'] += 1
        if 'abandoned after' in l: c['abandoned'] += 1
        if 'ReportMemoryException' in l: c['memexc'] += 1
        if 'Sleep Reason' in l: c['sleep'] += 1
        if 'panic' in l.lower() and 'sweetpanic' in l.lower(): c['panic'] += 1
        if 'exits (status 70)' in l or 'on metal2vulkan (the marker)' in l: c['marked'] += 1
        m = DEVICE.search(l)
        if m: (native if m.group(4) else bridge).add(m.group(2))
        m = TEMP.search(l)
        if m: temps.append(float(m.group(1)))
    # a death is counted once per process (name, pid), whichever line reported it: SWEET EXIT (newer kernels) or the
    # CRASH header (older ones print only that; a kill shows as "sig 9")
    for (name, pid), sig in deaths.items():
        if sig in CRASH_SIGNALS: crashx[name] += 1
        if sig == 9: kills[name] += 1
        if name.startswith('cameracaptured'): c['cameracaptured_exit'] += 1
    loops = {k: v for k, v in crashx.items() if v >= 3}
    return dict(counts=dict(c), crash_exits=dict(crashx), crash_loops=loops, kills=dict(kills),
                bridge=sorted(bridge), native=sorted(native), max_temp=max(temps) if temps else None, lines=len(ls))


def crashsigs(ls):
    sigs = []; head = {}
    for l in ls:
        m = CRASH_HEAD.search(l)
        if m:
            head[m.group(1)] = (int(m.group(3)), int(m.group(4), 16)); continue
        m = CRASH_PC.search(l)
        if m and m.group(1) in head:
            sig, slide = head.pop(m.group(1)); pc = int(m.group(2), 16)
            off = pc - slide if pc > slide else pc     # pc 0 (a call through NULL) stays 0
            sigs.append('%s sig %d pc+%#x' % (m.group(1), sig, off))
    return sorted(set(sigs))


def crashtimes(ls):
    """Every crash with its time: {"log_start": first time in the window, "crashes": [{t, sig}]} (the scoped known
    crashes in baseline.json crash_scoped are judged by when they happened, report.py)."""
    out = []; head = {}; start = None
    for l in ls:
        if start is None and re.match(r'^\d\d:\d\d:\d\d ', l): start = l[:8]
        m = CRASH_HEAD.search(l)
        if m:
            head[m.group(1)] = (int(m.group(3)), int(m.group(4), 16), l[:8]); continue
        m = CRASH_PC.search(l)
        if m and m.group(1) in head:
            sig, slide, t = head.pop(m.group(1)); pc = int(m.group(2), 16)
            off = pc - slide if pc > slide else pc
            out.append(dict(t=t, sig='%s sig %d pc+%#x' % (m.group(1), sig, off)))
    return dict(log_start=start, crashes=out)


def allow(path):
    out = []
    for l in open(path):
        l = l.split('#', 1)[0].strip()
        if l: out.append(re.compile(l))
    return out


def allowed(name, pats):
    return any(p.fullmatch(name) for p in pats)


def boot(ls, allow_path, markers):
    w = window(ls); pats = allow(allow_path)
    marks = [m.split('@')[0] for m in markers.split() if m]
    proven = [l for l in ls if 'backboardd]: native-metal: this launch is proven' in l]
    sb = 'SpringBoard' in w['native']
    bad_bridge = [n for n in w['bridge'] if not allowed(n, pats)]
    bad_marks = [n for n in marks if not allowed(n, pats)]
    return dict(ok=bool(proven) and sb and not bad_bridge and not bad_marks, backboardd_proven=bool(proven),
                springboard_native=sb, bridge=w['bridge'], markers=marks, not_allowed=sorted(set(bad_bridge + bad_marks)),
                native=w['native'])


FRAME = re.compile(r'^(\d\d:\d\d:\d\d) MTL2\[(\d+) ([^\]]+)\]: mali-metal: frame timing \(ms, p50/p95/max of (\d+) command buffers'
                   r'.*?new to commit [\d.]+/[\d.]+/([\d.]+),.*?its thread\'s driver calls: .*?compiles [\d.]+/[\d.]+/([\d.]+)')
GAP = re.compile(r'new to commit ([\d.]+) \(creates \d+ in [\d.]+, imports \d+ in [\d.]+, compiles (\d+) in ([\d.]+)\)')


def stalls(ls, stall_ms=250.0, compile_ms=30.0):
    """The render server's frames, from mali-metal's 10-second reporters (one per process): per process the longest
    frame (new to commit: the time the frame took to encode on its thread), the longest time one command buffer's
    thread spent making pipelines (a shader compile on the render thread: a cache miss), and every slowest-gap entry
    whose pipeline making took compile_ms or more ("compiles N in MS"). A stall is a frame over stall_ms or a
    compile over compile_ms; also the reporter's silence: the longest time between two of a process's reports; and
    the series of every report (time, frame, compile)."""
    out = {}
    def tsec(t): h, m, s = map(int, t.split(':')); return h * 3600 + m * 60 + s
    for l in ls:
        m = FRAME.search(l)
        if m:
            t, pid, name, n, n2c, comp = m.group(1), m.group(2), m.group(3), int(m.group(4)), float(m.group(5)), float(m.group(6))
            p = out.setdefault(name, dict(reports=0, frames=0, n2c_max=0.0, compile_max=0.0, stalls=[], compiles=[],
                                         last=None, silence_max_s=0, pids=[], series=[]))
            if pid not in p['pids']: p['pids'].append(pid)
            p['reports'] += 1; p['frames'] += n
            if p['last'] is not None:
                d = (tsec(t) - p['last']) % 86400
                p['silence_max_s'] = max(p['silence_max_s'], d)
            p['last'] = tsec(t)
            p['n2c_max'] = max(p['n2c_max'], n2c); p['compile_max'] = max(p['compile_max'], comp)
            if n2c > stall_ms or comp >= compile_ms: p['stalls'].append(dict(t=t, n2c_ms=n2c, compile_ms=comp))
            p.setdefault('series', []).append((t, n2c, comp))   # every report: the cc leg puts each down to the walk's steps (ccsteps.py)
            continue
        if 'mali-metal: slowest gaps' in l:
            m0 = re.match(r'^(\d\d:\d\d:\d\d) MTL2\[\d+ ([^\]]+)\]', l)
            if not m0: continue
            for g in GAP.finditer(l):
                if float(g.group(3)) >= compile_ms:
                    out.setdefault(m0.group(2), dict(reports=0, frames=0, n2c_max=0.0, compile_max=0.0, stalls=[], compiles=[],
                                                     last=None, silence_max_s=0, pids=[]))['compiles'].append(
                        dict(t=m0.group(1), n2c_ms=float(g.group(1)), pipelines=int(g.group(2)), ms=float(g.group(3))))
    for p in out.values(): p.pop('last', None)
    return out


def lock(marks):
    res = []
    for l in open(marks):
        if ' RESULT ' in l:
            d = dict(kv.split('=', 1) for kv in l.split(' RESULT ', 1)[1].split() if '=' in kv)
            res.append(d)
    return res


if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'window':
        print(json.dumps(window(lines(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))), indent=1))
    elif cmd == 'crashsigs':
        print(json.dumps(crashsigs(lines(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))), indent=1))
    elif cmd == 'crashtimes':
        print(json.dumps(crashtimes(lines(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))), indent=1))
    elif cmd == 'boot':
        r = boot(lines(sys.argv[2], int(sys.argv[3]), int(sys.argv[4])), sys.argv[5], sys.argv[6] if len(sys.argv) > 6 else '')
        print(json.dumps(r, indent=1))
    elif cmd == 'stalls':
        print(json.dumps(stalls(lines(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))), indent=1))
    elif cmd == 'lock':
        print(json.dumps(lock(sys.argv[2]), indent=1))
    else:
        sys.exit(__doc__)
