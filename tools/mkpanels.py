#!/usr/bin/env python3
"""Draws the control-panel overviews in docs/images from the profiles in sample/panels.
Run it after changing a profile:  python3 tools/mkpanels.py"""
import os
from html import escape

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SANS, MONO = 'Helvetica, Arial, sans-serif', 'Menlo, Consolas, monospace'
INK, SUB = '#0f172a', '#475569'
COL = {  # function group: fill, stroke, legend text
    'chan': ('#dbeafe', '#1d4ed8', 'moves a channel (servo)'),
    'gain': ('#ede9fe', '#6d28d9', 'servo gain'),
    'torque': ('#fce7f3', '#be185d', 'servo torque on / off'),
    'arm': ('#fee2e2', '#b91c1c', 'arm for recording'),
    'solo': ('#fef3c7', '#b45309', 'solo'),
    'mute': ('#ffedd5', '#c2410c', 'mute'),
    'trans': ('#dcfce7', '#15803d', 'transport'),
    'free': ('#f8fafc', '#94a3b8', 'free / used by the panel itself'),
}
NAMES = {'gain': 'Gain', 'torque': 'Torque', 'home': 'Home', 'teach': 'Teach', 'stepb': 'Step <', 'stepf': 'Step >', 'loop': 'Loop',
         'stop': 'Stop', 'stophome': 'Stop/Home', 'play': 'Play', 'playtoggle': 'Play', 'rec': 'Rec', 'rectoggle': 'Rec'}


class Panel:
    def __init__(self, file):
        self.rules, self.rings = {}, {}
        for line in open(os.path.join(ROOT, 'sample/panels', file), encoding='utf-8'):
            t = [x.strip() for x in line.split('#')[0].split(',')]
            if t[0] == 'in':
                self.rules[t[1], int(t[2])] = (t[3], t[4] if len(t) > 4 else '')
            if t[0] == 'out' and t[3] == 'pos':
                self.rings[int(t[2])] = t[4]

    def what(self, src, num):  # -> (label, group)
        if (src, num) not in self.rules:
            return 'free', 'free'
        act, arg = self.rules[src, num]
        if act in ('val', 'rel'):
            return 'ch ' + arg, 'chan'
        if act in ('arm', 'solo', 'mute'):
            return f'{act} {arg}', act
        return NAMES[act], act if act in ('gain', 'torque') else 'trans'


