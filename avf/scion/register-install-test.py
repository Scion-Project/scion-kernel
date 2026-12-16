#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Host test of register-install.py: no phone, no Apple file.

  python3 avf/scion/register-install-test.py

Checks, on a list shaped like the Scion app's shared_prefs/installs.xml (Installs.kt):
  1. install 1 and every other key come out unchanged, the new install is appended with the AVF backend, the
     display on (avf_display), the network off, next_id bumped, the selected install left alone;
  2. a second run with the same folder changes nothing (the installer may be run twice);
  3. a list with no next_id gets one.
Prints one line per check and the totals; exits 1 if any failed.
"""
import json, os, subprocess, sys, tempfile
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, 'register-install.py')
VM = '/data/user/0/io.github.dylanneve1.iosonpixel/files/ios165'
FIRST = {
    'id': '1', 'name': 'iOS 14 (iPhone 11)',
    'internal_dir': '/data/user/0/io.github.dylanneve1.iosonpixel/files/vm',
    'shared_dir': '/storage/emulated/0/Android/data/io.github.dylanneve1.iosonpixel/files/vm',
    'internal': True, 'legacy': True,
    'settings': {'backend': 'qemu', 'security': 'full', 'ram_gb': 6, 'smp': 7, 'extra_args': '-x',
                 'avf_display': False, 'avf_network': False, 'avf_camera': True},
}

passed = failed = 0


def check(name, ok, why=''):
    global passed, failed
    if ok:
        passed += 1
        print(f'ok    {name}')
    else:
        failed += 1
        print(f'FAIL  {name}{": " + why if why else ""}')


def prefs(installs, next_id=None, current='1'):
    root = ET.Element('map')
    e = ET.SubElement(root, 'string', {'name': 'list'})
    e.text = json.dumps(installs, separators=(',', ':'))
    ET.SubElement(root, 'string', {'name': 'current'}).text = current
    if next_id is not None:
        ET.SubElement(root, 'int', {'name': 'next_id', 'value': str(next_id)})
    return ET.tostring(root, encoding='unicode')


def run(xml_text, d):
    src, dst = os.path.join(d, 'in.xml'), os.path.join(d, 'out.xml')
    open(src, 'w').write(xml_text)
    r = subprocess.run([sys.executable, '-I', TOOL, src, dst, VM], capture_output=True, text=True)
    if r.returncode != 0:
        return None, r.stderr
    return ET.parse(dst).getroot(), r.stdout


def parsed(root):
    by = {e.get('name'): e for e in root}
    return by, json.loads(by['list'].text)


with tempfile.TemporaryDirectory() as d:
    root, out = run(prefs([FIRST], next_id=2), d)
    check('runs', root is not None, out)
    by, lst = parsed(root)
    check('install 1 unchanged', lst[0] == FIRST, json.dumps(lst[0]))
    check('one install added', len(lst) == 2, str(len(lst)))
    new = lst[-1]
    check('new: the AVF backend', new['settings'].get('backend') == 'avf')
    check('new: the display on', new['settings'].get('avf_display') is True, json.dumps(new['settings']))
    check('new: the network stays as install 1 has it (off)', new['settings'].get('avf_network') is False)
    check('new: its folder', new['internal_dir'] == VM and new['internal'] is True)
    check('new: id 2, next_id 3', new['id'] == '2' and by['next_id'].get('value') == '3',
          f"{new['id']} {by['next_id'].get('value')}")
    check('selected install left alone', by['current'].text == '1')
    check('the keys install 1 has, and no others but avf_display',
          set(new['settings']) == set(FIRST['settings']) | {'avf_display'}, str(sorted(new['settings'])))

    again, out = run(ET.tostring(root, encoding='unicode'), d)
    _, lst2 = parsed(again)
    check('a second run changes nothing', lst2 == lst and 'already registered' in out, out.strip())

    root3, _ = run(prefs([FIRST]), d)
    by3, lst3 = parsed(root3)
    check('no next_id: one is written', by3.get('next_id') is not None and lst3[-1]['id'] == '2')

print(f'register-install-test: {passed} passed, {failed} failed, of {passed + failed}')
sys.exit(1 if failed else 0)
