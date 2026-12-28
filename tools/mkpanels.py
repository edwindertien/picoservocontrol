#!/usr/bin/env python3
"""Draws the control-panel overviews in docs/images from the profiles in sample/panels.
Run it after changing a profile:  python3 tools/mkpanels.py"""
import json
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
    'hold': ('#ffedd5', '#c2410c', 'hold the channel'),
    'pattern': ('#cffafe', '#0e7490', 'pattern generator'),
    'trans': ('#dcfce7', '#15803d', 'transport'),
    'free': ('#f8fafc', '#94a3b8', 'free / used by the panel itself'),
}
NAMES = {'gain': 'Gain', 'torque': 'Torque', 'home': 'Home', 'teach': 'Teach', 'stepb': 'Step <', 'stepf': 'Step >', 'loop': 'Loop',
         'stop': 'Stop', 'stophome': 'Stop/Home', 'play': 'Play', 'playtoggle': 'Play', 'rec': 'Rec', 'rectoggle': 'Rec',
         'rewind': 'Start', 'takeprev': 'Take <', 'takenext': 'Take >',
         'amp': 'ampl.', 'freq': 'freq.', 'phase': 'phase'}


class Panel:
    def __init__(self, file):
        self.rules, self.rings, self.args = {}, {}, {}
        for line in open(os.path.join(ROOT, 'sample/panels', file), encoding='utf-8'):
            t = [x.strip() for x in line.split('#')[0].split(',')]
            if t[0] == 'in':
                self.rules[t[1], int(t[2])] = (t[3], t[4] if len(t) > 4 else '')
                self.args[t[1], int(t[2])] = t[5:]
            if t[0] == 'in' and t[3] == 'jog':
                self.speed = t[5:]
            if t[0] == 'out' and t[3] == 'pos':
                self.rings[int(t[2])] = t[4]

    def what(self, src, num):  # -> (label, group)
        if (src, num) not in self.rules:
            return 'free', 'free'
        act, arg = self.rules[src, num]
        if act in ('val', 'rel'):
            return 'ch ' + arg, 'chan'
        if act in ('amp', 'freq', 'phase'):
            return NAMES[act], 'pattern'
        if act == 'hold':
            return f'hold {arg}', 'hold'
        if act in ('arm', 'solo', 'mute'):
            return f'{act} {arg}', act
        if act == 'gainstep':
            return 'Gain ' + ('-' if self.args[src, num][0].startswith('-') else '+'), 'gain'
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



def studio():
    p, s = Panel('nkstudio.map'), Svg(1120, 720, 'Korg nanoKONTROL Studio, assignable mode')
    s.box(20, 48, 1080, 560)
    X = [452 + i * 84 for i in range(8)]
    for i in range(8):
        for r, (c0, name) in enumerate(((48, 'Mute'), (32, 'Solo'), (64, 'Rec'), (80, 'Select'))):
            s.button(X[i], 66 + 52 * r, *p.what('cc', c0 + i), f'CC {c0 + i}')
            if i == 0:
                s.text(X[0] - 42, 85 + 52 * r, name, 11, SUB, anchor='end')
        s.encoder(X[i], 312, *p.what('cc', 16 + i), f'CC {16 + i}')
        s.fader(X[i], 398, 170, *p.what('cc', i), f'CC {i}', f'fader {i + 1}')
    C = [76 + 80 * i for i in range(4)]

    def key(x, y, printed, num, h=28):
        s.text(x, y - 5, printed, 10, SUB)
        s.button(x, y, *p.what('cc', num), f'CC {num}', h=h)
    s.button(C[0], 90, 'Scene', 'free')
    for x in range(5):
        s.o.append(f'<circle cx="{C[1] - 10 + 42 * x:g}" cy="104" r="4" fill="none" stroke="{SUB}"/>')
    for x, printed, num in zip(C, ('Cycle', 'Marker Set', 'Marker <', 'Marker >'), (46, 55, 56, 57)):
        key(x, 150, printed, num)
    for x, printed, num in zip(C, ('<<', '>>', 'Track <', 'Track >'), (43, 44, 58, 59)):
        key(x, 214, printed, num)
    for x, printed, num in zip(C, ('|<', 'stop', 'play', 'record'), (47, 42, 41, 45)):
        key(x, 278, printed, num, 42)
    assert 'speed' in p.speed
    f, st, _ = s.style('trans')
    s.o.append(f'<circle cx="196" cy="470" r="88" fill="#cbd5e1" stroke="#64748b" stroke-width="2"/>')
    s.o.append(f'<circle cx="196" cy="470" r="70" fill="{f}" stroke="{st}" stroke-width="1.8"/>')
    s.text(196, 462, 'Scrub', 13, bold=True)
    s.text(196, 480, 'through the take', 11)
    s.text(196, 580, 'jog wheel: CC 43 back, CC 44 forward', 10, SUB, mono=True)
    s.legend(636)
    s.notes(664, ['Start = first pose of the take. Stop, pressed again when stopped, moves the arm slowly to its start position. Torque off releases every joint: hold the arm.',
                  'Mute 8 sends the same number as Marker Set (CC 55), so it switches the torque too. Fader 8 and the Marker < > keys both set the gain, 30 to 100 %.',
                  'The jog wheel sends its speed as value (1 slow ... 10 fast); << and >> send 127 on the same numbers.'])
    s.save('panel-nanokontrol-studio.svg')