class Svg:
    def __init__(self, w, h, title):
        self.w, self.h, self.used, self.o = w, h, [], []
        self.o.append(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" aria-label="{escape(title)}">')
        self.o.append(f'<rect width="{w}" height="{h}" rx="10" fill="#f8fafc"/>')
        self.text(w / 2, 30, title, 17, bold=True)

    def text(self, x, y, s, size=11, col=INK, bold=False, mono=False, anchor='middle'):
        self.o.append(f'<text x="{x:g}" y="{y:g}" font-family="{MONO if mono else SANS}" font-size="{size}" fill="{col}" '
                      f'text-anchor="{anchor}"{" font-weight=" + chr(34) + "bold" + chr(34) if bold else ""}>{escape(s)}</text>')

    def box(self, x, y, w, h, fill='#e2e8f0', stroke='#64748b', r=14, sw=2, dash=False):
        self.o.append(f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="{r}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"'
                      f'{" stroke-dasharray=" + chr(34) + "4 3" + chr(34) if dash else ""}/>')

    def style(self, g):
        if g not in self.used:
            self.used.append(g)
        return COL[g][0], COL[g][1], g == 'free'

    def button(self, x, y, label, g, num='', w=66, h=28):  # x = centre, y = top
        f, s, d = self.style(g)
        self.box(x - w / 2, y, w, h, f, s, 5, 1.6, d)
        self.text(x, y + h / 2 + 4, label, 11.5, bold=g != 'free', col=SUB if g == 'free' else INK)
        if num:
            self.text(x, y + h + 13, num, 10, SUB, mono=True)

    def encoder(self, x, y, label, g, num, push='', r=25):  # y = centre
        f, s, d = self.style(g)
        self.o.append(f'<circle cx="{x:g}" cy="{y:g}" r="{r + 5}" fill="none" stroke="{s}" stroke-width="3" stroke-dasharray="2 4.6"/>')
        self.o.append(f'<circle cx="{x:g}" cy="{y:g}" r="{r}" fill="{f}" stroke="{s}" stroke-width="1.8"/>')
        self.text(x, y + 4, label, 11.5, bold=True)
        self.text(x, y + r + 20, num, 10, SUB, mono=True)
        if push:
            self.text(x, y + r + 33, push, 10, SUB)

    def fader(self, x, y, h, label, g, num, head, knob=0.55):
        f, s, _ = self.style(g)
        self.text(x, y - 8, head, 10, SUB)
        self.o.append(f'<line x1="{x:g}" y1="{y:g}" x2="{x:g}" y2="{y + h:g}" stroke="#334155" stroke-width="4" stroke-linecap="round"/>')
        ky = y + (h - 34) * knob
        self.box(x - 25, ky, 50, 34, f, s, 6, 1.8)
        self.text(x, ky + 21, label, 11.5, bold=True)
        self.text(x, y + h + 17, num, 10, SUB, mono=True)

    def legend(self, y):
        items = [k for k in COL if k in self.used]
        widths = [30 + 6.0 * len(COL[k][2]) + 16 for k in items]
        x = (self.w - sum(widths)) / 2
        for k, w in zip(items, widths):
            self.box(x, y - 11, 18, 14, COL[k][0], COL[k][1], 3, 1.4, k == 'free')
            self.text(x + 25, y, COL[k][2], 11.5, anchor='start')
            x += w

    def notes(self, y, lines):
        for i, l in enumerate(lines):
            self.text(self.w / 2, y + 18 * i, l, 12, '#334155')

    def save(self, name):
        p = os.path.join(ROOT, 'docs/images', name)
        with open(p, 'w', encoding='utf-8') as f:
            f.write('\n'.join(self.o) + '\n</svg>\n')
        print(os.path.relpath(p, ROOT))


def mini():
    p, s = Panel('xtouch_mini.map'), Svg(920, 440, 'Behringer X-Touch Mini, layer A (standard mode)')
    s.box(20, 48, 880, 290)
    for i in range(8):
        x = 72 + i * 94
        s.encoder(x, 98, *p.what('cc', i + 1), f'CC {i + 1}', 'push: ' + p.what('note', i)[0])
        s.button(x, 184, *p.what('note', 8 + i), f'note {8 + i}')
        s.button(x, 254, *p.what('note', 16 + i), f'note {16 + i}')
    s.fader(840, 90, 180, *p.what('cc', 9), 'CC 9', 'fader')
    s.legend(364)
    s.notes(390, ['Rings and button LEDs follow the station (MIDI channel 11). Teach = guide the arm by hand.',
                  'Layer B is meant for channels 9-16; its numbers are not confirmed and it has no LED feedback.'])
    s.save('xtouch-layout.svg')


def compact():
    p, s = Panel('xtouch_compact.map'), Svg(1150, 800, 'Behringer X-Touch Compact, layer A (standard mode)')
    s.box(20, 48, 1110, 650)
    X = [68 + i * 88 for i in range(9)]
    for i in range(8):
        assert ('cc', 10 + i) not in p.rules
        s.encoder(X[i], 98, 'free', 'free', f'CC {10 + i}', 'push: ' + p.what('note', i)[0])
        s.text(X[i], 171, f'ring: ch {p.rings[26 + i]}', 10, SUB)
        for r in range(3):
            n = 16 + 8 * r + i
            s.button(X[i], 192 + 58 * r, *p.what('note', n), f'note {n}')
    for i in range(9):
        s.fader(X[i], 398, 200, *p.what('cc', i + 1), f'CC {i + 1}', 'master' if i == 8 else f'fader {i + 1}')
        s.button(X[i], 634, *p.what('note', 40 + i), f'note {40 + i}')
    s.box(836, 62, 280, 380, '#eef2f7', '#94a3b8', 10, 1.2)
    for i in range(8):
        s.encoder(910 + 132 * (i % 2), 104 + 92 * (i // 2), *p.what('cc', 18 + i), f'CC {18 + i}', 'push: ' + p.what('note', 8 + i)[0], r=22)
    for y, lab in ((470, 'A'), (510, 'B')):
        s.button(976, y, 'Layer ' + lab, 'free')
    s.box(836, 556, 280, 132, '#eef2f7', '#94a3b8', 10, 1.2)
    for i in range(6):
        s.button(888 + 88 * (i % 3), 570 + 58 * (i // 3), *p.what('note', 49 + i), f'note {49 + i}')
    s.legend(726)
    s.notes(754, ['Motor faders follow the arm and the gain; only a fader you touch moves a servo. Keep the panel on layer A.',
                  'Torque off releases every joint: hold the arm. Torque on holds the pose it is in, strength rising within 1 s. Stop, pressed again when stopped, moves it slowly to its start position.'])
    s.save('panel-xtouch-compact.svg')


def bcf():
    p, s = Panel('bcf2000.map'), Svg(1000, 760, 'Behringer BCF2000 with the preset tools/bcf2000_preset.bcl')
    s.box(20, 48, 960, 610)
    X = [70 + i * 90 for i in range(8)]
    for i in range(8):
        s.encoder(X[i], 98, *p.what('cc', i + 1), f'CC {i + 1}', 'push: ' + p.what('cc', 33 + i)[0])
        s.button(X[i], 182, *p.what('cc', 65 + i), f'CC {65 + i}')
        s.button(X[i], 240, *p.what('cc', 73 + i), f'CC {73 + i}')
        s.fader(X[i], 330, 280, *p.what('cc', 81 + i), f'CC {81 + i}', f'fader {i + 1}')
    A, B = 830, 916
    s.box(788, 72, 170, 50, '#1e293b', '#0f172a', 8, 1.5)
    s.text(873, 105, 'P- 1', 22, '#fca5a5', bold=True, mono=True)

    def block(y, h, title):
        s.box(780, y, 186, h, '#eef2f7', '#94a3b8', 8, 1.2)
        s.text(873, y + 15, title, 10, SUB)
    block(142, 100, 'ENCODER GROUPS: keep on 1')
    for i in range(4):
        s.button((A, B)[i % 2], 164 + 38 * (i // 2), f'group {i + 1}', 'free')
    block(286, 100, 'function keys')
    for i, t in enumerate(('STORE', 'LEARN', 'EDIT', 'EXIT')):
        s.button((A, B)[i % 2], 308 + 38 * (i // 2), t, 'free')
    block(402, 62, 'PRESET: keep on 1')
    for i, t in enumerate(('<', '>')):
        s.button((A, B)[i], 424, t, 'free')
    block(488, 144, 'transport')
    for i in range(4):
        s.button((A, B)[i % 2], 510 + 58 * (i // 2), *p.what('cc', 89 + i), f'CC {89 + i}')
    s.legend(686)
    s.notes(714, ['Motor faders follow the arm, but cannot feel your hand: the motor takes over 0.5 s after the last movement.',
                  'Torque off releases every joint: hold the arm. Torque on holds the pose it is in. Home moves it slowly to its start position.'])
    s.save('panel-bcf2000.svg')


if __name__ == '__main__':
    mini()
    compact()
    bcf()
