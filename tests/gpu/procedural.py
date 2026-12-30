"""Independent pixel and route oracle for the procedural Picture chain."""
import json
import struct


TIMES = [0, .25, .25, 1.25, 1.75, 1.875, .125, 0, .375]
RASTER = [False, False, False, False, True, True, True, False, True]


def picture(seconds, raster):
    p = int((seconds % 1) * 65536)
    if int(seconds) % 2:
        p = 65536 - p
    phase = int(seconds * 1000) % 256
    x0 = int(seconds * 48) % 27
    solid = (21, 33, 60)
    out = []
    for y in range(16):
        for x in range(32):
            if raster and x0 + 2 <= x < x0 + 4 and 6 <= y < 12:
                rgb = (94, 242, 212)
            elif raster and x0 <= x < x0 + 6 and 8 <= y < 10:
                rgb = (255, 201, 113)
            else:
                checker = ((x + phase + 72) % 256, (y + phase + 21) % 256,
                           (x // 8 + y // 8 + phase + 1) % 2 * 255)
                graded = [min(255, (a * (65536 - p) + b * p + 32768) // 65536 + 20)
                          for a, b in zip(checker, solid)]
                rgb = tuple((191 * a + 64 * b + 127) // 255 for a, b in zip(solid, graded))
            out.append(0xff000000 | rgb[0] << 16 | rgb[1] << 8 | rgb[2])
    return out


def validate(stdout, accelerated, output, label):
    captures = [json.loads(line[len(b'PROCEDURAL:'):]) for line in stdout.splitlines()
                if line.startswith(b'PROCEDURAL:')]
    assert len(captures) == 1, (label, 'no complete procedural capture')
    rows = captures[0]
    assert [row['seconds'] for row in rows] == TIMES
    assert [row['raster'] for row in rows] == RASTER
    for row in rows:
        assert row['pixels'] == picture(row['seconds'], row['raster']), (label, row['seconds'], row['raster'])
        for observed in (False, True):
            trace = row['sample' if observed else 'render']
            draws, uploads, downloads = ((5 + row['raster'], int(row['raster'] and not observed), int(observed))
                                         if accelerated else (0, 0, 0))
            actual_draws = trace['draws'] if accelerated else trace.get('draws', 0)
            assert (trace['gpuNodes'], actual_draws, trace['uploads'], trace['downloads']) == (
                draws, draws, uploads, downloads), (label, row['seconds'], trace)
            assert (trace['uploadBytes'], trace['downloadBytes']) == (2048 * uploads, 2048 * downloads), trace
            assert trace['pluginCalls'] == 0, trace
    rgba = bytes(byte for row in rows for word in row['pixels'] for byte in
                 struct.pack('>I', ((word << 8) | (word >> 24)) & 0xffffffff))
    (output / (label + '.rgba')).write_bytes(rgba)
    (output / (label + '-trace.json')).write_text(json.dumps(rows, indent=2) + '\n')
    return rows[-1]['pixels']
