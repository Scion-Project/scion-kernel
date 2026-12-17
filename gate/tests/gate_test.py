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

# --- the verdict --------------------------------------------------------------------------------------------
base = {'image': {'name': 'test'}, 'fps': {g: {'fps': 57.0, 'gt33': 3.0, 'spread': 0.4} for g in ('flicks', 'settings', 'openclose', 'switcher')},
        'crash_sigs': ['chronod sig 6 pc+0x101fc'], 'known_fail': []}
okshot = {'ok': True, 'ssim': 0.95, 'fails': []}
def run(mut=None, quick=False, kf=()):
    d = tempfile.mkdtemp(dir=T); os.makedirs(d + '/results')
    res = dict(boot={'ok': True, 'backboardd_proven': True, 'springboard_native': True, 'bridge': [], 'markers': [], 'not_allowed': []},
               lock=[{'W': '3', 'dark': '1', 'extra': '0', 'wake_s': '0.2'}] * (10 if quick else 50),
               fps={g: {'fps': 57.1, 'gt33': 3.2} for g in ('flicks', 'settings', 'openclose', 'switcher')},
               stress={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {'xpcproxy': 40}, 'seconds': 480 if quick else 7200},
               faultleg={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {}, 'seconds': 600 if quick else 1200},
               idle={'counts': {}, 'crash_exits': {}, 'crash_loops': {}, 'kills': {}, 'seconds': 300 if quick else 1800, 'extra': 0},
               heat={'max': 70.0, 'hot_stop': False}, crash=['chronod sig 6 pc+0x101fc', 'bluetoothd sig 11 pc+0x0'],
               shots={'home': okshot, 'lock': okshot, 'settings': okshot}, tear={'ok': True, 'detail': 'panel off first'},
               panel={'ok': True, 'detail': 'boot: MTP (C8) 1, no MTP 0; readback 3/3'})
    if mut: mut(res)
    for k, v in res.items():
        if v is not None: json.dump(v, open('%s/results/%s.json' % (d, k), 'w'))
    return report.judge(d, quick, dict(base, known_fail=list(kf)))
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
 'an unlisted process killed twice': lambda r: r['stress']['kills'].update(SpringBoard=2),
}
for name, mut in V.items():
    check('broken variant FAILS: ' + name, run(mut)['verdict'] == 'FAIL')
r = run(V['fade tear (pixel fade)'], kf=['tear'])
check('known-fail item (tear) stays KNOWN-FAIL and does not fail the run', r['verdict'] == 'PASS' and any(i['status'] == 'KNOWN-FAIL' for i in r['items']))
r = run(kf=['tear'])
check('a known-fail item that now passes is reported FIXED', any(i['status'] == 'FIXED' and i['item'] == 'tear' for i in r['items']))
r = run(lambda r: r.update(shots={'_phase': {'inconclusive': 'INCONCLUSIVE: phone clock 16:30 is 30 min from the day window edge'}}))
check('shots near a phase change: INCONCLUSIVE, not PASS or FAIL', r['verdict'] == 'INCONCLUSIVE' and sum(i['status'] == 'INCONCLUSIVE' for i in r['items']) == 3)
r = run(lambda r: (r.update(shots={'_phase': {'inconclusive': 'INCONCLUSIVE: x'}}), r['fps']['settings'].update(fps=55.0)))
check('an INCONCLUSIVE shot does not hide a FAIL elsewhere', r['verdict'] == 'FAIL')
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
