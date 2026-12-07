#!/usr/bin/env python3
"""Rewrite the generated fist-frame table in vr_weapons.mml files from Blender timeline marker names.

    python tools/sync_hand_frames.py punch=0 fist=10 open=15 trigger=16 -- FILE.mml [FILE.mml ...]

Replaces everything between the "BEGIN fist frames" and "END fist frames" comment lines with one
<vr_hand_frame name= frame=> per marker (sorted by frame). The markers live in the weapons .blend on the
fist's timeline; run this at every fist export so frame numbers in the MML can never drift from the model.
A file without the BEGIN/END block is reported and left alone. Line endings are preserved.
"""
import re
import sys

BEGIN = '<!-- BEGIN fist frames'
END = '<!-- END fist frames -->'


def main():
    if '--' not in sys.argv:
        print(__doc__)
        sys.exit(2)
    i = sys.argv.index('--')
    pairs, files = sys.argv[1:i], sys.argv[i + 1:]
    markers = []
    for p in pairs:
        name, _, frame = p.partition('=')
        if not re.fullmatch(r'[A-Za-z0-9_]+', name) or not frame.isdigit():
            sys.exit(f'bad marker {p!r} (want name=frame, name = letters/digits/_)')
        markers.append((int(frame), name))
    markers.sort()
    width = max(len(n) for _, n in markers) + 2
    rc = 0
    for path in files:
        data = open(path, 'rb').read().decode('utf-8')
        nl = '\r\n' if '\r\n' in data else '\n'
        b, e = data.find(BEGIN), data.find(END)
        if b < 0 or e < b:
            print('no BEGIN/END fist frames block:', path)
            rc = 1
            continue
        line_start = data.rfind('\n', 0, b) + 1
        indent = data[line_start:b]
        body_start = data.index('\n', b) + 1
        body = ''.join(f'{indent}<vr_hand_frame name={chr(34) + n + chr(34):<{width}} frame="{f}"/>{nl}'
                       for f, n in markers)
        end_line = data.rfind('\n', 0, e) + 1
        out = data[:body_start] + body + data[end_line:]
        if out != data:
            open(path, 'wb').write(out.encode('utf-8'))
            print('updated', path)
        else:
            print('unchanged', path)
    sys.exit(rc)


if __name__ == '__main__':
    main()