def nk2():
    p, s = Panel('nanokontrol2.map'), Svg(1350, 500, 'Korg nanoKONTROL2, Control Mode CC, LED Mode External')
    s.box(20, 48, 1310, 350)
    for i in range(8):
        x = 440 + i * 116
        s.encoder(x + 8, 98, *p.what('cc', 16 + i), f'CC {16 + i}', r=22)
        s.fader(x + 38, 186, 176, *p.what('cc', i), f'CC {i}', f'fader {i + 1}')
        for r, (c0, name) in enumerate(((32, 'S'), (48, 'M'), (64, 'R'))):
            s.text(x - 22, 188 + 62 * r, name, 10, SUB)
            s.button(x - 22, 192 + 62 * r, *p.what('cc', c0 + i), f'CC {c0 + i}', w=50)
    C = [68 + 70 * i for i in range(5)]

    def key(x, y, printed, num, h=28):
        s.text(x, y - 5, printed, 10, SUB)
        s.button(x, y, *p.what('cc', num), f'CC {num}', w=66, h=h)
    for x, printed, num in zip(C, ('Track <', 'Track >'), (58, 59)):
        key(x, 150, printed, num)
    for x, printed, num in zip((C[0], C[2], C[3], C[4]), ('Cycle', 'Marker Set', 'Marker <', 'Marker >'), (46, 60, 61, 62)):
        key(x, 220, printed, num)
    for x, printed, num in zip(C, ('<<', '>>', 'stop', 'play', 'record'), (43, 44, 42, 41, 45)):
        key(x, 290, printed, num, 42)
    s.legend(428)
    s.notes(456, ['Stop, pressed again when stopped, moves the arm slowly to its start position. Torque off releases every joint: hold the arm.',
                  'Fader 8 and the Marker < > keys both set the gain, 30 to 100 %. << and >> move 100 ms through the take.'])
    s.save('panel-nanokontrol2.svg')


