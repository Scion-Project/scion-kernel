#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Uses a system running under QEMU like a person, for hours: opens and closes every app, types, scrolls, locks, unlocks.

usage: soak.py RUNDIR SECONDS [--only NAME,...] [--pictures DIR] [--slow N]
  RUNDIR holds QEMU's socket "qmp" and its serial log "log" (qemu/run-lga-ufs.sh). Written there:
    marks.jsonl   one line per thing done: host time, line of the log at its start, name, seconds, how it ended, picture
                  and the programs that crashed meanwhile
  Stops before SECONDS when QEMU ends or the file RUNDIR/stop appears. tools/ios27/soak/soak-report.py reads the marks and the log.

A thing done starts and must end on the Home Screen. Ends: ok; blank (one colour where a program should be); same (Home never went
away, or is back); ended (the program crashed); away (Home did not come back by the gestures). Emulation is slow: nothing is judged by
its time, times are only written down.
iOS locks itself 30 seconds after the last touch, so a wait taps the status bar's left corner every 9 seconds, which does nothing.
"""
import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from soakscreen import CORNER, Phone, alert, change, colours, drawn, first_page, is_home, png  # noqa: E402

# the Home Screen of a new iPhone, places as fractions of the screen
COLUMNS, ROWS = (0.137, 0.378, 0.622, 0.863), (0.355, 0.473, 0.590, 0.708)
GRID = 'FaceTime Calendar Photos Mail Notes Clock Maps TV News AppStore Games Health Wallet Settings'.split()
DOCK = 'Phone Safari Messages Music'.split()
APPS = {name: (COLUMNS[i % 4], ROWS[i // 4]) for i, name in enumerate(GRID)}
APPS.update({name: (x, 0.930) for name, x in zip(DOCK, COLUMNS)})
PAGE2 = 'Weather Stocks FindMy Home Podcasts Books Fitness Watch Contacts Files Preview Utilities Reminders iTunesStore Translate Freeform Journal Tips'
APPS2 = {name: (COLUMNS[i % 4], 0.12 + 0.1175 * (i // 4)) for i, name in enumerate(PAGE2.split())}
# the places in an open folder (the middle of the icons: a touch between an icon and its name is lost now and then)
FOLDER = tuple((x, y) for y in (0.36, 0.483, 0.605) for x in (0.26, 0.50, 0.74))
# the program behind a name, where it is another
PROGRAMS = dict(p.split('=') for p in '''Calendar=MobileCal Mail=MobileMail Notes=MobileNotes Clock=MobileTimer TV=AppleTV Wallet=Passbook
Settings=Preferences Phone=MobilePhone Safari=MobileSafari Messages=MobileSMS Watch=Bridge iTunesStore=MobileStore
Translate=SequoiaTranslator'''.split())
# rows of a list (Settings), and how many screens of it are gone through
LIST, PAGES = tuple(0.16 + 0.085 * i for i in range(9)), 5


class Soak:
    def __init__(self, phone, pictures, end):
        self.phone, self.pictures, self.end = phone, pictures, end
        self.marks = open(os.path.join(phone.run, 'marks.jsonl'), 'a')
        self.round = 0

    def over(self):
        return time.time() > self.end or os.path.exists(os.path.join(self.phone.run, 'stop'))

    def mark(self, **words):
        words['clock'] = self.phone.clock
        self.marks.write(json.dumps(words) + '\n')
        self.marks.flush()
        print(time.strftime('%H:%M:%S'), words, flush=True)

    def home(self, tries=12):
        """Back to the Home Screen from wherever this is. False when the gestures do not do it."""
        p = self.phone
        i = 0
        while i < tries and not self.over():
            i += 1
            p.follow()
            if not p.power:
                p.button('lock')
                p.wait(8)
            question = alert(p.frame())
            if question:
                p.tap(*question)
                p.wait(4 + p.slow)
                self.mark(at=round(time.time(), 1), line=p.lines, name='alert', end='closed' if not alert(p.frame()) else 'stays')
                continue
            if is_home(p.frame()):
                p.wait(1 + p.slow)
                if is_home(p.frame()) and first_page(p.frame()):
                    return True
                if is_home(p.frame()):
                    p.swipe(0.05, 0.8, 0.95, 0.8)
                    p.wait(3 + p.slow)
                    continue
            p.swipe(0.5, 0.996, 0.5, 0.30, 150)
            for _ in range(5):
                p.wait(4)
                if is_home(p.frame()):
                    break
        return is_home(p.frame()) and first_page(p.frame())

    def settle(self, before, limit):
        """Wait until the picture is another one than `before` and stands still; the frame and the seconds it took."""
        start, last, still = time.time(), before, 0
        limit *= (3 + self.phone.slow) / 4                              # work takes as long as before, animations `slow` times that
        while time.time() - start < limit and not self.over():
            self.phone.wait(3 + self.phone.slow)
            now = self.phone.frame()
            still = still + 1 if change(last, now) < 0.004 and change(before, now) > 0.05 else 0
            last = now
            if still == 2 and colours(now)[0] < 0.999:
                break
        return last, time.time() - start

    def do(self, name, act, limit, after=()):
        """One thing: from Home, act, wait, look, use it a little, and back."""
        p = self.phone
        if not self.home():
            self.mark(at=round(time.time(), 1), line=p.lines, name=name, end='away', seconds=0)
            png(p.frame(), os.path.join(self.pictures, 'r%d-%s-away.png' % (self.round, name)))
            p.button('lock')                                        # off and on again: the Lock Screen, which the next home() opens
            p.wait(10, awake=False)
            p.button('lock')
            p.wait(10)
            return
        p.follow()
        p.programs.clear()
        p.crashed.clear()
        at, line = time.time(), p.lines
        for attempts in (0,) if act in (self.settings, self.lock) else (1, 0):      # a busy system loses a touch now and then
            before = p.frame()
            opened = act()
            if opened is False:                                     # did not get as far as the program: nothing that comes now is it
                now, seconds, end = p.frame(), time.time() - at, 'same'
                if not attempts or not self.home():
                    break
                continue
            if isinstance(opened, bytes):                           # what it went through on the way is not the program either
                before = opened
            now, seconds = self.settle(before, limit)
            for _ in range(3):                                      # another program's question over this one is not this one drawing
                question = alert(now)
                if not question:
                    break
                p.tap(*question)
                self.mark(at=round(time.time(), 1), line=p.lines, name='alert', end='closed', over=name)
                now, more = self.settle(now, limit / 3)
                seconds += more
            end = 'same' if change(before, now) < 0.05 or is_home(now) else 'ok'
            if end == 'ok' or not attempts or not self.home():
                break
        for step in after if end == 'ok' else ():
            step()
            p.wait(6)
        now = p.frame()
        share, colour = colours(now)
        if end == 'ok':                                             # Home in motion looks like a program: a touch that missed, or one that ended
            end = 'blank' if share >= 0.999 else 'same' if is_home(now) else 'ok'
        p.follow()
        if PROGRAMS.get(name, name)[:16] in p.crashed:
            end = 'ended'
        picture = 'r%d-%s.png' % (self.round, name)
        png(now, os.path.join(self.pictures, picture))
        self.mark(at=round(at, 1), line=line, name=name, end=end, seconds=round(seconds), colour=colour, share=round(share, 3),
                  picture=picture, programs=p.programs[:20], crashed=p.crashed[:20])

    def scroll(self):
        self.phone.swipe(0.5, 0.75, 0.5, 0.35, 250)

    def type(self, text):
        """The on-screen keyboard's letters (portrait, English)."""
        for ch in text:
            for row, y, x0 in (('qwertyuiop', 0.705, 0.05), ('asdfghjkl', 0.765, 0.10), ('zxcvbnm', 0.828, 0.20)):
                if ch in row:
                    self.phone.tap(x0 + 0.1 * row.index(ch), y)
            time.sleep(1.2)

    def second_page(self):
        p = self.phone
        for _ in range(4):
            p.swipe(0.95, 0.8, 0.05, 0.8)
            p.wait(3 + p.slow)
            if is_home(p.frame()) and not first_page(p.frame()):
                break
        p.wait(1 + p.slow)
        return p.frame()

    def on_second_page(self, at):
        page = self.second_page()
        self.phone.tap(*at)
        return page

    def folder(self, i):
        """The app at place `i` of the folder Utilities on the second page; the picture of the open folder, False when it did not open."""
        p = self.phone
        closed = self.second_page()
        p.idle = FOLDER[8]                                             # empty, on the page and in the folder: a tap beside a folder closes it
        try:
            return self.open_folder(closed, i)
        finally:
            p.idle = CORNER

    def open_folder(self, closed, i):
        p = self.phone
        p.tap(*APPS2['Utilities'])
        for _ in range(4):                                             # a busy system opens it after minutes; a tap meant for the folder would
            self.settle(closed, 60)                                    # start what is under it on the Home Screen, or nothing
            if not is_home(p.frame()):
                break
        else:
            return False
        p.wait(6 * p.slow)                                             # slow enough to look still while it opens, and it takes no tap until then
        opened = p.frame()
        p.tap(*FOLDER[i])
        return opened

    def settings(self):
        """Every page the first screens of Settings lead to, and back from each by a stroke from the left edge."""
        p = self.phone
        for page in range(PAGES):
            if not self.home() or self.over():
                return
            p.tap(*APPS['Settings'])
            self.settle(p.frame(), 150)
            for _ in range(page):
                p.swipe(0.5, 0.85, 0.5, 0.25, 600)
                p.wait(4)
            for row, y in enumerate(LIST):
                p.follow()
                p.programs.clear()
                top, at, line = p.frame(), time.time(), p.lines
                p.tap(0.5, y)
                now, seconds = self.settle(top, 60)
                share, colour = colours(now)
                name = 'settings-%d-%d' % (page, row)
                png(now, os.path.join(self.pictures, 'r%d-%s.png' % (self.round, name)))
                end = 'same' if change(top, now) < 0.05 else 'blank' if share >= 0.999 else 'ok'
                self.mark(at=round(at, 1), line=line, name=name, end=end, seconds=round(seconds), colour=colour, share=round(share, 3),
                          picture='r%d-%s.png' % (self.round, name), programs=p.programs[:20])
                if end != 'same':
                    p.swipe(0.002, 0.5, 0.8, 0.5, 250)
                    p.wait(8)
                if change(top, p.frame()) > 0.3 or self.over():         # not back on the list
                    break

    def programme(self):
        p = self.phone
        for name, at in APPS.items():
            after = [self.scroll, self.scroll] if name != 'Phone' else [lambda: p.tap(0.62, 0.94), lambda: p.tap(0.38, 0.94)]
            yield name, lambda at=at: p.tap(*at), 150, after
        for i, name in enumerate('VoiceMemos Compass Measure Magnifier Calculator Shortcuts Passwords'.split()):
            yield name, lambda i=i: self.folder(i), 150, ()
        for name, at in APPS2.items():
            yield name, lambda at=at: self.on_second_page(at), 150, [self.scroll]
        yield 'control-centre', lambda: p.swipe(0.92, 0.003, 0.92, 0.45), 60, ()
        yield 'notification-centre', lambda: p.swipe(0.2, 0.003, 0.2, 0.6), 60, ()
        yield 'today', lambda: p.swipe(0.1, 0.5, 0.95, 0.5), 60, [self.scroll]
        yield 'app-library', lambda: (self.second_page(), p.swipe(0.95, 0.8, 0.05, 0.8)), 60, [self.scroll]
        yield 'search', lambda: p.tap(0.5, 0.838), 90, [lambda: self.type('clock')]
        yield 'switcher', lambda: p.swipe(0.5, 0.996, 0.5, 0.60, 1200), 60, [lambda: p.swipe(0.3, 0.5, 0.9, 0.5)]
        yield 'lock', self.lock, 60, ()
        yield 'settings', self.settings, 5, ()

    def lock(self):
        """The power button, a minute of darkness, the button again."""
        p = self.phone
        p.button('lock')
        p.wait(60 * p.slow, awake=False)
        off = not p.power
        p.button('lock')
        p.wait(6)
        self.mark(at=round(time.time(), 1), line=p.lines, name='lock-dark', end='ok' if off and p.power else 'stayed %s' % ('on' if not off else 'off'))

    def start(self):
        """Until the system has drawn something for the first time (many minutes): nothing is touched, a touch would only slow it down."""
        self.phone.follow()
        with open(self.marks.name) as f:
            if '"name": "start"' in f.read():                       # a second driver in one run: what is up now may be a black program
                return
        while not self.over() and not (self.phone.power and drawn(self.phone.frame())):
            if self.phone.power is False:                           # it was on and went to sleep before this began
                self.phone.button('lock')
            self.phone.wait(10, awake=False)
        self.mark(at=round(time.time(), 1), line=self.phone.lines, name='start', end='ok')

    def run(self, only):
        self.start()
        while not self.over():
            self.round += 1
            for name, act, limit, after in self.programme():
                if self.over():
                    break
                if not only or name in only:
                    self.do(name, act, limit, after)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('run')
    ap.add_argument('seconds', type=int)
    ap.add_argument('--only', default='')
    ap.add_argument('--pictures')
    ap.add_argument('--slow', type=int, default=1, help='seconds here for one of the system (tools/ios27/soak/README.md)')
    a = ap.parse_args()
    pictures = a.pictures or os.path.join(a.run, 'pictures')
    os.makedirs(pictures, exist_ok=True)
    soak = Soak(Phone(os.path.abspath(a.run), a.slow), pictures, time.time() + a.seconds)
    try:
        soak.run([n for n in a.only.split(',') if n])
    except (ConnectionError, json.JSONDecodeError) as e:
        sys.exit('soak.py: QEMU is gone (%s)' % e)


if __name__ == '__main__':
    main()
