"""Write isolated Windows live benchmarks beside a private 1920x1200 fixture.png."""
import argparse
from pathlib import Path


def fixtures():
    """Keep the live and frozen chains identical up to the snapshot."""
    sobel = 'image.add_filter(new Filter("builtin:sobel"));'
    yield 'control', '', ''
    yield 'sobel', sobel, ''
    yield 'frozen', sobel + ' image = image.freeze(0);', ''
    yield 'animated', '''
const grade = new Filter("builtin:brightness");
image.add_filter(grade);''', 'grade.set_parameter(1, (i % 100) / 100);'
    yield 'stretch', '', '''
    const top = Math.round(27*i/299), bottom = Math.round(37*i/299);
    image.place({x:0, y:top, width:1920, height:1200-top-bottom, opacity:1}, "stretch");'''
    glow = '''
const glow = new VectorLayer(640, 400);'''
    motion = '''
    if (!i) {
        add_layer(glow);
        glow.start();
        glow.place({x:0, y:0, width:1920, height:1200, opacity:1}, "stretch");
    }
    glow.draw(g => {
        g.clear(0);
        g.color(0x40eafe80);
        g.fillRect(i, 100, 100, 100);
    });'''
    yield 'glow', glow, motion
    yield 'native-sobel', 'image.setNativeEffect("native:sobel");', ''
    yield 'native-glow', glow + '''
glow.setNativeEffect("native:glow", {radius: 4, color: 0x40eafe});''', motion


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scratch', type=Path)
    root = parser.parse_args().scratch
    if not (root/'fixture.png').is_file():
        parser.error('provide fixture.png in the scratch directory')
    for name, setup, draw in fixtures():
        with (root/(name+'.js')).open('x', encoding='utf-8') as out:
            out.write(f'''set_fps(30);
let image = new ImageLayer("fixture.png");
{setup}
add_layer(image);
image.start();
for (let i=0; i<300; ++i) {{
    {draw}
    run(0);
}}
''')
    if (root/'live.js').is_file():
        setup, marker, _ = (root/'live.js').read_text(encoding='utf-8').rpartition('if(live) {')
        if not marker or 'function drawAt(' not in setup:
            parser.error('expected the PrepareLive drawAt loop')
        with (root/'poses.js').open('x', encoding='utf-8') as out:
            out.write(setup + '''for (const t of [1.6, 3.3, 5.5, 7.6]) {
    for (let i=0; i<75; ++i) { drawAt(t); run(0); }
}
''')


if __name__ == '__main__':
    main()