def wiimote():
    p, s = Panel('wiimote.map'), Svg(1120, 740, 'Nintendo Wiimote with Nunchuk')
    with open(os.path.join(ROOT, 'sample/maps/wiimote-arm.json'), encoding='utf-8') as f:
        knobs = {n['p']['bind']: n['p']['name'] for n in json.load(f)['nodes'] if n['type'] == 'in.knob'}
    assert knobs == {'axis 0': 'Nunchuk X pan', 'axis 1': 'Nunchuk Y extend', 'axis 2': 'Roll head', 'axis 3': 'Pitch tilt',
                     'btn 2': 'B tilt on', 'btn 3': 'A beak'}, knobs          # the labels below describe this graph

    def key(x, y, printed, num, w=74):
        s.text(x, y - 5, printed, 10, SUB)
        s.button(x, y, *p.what('btn', num), f'btn {num}', w=w)
    fill, st, _ = s.style('chan')
    # Nunchuk
    s.text(185, 66, 'Nunchuk', 13, bold=True)
    s.box(50, 78, 270, 510, r=100)
    s.o.append(f'<circle cx="185" cy="236" r="62" fill="#cbd5e1" stroke="#64748b" stroke-width="2"/>')
    s.o.append(f'<circle cx="185" cy="236" r="40" fill="{fill}" stroke="{st}" stroke-width="1.8"/>')
    s.text(185, 240, 'Stick', 13, bold=True)
    s.text(185, 146, 'up: stretch out', 11.5, bold=True)
    s.text(185, 162, 'lift + elbow, ch 2 and 3', 10, SUB)
    s.text(92, 232, 'pan', 11.5, bold=True)
    s.text(92, 247, 'ch 1', 10, SUB)
    s.text(278, 232, 'pan', 11.5, bold=True)
    s.text(278, 247, 'ch 1', 10, SUB)
    s.text(185, 320, 'down: elbow half way', 11.5, bold=True)
    s.text(185, 336, 'centre: folded in', 10, SUB)
    s.text(185, 394, 'on the front edge', 10, SUB)
    key(185, 420, 'C', 13)
    key(185, 486, 'Z', 14)
    # Wiimote
    s.text(540, 66, 'Wiimote', 13, bold=True)
    s.box(405, 78, 270, 560, r=26)
    key(540, 104, 'D-pad up', 11)
    key(456, 146, 'left', 8)
    key(624, 146, 'right', 9)
    key(540, 188, 'down', 10)
    s.o.append(f'<circle cx="540" cy="290" r="34" fill="{fill}" stroke="{st}" stroke-width="1.8"/>')
    s.text(540, 287, 'A', 13, bold=True)
    s.text(540, 302, 'beak', 11.5, bold=True)
    s.text(540, 340, 'hold = open, ch 6 (btn 3)', 10, SUB)
    s.box(446, 366, 188, 48, fill, st, 10, 1.8, True)
    s.text(540, 386, 'B: hold to tilt', 11.5, bold=True)
    s.text(540, 402, 'trigger on the underside (btn 2)', 10, SUB)
    key(452, 446, '-', 4)
    key(540, 446, 'HOME', 7)
    key(628, 446, '+', 12)
    key(540, 518, '1', 1)
    key(540, 580, '2', 0)

    def remote(cx, cy, w, h, ang):
        s.o.append(f'<rect x="{cx - w / 2:g}" y="{cy - h / 2:g}" width="{w}" height="{h}" rx="9" fill="none" stroke="#94a3b8" stroke-width="1.5" stroke-dasharray="4 3"/>')
        s.o.append(f'<rect x="{cx - w / 2:g}" y="{cy - h / 2:g}" width="{w}" height="{h}" rx="9" fill="{fill}" stroke="{st}" stroke-width="1.8" transform="rotate({ang} {cx} {cy})"/>')
    s.text(900, 66, 'Tilt the Wiimote, only while B is held', 13, bold=True)
    for y, head, sub, view, w, h, ang in (
            (78, 'left / right: roll', 'channel 5, half way to the end at 60 degrees', 'seen from behind', 84, 60, 28),
            (366, 'nose up / down: head tilt', 'channel 4, to the end at 60 degrees', 'seen from the side, nose on the right', 190, 38, -24)):
        s.box(730, y, 340, 272, '#eef2f7', '#94a3b8', 10, 1.2)
        s.text(900, y + 28, head, 12.5, bold=True)
        s.text(900, y + 45, sub, 10, SUB)
        remote(900, y + 142, w, h, ang)
        s.text(900, y + 234, view, 10, SUB)
    s.legend(670)
    s.notes(698, ['Let go of B: roll and head stay where they are. Hold it again: they glide to the tilt of the Wiimote in 0.3 s.',
                  'Home, or pressing 1 and 2 to connect: the arm waits until you use the stick, A or B.'])
    s.save('panel-wiimote.svg')



def midimix():
    p, s = Panel('midimix.map'), Svg(1100, 730, 'Akai MIDImix')
    s.box(20, 48, 1060, 590)
    X = [80 + i * 102 for i in range(8)]
    for i in range(8):
        c0 = (16, 20, 24, 28, 46, 50, 54, 58)[i]
        for r in range(3):
            s.encoder(X[i], 100 + 88 * r, *p.what('cc', c0 + r), f'CC {c0 + r}', r=24)
        s.button(X[i], 340, *p.what('note', 3 * i + 1), f'note {3 * i + 1}')
        s.button(X[i], 396, *p.what('note', 3 * i + 3), f'note {3 * i + 3}')
        s.fader(X[i], 468, 146, *p.what('cc', c0 + 3), f'CC {c0 + 3}', f'offset {i + 1}')
    M = 990
    for y, printed, n in ((100, 'BANK LEFT', 25), (170, 'BANK RIGHT', 26), (340, 'SOLO', 27)):
        s.text(M, y - 5, printed, 10, SUB)
        s.button(M, y, *p.what('note', n), f'note {n}')
    s.button(M, 250, 'SEND ALL', 'free', w=78)
    s.used.remove('free')                            # says what it is; keeps the legend within the width
    s.fader(M, 468, 146, *p.what('cc', 62), 'CC 62', 'master')
    s.legend(666)
    s.notes(692, ['Amplitude at zero: the fader moves the joint over its full range. Otherwise the joint swings around the fader position.',
                  'Hold (MUTE) stops one channel where it is; press again to go on. Torque off releases every joint: hold the arm.'])
    s.save('panel-midimix.svg')


if __name__ == '__main__':
    mini()
    compact()
    bcf()
    studio()
    nk2()
    wiimote()
    midimix()
