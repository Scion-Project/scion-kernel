#!/usr/bin/env python3
"""gate host test: the analysers and the verdict on made-up logs, results and pictures, and broken variants that
must fail (a GPU fault, a crash loop, a lost wake press, an fps drop, a new crash signature, a blown-out or black
screen, a missing suite, a quick run). Stdlib only; runs on Linux CI and the Mac mini.   python3 gate/tests/gate_test.py"""
import json, os, shutil, subprocess, sys, tempfile
G = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, os.path.join(G, 'py'))
import analyze, img, report
T = tempfile.mkdtemp(); fails = 0


def check(name, cond):
    global fails
    print(('ok   ' if cond else 'FAIL ') + name)
    fails += not cond


# --- analyze ---------------------------------------------------------------------------------------------------
good = """00:00:01 STARLTE GPU: WRITE_VALUE zero: done in 76 us: irq=0x2 mmu=0 gpu=0x600 js_status=0 as_fault=0@0 exception=0x1
00:00:02 MTL2[62 backboardd]: device Mali-G72 MP18 (mali-metal) in 110 ms (cache /var/local/m2v-cache/u501)
00:00:03 MTL2[30 SpringBoard]: device Mali-G72 MP18 (mali-metal) in 493 ms (cache /var/local/m2v-cache/u501)
00:00:04 MTL2[99 com.apple.MapKit.SnapshotService]: device Mali-G72 MC18 in 50 ms (cache /var/local/m2v-cache/u501)
00:00:05 MTL2[62 backboardd]: native-metal: this launch is proven (600 command buffers completed in 81 s): x
00:00:06 SWEET EXIT: xpcproxy[300] signal 9 exit 0 reason ns -1 code 0x0: -
00:00:07 cpufreq_gov: 1 s: lit 455 MHz | temp big 61.5 lit 43.3 C
00:00:08 CRASH chronod[107] sig 6 code 0x0 sub 0x0 slide 0x1a998000 mh 0x10058c000
00:00:08 CRASH chronod pc 0x1a9a81fc lr 0x19aeda440
""".splitlines()
w = analyze.window(good)
check('good log: no fault, no loop, temp 61.5', w['counts'].get('as_fault', 0) == 0 and not w['crash_loops'] and w['max_temp'] == 61.5)
check('good log: as_fault=0@0 of a healthy job is not a fault', w['counts'].get('failed_chain', 0) == 0)
bad = good + ['00:01:00 STARLTE GPU USER: async chain 0x57ef4ec0 req 0x1 FAILED after 1219 us: as_fault=0x14f002c1@0x4e4fbe40',
              '00:01:01 MTL2[396 backboardd]: native-metal: a command buffer failed on the GPU: backboardd exits (status 70) so that it is started again, on metal2vulkan (the marker)']
bad += ['00:01:%02d SWEET EXIT: cameracaptured[%d] signal 9 exit 0 reason ns 1 code 0x0: -' % (10 + i, 60 + i) for i in range(3)]
bad += ['00:02:%02d SWEET EXIT: locationd[%d] signal 11 exit 0 reason ns 2 code 0xb: -' % (i, 70 + i) for i in range(3)]
w = analyze.window(bad)
check('broken: AFBC-style GPU fault counted', w['counts']['as_fault'] == 1 and w['counts']['failed_chain'] == 1)
check('broken: failed command buffer + marker counted', w['counts']['failed_cb'] == 1 and w['counts']['marked'] == 1)
check('broken: crash loop found (locationd x3)', w['crash_loops'] == {'locationd': 3})
check('broken: cameracaptured kills counted', w['kills'].get('cameracaptured') == 3 and w['counts']['cameracaptured_exit'] == 3)
check('crash signature is pc - slide', analyze.crashsigs(good) == ['chronod sig 6 pc+0x101fc'])
al = os.path.join(G, 'allow', 'native-markers.allow')
b = analyze.boot(good, al, 'com.apple.MapKit.SnapshotService')
check('boot: MapKit on the bridge is allowed', b['ok'])
b = analyze.boot(good + ['00:00:09 MTL2[332 WidgetRenderer_Default]: device Mali-G72 MC18 in 7200 ms (cache x)'], al, 'WidgetRenderer_Default@332')
check('broken boot: WidgetRenderer on the bridge fails', not b['ok'] and 'WidgetRenderer_Default' in b['not_allowed'])

# --- pictures -------------------------------------------------------------------------------------------------
def ppm(path, f):
    with open(path, 'wb') as o:
        o.write(b'P6 135 300 255\n' + bytes(c for y in range(300) for x in range(135) for c in f(x, y)))
poster = lambda x, y: (40 + y // 3, 90 + (x * y) % 60, 150 - y // 4)
ppm(T + '/ref.ppm', poster); ppm(T + '/same.ppm', lambda x, y: tuple(min(255, c + 2) for c in poster(x, y)))
ppm(T + '/blown.ppm', lambda x, y: (252, 252, 250) if y < 135 else poster(x, y))
ppm(T + '/black.ppm', lambda x, y: (0, 0, 0) if 140 < y < 270 and 10 < x < 125 else poster(x, y))
th = json.load(open(os.path.join(G, 'thresholds.json')))['shots']
check('picture: the same screen passes (lock thresholds)', img.compare(T + '/same.ppm', T + '/ref.ppm', th['lock'])['ok'])
r = img.compare(T + '/blown.ppm', T + '/ref.ppm', th['lock'])
check('broken picture: blown-out lock screen fails (clip / mean / ssim)', not r['ok'] and any('clip' in f for f in r['fails']))
r = img.compare(T + '/black.ppm', T + '/ref.ppm', th['home'])
check('broken picture: black widgets fail', not r['ok'] and any('black' in f for f in r['fails']))
r = img.compare(T + '/blown.ppm', T + '/blown.ppm', th['lock'])
check('blown-out lock fails the absolute limit even against itself (a bad reference cannot hide it)', not r['ok'])
# train 31 (#772/#154 fixed the blowout): the top band's absolute clip limit is 0.02. A mild blowout (5 % of the top
# band at 252, which the old 0.75 passed) fails even against itself; a white clock on ~1 % of it passes.
ppm(T + '/mild.ppm', lambda x, y: (252, 252, 252) if 15 <= y < 135 and x < 7 else poster(x, y))
ppm(T + '/clock.ppm', lambda x, y: (252, 252, 252) if 15 <= y < 135 and x < 1 else poster(x, y))
r = img.compare(T + '/mild.ppm', T + '/mild.ppm', th['lock'])
check('broken: a mild blowout (top clip 0.05) fails the absolute limit 0.02 even against itself', not r['ok'] and any('clip' in f for f in r['fails']))
check('a lock screen with a small white clock (top clip < 0.01) passes', img.compare(T + '/clock.ppm', T + '/clock.ppm', th['lock'])['ok'])

# "is this Home" (fps.sh): the same icons on a darker wallpaper are Home; a different screen is not
icons = lambda bg: (lambda x, y: (235, 235, 235) if (x % 34) in range(6, 26) and (y % 40) in range(8, 30) and 40 < y < 260 else bg(x, y))
day = lambda x, y: (120 + y // 4, 110 + x // 3, 170 - y // 5); night = lambda x, y: tuple(c // 3 for c in day(x, y))
ppm(T + '/home-day.ppm', icons(day)); ppm(T + '/home-night.ppm', icons(night))
ppm(T + '/today.ppm', lambda x, y: (225, 225, 230) if 10 < x < 125 and (y % 70) in range(10, 60) else night(x, y))
hd, hn, td = img.load(T + '/home-day.ppm'), img.load(T + '/home-night.ppm'), img.load(T + '/today.ppm')
check('Home on a darker (dynamic) wallpaper is still Home (layout >= 0.6)', img.layout(hn, hd) >= 0.6)
check('broken: the Today view is not Home (layout < 0.6)', img.layout(td, hd) < 0.6)


# --- lock/unlock drift (py/drift.py): cN against c0 -------------------------------------------------------------
import drift
ST = 'level 134 0A 9f CA ok B1 040e ok DF ok DE e4e1847d DD 6ec8901d hash c9017955 AS-SENT'   # phone 1, 17 Dec
check('drift: the real readback line parses', drift.parse_panel(ST) == dict(level=134, **{'0A': '9f', 'CA': 'ok', 'B1': '040e ok', 'DF': 'ok',
      'DE': 'e4e1847d', 'DD': '6ec8901d', 'hash': 'c9017955', 'as_sent': 'AS-SENT'}))
check('drift: the same readback passes', drift.panel(ST, ST)[0])
check('drift: another level (hash not compared) passes when the rest holds', drift.panel(ST, ST.replace('level 134', 'level 90').replace('c9017955', '0badf00d'))[0])
PV = {'hash moved at the same level (e.g. a colour block mode change)': ST.replace('c9017955', '0badf00d'),
      'colour block not as sent': ST.replace('DF ok', 'DF DIFF@3 2C/22').replace('AS-SENT', 'NOT-AS-SENT'),
      'gamma row not as sent': ST.replace('CA ok', 'CA DIFF@0 01/00').replace('AS-SENT', 'NOT-AS-SENT'),
      'AOR not as sent': ST.replace('040e ok', '0500 DIFF(sent 040e)').replace('AS-SENT', 'NOT-AS-SENT'),
      'DE (an unsent register) moved, at another level': ST.replace('level 134', 'level 90').replace('e4e1847d', '11111111'),
      'DD moved': ST.replace('6ec8901d', '22222222'), '0A (power mode) differs': ST.replace('0A 9f', '0A 9c'),
      'DF never sent (found)': ST.replace('DF ok', 'DF found 12345678'), 'readback missing': '', 'readback garbled': 'sysctl: unknown oid'}
for name, line in PV.items():
    check('broken variant FAILS (panel): ' + name, not drift.panel(ST, line)[0])
dth = json.load(open(os.path.join(G, 'thresholds.json')))


def drun(lock_b, home_b, st_b, clock_a='Wed 13:10 PST', clock_b='Wed 13:40 PST', st_a=ST):
    d = tempfile.mkdtemp(dir=T); os.makedirs(d + '/results'); os.makedirs(d + '/shots')
    for tag, lk, hm, st, ck in (('c0', poster, icons(day), st_a, clock_a), ('cN', lock_b, home_b, st_b, clock_b)):
        ppm('%s/shots/drift-lock-%s.ppm' % (d, tag), lk); ppm('%s/shots/drift-home-%s.ppm' % (d, tag), hm)
        open('%s/results/panelstate-%s.txt' % (d, tag), 'w').write(st + '\n'); open('%s/results/clock-%s.txt' % (d, tag), 'w').write(ck + '\n')
    return drift.judge(d, th=dth)
check('drift: an unchanged run passes', drun(poster, icons(day), ST)['ok'] is True)
check('drift: +2 everywhere (capture noise) passes', drun(lambda x, y: tuple(min(255, c + 2) for c in poster(x, y)), icons(day), ST)['ok'] is True)
DV = {'lock screen blown out at c50 (top band clipped)': (lambda x, y: (252, 252, 250) if 15 <= y < 135 else poster(x, y), icons(day), ST),
      'lock screen a little more blown out (clip +5 %)': (lambda x, y: (252, 252, 252) if 15 <= y < 135 and x < 8 else poster(x, y), icons(day), ST),
      'Home warmer (red +20)': (poster, lambda x, y: (min(255, icons(day)(x, y)[0] + 20),) + icons(day)(x, y)[1:], ST),
      'lock screen brighter (x1.2, same saturation, no clip)': (lambda x, y: tuple(min(249, int(c * 1.2)) for c in poster(x, y)), icons(day), ST),
      'pictures equal, panel hash moved': (poster, icons(day), PV['hash moved at the same level (e.g. a colour block mode change)']),
      'pictures equal, readback missing at c50': (poster, icons(day), '')}
for name, (lk, hm, st) in DV.items():
    r = drun(lk, hm, st)
    check('broken variant FAILS (drift): ' + name, r['ok'] is False and not r.get('inconclusive'))
r = drun(DV['lock screen blown out at c50 (top band clipped)'][0], icons(day), ST, clock_b='Wed 17:20 PST')
check('drift: a picture change across a wallpaper phase is INCONCLUSIVE, not FAIL or PASS', r['ok'] is None and r.get('inconclusive'))
r = drun(DV['lock screen blown out at c50 (top band clipped)'][0], icons(day), PV['DD moved'], clock_b='Wed 17:20 PST')
check('drift: a panel FAIL is a FAIL even across a phase', r['ok'] is False)
d = tempfile.mkdtemp(dir=T); os.makedirs(d + '/results'); os.makedirs(d + '/shots')
check('drift: no pictures at all FAILS (MISSING)', drift.judge(d, th=dth)['ok'] is False)

# --- the verdict --------------------------------------------------------------------------------------------
base = {'cc_steps': {'steps': {'cc open': {'n2c_ms': 3000.0, 'compile_ms': 2800.0}, 'safari': {'n2c_ms': 528.0, 'compile_ms': 15.0},
                                'notes': {'n2c_ms': 200.0, 'compile_ms': 2900.0}}}, 'image': {'name': 'test'}, 'fps': {g: {'fps': 57.0, 'gt33': 3.0, 'spread': 0.4} for g in ('flicks', 'settings', 'openclose', 'switcher')},
        'crash_sigs': ['chronod sig 6 pc+0x101fc'], 'known_fail': []}
okshot = {'ok': True, 'ssim': 0.95, 'fails': []}
def run(mut=None, quick=False, kf=(), stable=None):
    d = tempfile.mkdtemp(dir=T); os.makedirs(d + '/results')
    res = dict(boot={'ok': True, 'backboardd_proven': True, 'springboard_native': True, 'bridge': [], 'markers': [], 'not_allowed': []},
               lock=[{'W': '3', 'dark': '1', 'extra': '0', 'wake_s': '0.2'}] * (10 if quick else 50),
               fps={g: {'fps': 57.1, 'gt33': 3.2} for g in ('flicks', 'settings', 'openclose', 'switcher')},
               stress={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {'xpcproxy': 40}, 'seconds': 480 if quick else 7200},
               faultleg={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {}, 'seconds': 600 if quick else 1200},
               idle={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {}, 'seconds': 300 if quick else 1800, 'extra': 0},
               heat={'max': 70.0, 'hot_stop': False}, crash=['chronod sig 6 pc+0x101fc', 'bluetoothd sig 11 pc+0x0'],
               shots={'home': okshot, 'lock': okshot, 'settings': okshot}, tear={'ok': True, 'detail': 'panel off first'},
               panel={'ok': True, 'detail': 'boot: MTP (C8) 1, no MTP 0; readback 3/3'},
               cc=dict(hang=None, walk_steps=64, home_cycles=10 if quick else 20, lock_cycles=5 if quick else 10, seconds=700,
                       backboardd=dict(reports=40, frames=9000, n2c_max=61.0, compile_max=4.9, stalls=[], compiles=[], pids=['62']),
                       others={}, shots=dict(open_vs_home_layout=0.21, closed_vs_home_layout=0.93, open_black=0.05, open_clip=0.02)),
               console={'stalls': [], 'hang': None},
               lockdrift={'ok': True, 'detail': 'panel readback cN = c0; pictures cN = c0 (lock, Home)'})
    if mut: mut(res)
    for k, v in res.items():
        if v is not None: json.dump(v, open('%s/results/%s.json' % (d, k), 'w'))
    # the cc leg's marks: four walk steps of 20 s, then the Control Centre cycles and the shots (py/ccsteps.py)
    open(d + '/marks-walk.txt', 'w').write('21:00:00 walk cc open\n21:00:20 walk nc\n21:00:40 walk safari\n21:01:00 walk notes\n')
    open(d + '/marks-cc.txt', 'w').write('log /dev/null\n21:01:20 cc cycles home 20 lock 10\n21:02:00 shot cc-home big 50\n')
    return report.judge(d, quick, dict(base, known_fail=list(kf)), stable=stable)
check('good run: PASS', run()['verdict'] == 'PASS')
check('good quick run: PASS (the CLI turns it into PASS-QUICK, which never promotes)', run(quick=True)['verdict'] == 'PASS')
V = {
 'AFBC no-zero: GPU faults in the fault leg': lambda r: r['faultleg']['counts'].update(as_fault=40, failed_chain=40),
 'AFBC no-zero: GPU faults in stress': lambda r: r['stress']['counts'].update(as_fault=12, failed_chain=12),
 'cameracaptured bridge crash loop': lambda r: r['stress'].update(crash_loops={'cameracaptured': 9}, kills={'cameracaptured': 9}),
 'lock/unlock hang: wake press lost': lambda r: r['lock'].__setitem__(4, {'W': '25', 'dark': '1', 'extra': '2', 'wake_s': '3'}),
 'lock: not dark at lock': lambda r: r['lock'].__setitem__(7, {'W': '6', 'dark': '0', 'extra': '0', 'wake_s': '0.2'}),
 'fps drop 2 fps': lambda r: r['fps']['settings'].update(fps=55.0),
 'long frames +2 points': lambda r: r['fps']['flicks'].update(gt33=5.1),
 'new crash signature': lambda r: r['crash'].append('backboardd sig 11 pc+0x1234'),
 'blown-out colours (lock shot)': lambda r: r['shots'].update(lock={'ok': False, 'ssim': 0.5, 'fails': ['top clip 0.9 > absolute 0.75']}),
 'idle: sensor power-ups and sleeps': lambda r: r['idle']['counts'].update(first_frame=4, sleep=1),
 'heat stop': lambda r: r['heat'].update(hot_stop=True, max=86.1),
 'stress cut short': lambda r: r['stress'].update(seconds=3000),
 'fade tear (pixel fade)': lambda r: r['tear'].update(ok=False, detail='pixel fade'),
 'a suite missing': lambda r: r.update(fps=None),
 'panel: no MTP, gamma never sent': lambda r: r['panel'].update(ok=False, detail='boot: MTP (C8) 0, no MTP 1'),
 'panel suite missing': lambda r: r.update(panel=None),
 'lock/unlock drift (cN differs from c0)': lambda r: r['lockdrift'].update(ok=False, detail='pictures: lock: top clip 0.05 -> 0.40'),
 'lockdrift missing (kernel without panel_state, or suite cut)': lambda r: r.update(lockdrift=None),
 'phone hang (console silent after the re-enumeration)': lambda r: r['console'].update(hang={'at': '08:25:48', 'detail': 'silent 60 s and 30 s after'}),
 'console watcher missing': lambda r: r.update(console=None),
 'an unlisted process killed twice': lambda r: r['stress']['kills'].update(SpringBoard=2),
 'Control Centre freeze: cold shader cache (ccfreeze-1217)': lambda r: r['cc']['backboardd'].update(n2c_max=3829.3, compile_max=3463.4),
 'Control Centre: one small compile on the render thread': lambda r: r['cc']['backboardd'].update(compile_max=56.0),
 'Control Centre: render server hang': lambda r: r['cc'].update(hang='console silent 25s at 21:00:00'),
 'walk started a recording (Notes audio)': lambda r: r['cc'].update(recording='context menu: exec MobileNotes exec localspeechrecognition;'),
 'Control Centre: not drawn (shot is Home)': lambda r: r['cc']['shots'].update(open_vs_home_layout=0.97),
 'Control Centre: walk cut short': lambda r: r['cc'].update(walk_steps=12),
 'cc suite missing': lambda r: r.update(cc=None),
}
for name, mut in V.items():
    check('broken variant FAILS: ' + name, run(mut)['verdict'] == 'FAIL')
# the cc leg since train 32 (py/ccsteps.py): Control Centre strict, the rest of the walk held to stable's worst per step
def ccst(*st):
    return lambda r: r['cc']['backboardd'].update(stalls=[dict(t=t, n2c_ms=a, compile_ms=b) for t, a, b in st],
                                                  n2c_max=max([61.0] + [a for _, a, _ in st]), compile_max=max([4.9] + [b for _, _, b in st]))
cci = lambda r: [i for i in r['items'] if i['item'] == 'cc'][0]
r = run(ccst(('21:00:55', 380.2, 5.9), ('21:01:15', 51.8, 41.1)))
check('cc: Safari first-launch 380 ms (stable 528) and a 41 ms compile in Notes (stable 2900): within stable, PASS', r['verdict'] == 'PASS' and len(cci(r)['numbers']['within_stable']) == 2)
for name, st in (('a 41 ms compile while Control Centre opens (stable compiled 2.8 s there: strict all the same)', ('21:00:12', 52.0, 41.1)),
                 ('a 300 ms frame in the Control Centre cycles', ('21:01:30', 300.0, 2.0)),
                 ('Safari 700 ms (stable 528: > 25 % and > 50 ms worse)', ('21:00:55', 700.0, 5.0)),
                 ('a 260 ms frame in Notes, where stable had none over 250', ('21:01:15', 260.0, 3.0)),
                 ('a 300 ms frame at a step with no stable baseline (nc)', ('21:00:35', 300.0, 3.0))):
    check('broken variant FAILS: cc: ' + name, run(ccst(st))['verdict'] == 'FAIL')
import ccsteps
keep = ccsteps.is_cc; ccsteps.is_cc = lambda n: False
check('broken rule (Control Centre held to stable like the rest) is caught: the strict case would pass', run(ccst(('21:00:12', 52.0, 41.1)))['verdict'] == 'PASS')
ccsteps.is_cc = keep
# known crashes within a scope (baseline.json crash_scoped, train 32): the real entries, judged by time
base['crash_scoped'] = json.load(open(os.path.join(G, 'baseline', 'baseline.json')))['crash_scoped']
WK, SD = 'com.apple.WebKit sig 11 pc+0x0', 'securityd sig 10 pc+0x180408300'
def crashes(*occ, start='20:58:30', times=True):
    def m(r):
        r['crash'] = r['crash'] + sorted({sg for _, sg in occ})
        if times: r['crash-times'] = dict(log_start=start, crashes=[dict(t=t, sig=sg) for t, sg in occ])
    return m
r = run(crashes(('21:00:44', WK), ('21:01:07', WK), ('20:59:58', SD)))
check('crash: WebKit null pc twice within 60 s of the walk\'s Safari step, securityd SIGBUS 88 s into the boot: known in scope, PASS',
      r['verdict'] == 'PASS' and len([i for i in r['items'] if i['item'] == 'crash'][0]['numbers']['scoped']) == 2)
for name, mut in (('WebKit null pc three times (stable shows two)', crashes(('21:00:44', WK), ('21:01:07', WK), ('21:01:30', WK))),
                  ('WebKit null pc outside the Safari step (at Notes + 40 s)', crashes(('21:01:50', WK))),
                  ('WebKit null pc with no crash times recorded', crashes(('21:00:44', WK), times=False)),
                  ('securityd SIGBUS 400 s after the boot began', crashes(('21:05:10', SD))),
                  ('securityd SIGBUS twice', crashes(('20:59:00', SD), ('20:59:58', SD))),
                  ('securityd SIGBUS at another pc', crashes(('20:59:58', 'securityd sig 10 pc+0x1804ffff0')))):
    check('broken variant FAILS: crash: ' + name, run(mut)['verdict'] == 'FAIL')
r = run(V['fade tear (pixel fade)'], kf=['tear'])
check('known-fail item (tear) stays KNOWN-FAIL and does not fail the run', r['verdict'] == 'PASS' and any(i['status'] == 'KNOWN-FAIL' for i in r['items']))
check('known crash signature (IDSBlastDoorServ sig 5) passes via crash-known.txt',
      run(lambda r: r['crash'].append('IDSBlastDoorServ sig 5 pc+0x181eaa328'))['verdict'] == 'PASS')
r = run(kf=['tear'])
check('a known-fail item that now passes is reported FIXED', any(i['status'] == 'FIXED' and i['item'] == 'tear' for i in r['items']))
# fps reference follows stable, ONE WAY (18 Dec): a promote may raise the reference (report.raise_ref), never lower it
GS = ('flicks', 'settings', 'openclose', 'switcher')
be = {g: {'fps': 57.0, 'gt33': 3.0, 'spread': 0.4, 'gt33_spread': 0.3, 'run': 'S-r1 S-r2 S-r3 S-r4', 'image': 'S', 'runs': [57.0] * 4} for g in GS}
low = report.raise_ref(be, None, {g: {'fps': 56.2, 'gt33': 3.4} for g in GS}, 'S2', None, 'S2-gate')
check('no ratchet: a promoted run 0.8 fps under leaves the reference at 57.0 (and gt33 at 3.0)',
      all(low['fps'][g]['fps'] == 57.0 and low['fps'][g]['gt33'] == 3.0 for g in GS))
high = report.raise_ref(be, low, {g: {'fps': 57.6, 'gt33': 2.8} for g in GS}, 'S3', None, 'S3-gate')
again = report.raise_ref(be, high, {g: {'fps': 56.9, 'gt33': 3.1} for g in GS}, 'S4', None, 'S4-gate')
check('a promoted run 0.6 over raises it to 57.6; a later one under does not take it back down',
      all(high['fps'][g]['fps'] == 57.6 and again['fps'][g]['fps'] == 57.6 and again['fps'][g]['gt33'] == 2.8 for g in GS))
base_fps0 = base['fps']; base['fps'] = be
r = run(stable=again)
check('fps: the raised reference (57.6) judges the next candidate: 57.1 is inside 57.6 - 1.0: PASS, and the line says so',
      r['verdict'] == 'PASS' and all('raised by S3' in i['detail'] for i in r['items'] if i['item'].startswith('fps.')))
r = run(lambda r: r['fps']['openclose'].update(fps=56.5), stable=again)
check('fps: under the raised reference by more than the margin (56.5 < 57.6 - 1.0): FAIL', r['verdict'] == 'FAIL')
stale = dict(again, fps={g: dict(v, baseline_run='old measurement') for g, v in again['fps'].items()})
r = run(lambda r: r['fps']['openclose'].update(fps=56.5), stable=stale)
check('fps: a stable file raised from an older measurement is not used once a re-baseline commit replaced it: PASS vs 57.0',
      r['verdict'] == 'PASS' and all('ref S, 4 run(s)' in i['detail'] for i in r['items'] if i['item'].startswith('fps.')))
base['fps'] = base_fps0
r = run(lambda r: r.update(shots={'_phase': {'inconclusive': 'INCONCLUSIVE: phone clock 16:30 is 30 min from the day window edge'}}))
check('shots near a phase change: INCONCLUSIVE, not PASS or FAIL', r['verdict'] == 'INCONCLUSIVE' and sum(i['status'] == 'INCONCLUSIVE' for i in r['items']) == 3)
r = run(lambda r: (r.update(shots={'_phase': {'inconclusive': 'INCONCLUSIVE: x'}}), r['fps']['settings'].update(fps=55.0)))
check('an INCONCLUSIVE shot does not hide a FAIL elsewhere', r['verdict'] == 'FAIL')
# --- the cc leg's analyser (py/analyze.py stalls) on made-up reporter lines ---------------------------------
FT = ("%s MTL2[62 backboardd]: mali-metal: frame timing (ms, p50/p95/max of 297 command buffers with passes, passes each p50 1 max 61, two "
      "SUBMITs a pass): new to commit 0.6/2.0/%s, queued 0.0/0.1/0.1, cache sync 0.2/0.8/2.0, submits 0.1/0.3/2.0, scheduled to done "
      "0.4/3.9/18.1, new to done 1.3/7.0/9.0, since the last commit 16.6/17.2/40.0, waitUntilScheduled 0.3/1.2/4.0; its thread's driver "
      "calls: creates 0.0/0.0/9.7, imports 0.0/0.0/3.4, compiles 0.0/0.0/%s; commits apart in refreshes: under 0.5 1, 1 289")
GP = ("%s MTL2[62 backboardd]: mali-metal: slowest gaps (ms): 4533.6 since the last commit: 61 passes, new to commit %s (creates 15 in 4.9, "
      "imports 5 in 1.1, compiles 5 in %s), queued 0.0, cache sync 1.9, submits 2.0")
warm = analyze.stalls([FT % ('21:00:00', '41.0', '3.1'), FT % ('21:00:10', '58.2', '4.4'), GP % ('21:00:10', '58.2', '4.4')])
check('warm walk: backboardd 2 reports, frame max 58.2, compile max 4.4, no stall', warm['backboardd']['reports'] == 2 and
      warm['backboardd']['n2c_max'] == 58.2 and warm['backboardd']['compile_max'] == 4.4 and not warm['backboardd']['stalls'] and not warm['backboardd']['compiles'])
cold = analyze.stalls([FT % ('21:06:20', '40.0', '2.0'), FT % ('21:06:30', '3829.3', '3463.4'), GP % ('21:06:30', '3829.3', '3463.4')])
check('broken: cold Control Centre (a 3.8 s frame, 3.5 s of compiles) is a stall and a compile gap',
      cold['backboardd']['stalls'] == [dict(t='21:06:30', n2c_ms=3829.3, compile_ms=3463.4)] and cold['backboardd']['compiles'][0]['pipelines'] == 5)
r = run(lambda r: r['console'].update(stalls=[{'at': '08:25:48', 'loc': '0x01100000', 'lost': '53380626'}]))
check('a console stall cured by re-enumeration is reported, not a FAIL (17 Dec: not a hang)', r['verdict'] == 'PASS' and any(
      i['item'] == 'console' and 'stall' in i['detail'] for i in r['items']))
# --- py/fa.py: frames shown at a refresh, not frames presented (P carries the DECON's frame counter) ---------------
def fbt_log(pres, path):
    # pres: [(ms, counter)] as the ring's P events, one tick (T, F, G) before each; a dump of the fps leg's shape
    ev = []
    for t, c in pres: ev += ['%dT0' % (t * 1000 - 900), '%dF1' % (t * 1000 - 890), '%dG0' % (t * 1000 - 880), '%dP%d' % (t * 1000, c)]
    lines = ['00:00:01 FBT: started at mach_absolute_time 1, printed in 14 s', '00:00:02 FBT: first event at mach_absolute_time 2 (2 us)']
    lines += ['00:00:16 FBT: ' + ' '.join(ev[i:i + 12]) for i in range(0, len(ev), 12)] + ['00:00:16 FBT: done, %d events' % len(ev)]
    open(path, 'w').write('\n'.join(lines) + '\n')
def fa_run(pres, tag):
    d = os.path.join(T, 'fa-' + tag); os.makedirs(d); fbt_log(pres, os.path.join(d, 'con.log'))
    open(os.path.join(d, 'marks-fps.txt'), 'w').write('log %s\n00:00:02 flicks-r1 start\n00:00:12 flicks-r1 end\n' % os.path.join(d, 'con.log'))
    subprocess.run([sys.executable, os.path.join(G, 'py', 'fa.py'), 'marks-fps.txt'], cwd=d, stdout=subprocess.DEVNULL, check=True)
    return json.load(open(os.path.join(d, 'fa-summary-fps.json')))['fps']['flicks']
R60 = 1000.0 / 60
even = [(1000 + i * R60, 500 + i) for i in range(120)]
f = fa_run(even, 'even')
check('fa: 120 presents, one a refresh: 60 shown a second, none over 16.7 ms', abs(f['fps'] - 60) < 0.05 and f['b2'] == 0 and f.get('replaced', 0) == 0)
# the present phase on the refresh edge (p2 switcher, 18 Dec): a present flipped over before a refresh took it, then a refresh with none
edge = [(1000 + i * R60 + 0.3, 500 + i) for i in range(60)] + [(1000 + 60 * R60 + 16.9, 561), (1000 + 61 * R60 + 16.2, 561)] + \
       [(1000 + i * R60 + 0.3, 500 + i) for i in range(62, 121)]
f = fa_run(edge, 'edge')
check('fa: a present flipped over before any refresh took it is not shown (replaced 1, one 2-refresh interval)',
      f.get('replaced', 0) == 1 and f['b2'] == 1 and f['b3'] == 0 and f['fps'] < 59.6)
late = [(1000 + i * R60 + 16.4, 500 + i) for i in range(60)] + [(1000 + 59 * R60 + 16.4 + 35.0, 562)] + \
       [(1000 + i * R60 + 1.4, 500 + i) for i in range(63, 120)]
f = fa_run(late, 'late')
check('fa: a present 35 ms after the last that the counter says came 3 refreshes later counts 3 refreshes', f['b3'] == 1 and f['mx'] > 49)
nocount = [(1000 + i * R60, 0) for i in range(120)]
f = fa_run(nocount, 'nocount')
check('fa: without the counter (P0) the present times are used as before', abs(f['fps'] - 60) < 0.1 and f.get('replaced', 0) == 0)
import phase
sp = th['shot_phases'] if 'shot_phases' in th else json.load(open(os.path.join(G, 'thresholds.json')))['shot_phases']
for clock, want in (('Wed 13:10 PST', 'day'), ('Wed 09:50 PST', 'day'), ('Wed 09:30 PST', None), ('Wed 16:20 PST', None),
                    ('Wed 19:06 PST', None), ('Wed 20:04 PST', 'night'), ('Thu 02:00 PST', 'night'), ('Thu 05:30 PST', None),
                    ('Wed 17:30 PST', None), ('', None)):
    p, why = phase.phase_of(clock, sp)
    check('phase of %r is %s' % (clock, want), p == want and (want is not None or why))
check('dusk shot is INCONCLUSIVE (not MISSING)', phase.phase_of('Wed 17:30 PST', sp)[1].startswith('INCONCLUSIVE'))
check('no clock is MISSING (not INCONCLUSIVE)', not phase.phase_of('', sp)[1].startswith('INCONCLUSIVE'))
shutil.rmtree(T)
print('gate_test: %d failed' % fails); sys.exit(1 if fails else 0)
