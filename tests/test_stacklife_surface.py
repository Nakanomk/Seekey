"""Nested-compositor visual check; run via contrib/niri/test-nested.sh only."""
import contextlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time
from io import BytesIO

from PIL import Image, ImageChops


scratch = Path(os.environ['XDG_RUNTIME_DIR']).parent
root = Path(__file__).resolve().parents[1]
# Do not connect a capture or an input test to an inherited desktop socket.
if not __debug__:
    raise RuntimeError('The isolated pixel test requires Python assertions enabled')
assert not Path('/dev/input').exists()
assert Path(os.environ['XDG_RUNTIME_DIR']).parent == Path(os.environ['TMPDIR'])
assert Path(os.environ['NIRI_SOCKET']).parent == Path(os.environ['XDG_RUNTIME_DIR'])
assert '/' not in os.environ['WAYLAND_DISPLAY']
assert (Path(os.environ['XDG_RUNTIME_DIR']) / os.environ['WAYLAND_DISPLAY']).is_socket()


def donor():
    import gi
    gi.require_version('Gtk', '4.0')
    from gi.repository import GLib, Gtk
    app = Gtk.Application(application_id='dev.seekey.test.OpticalDonor')

    def activate(app):
        area = Gtk.DrawingArea()

        def paint(area, cr, w, h):
            state = (scratch / 'scene').read_text().split()
            cr.set_source_rgb(0, 0, 0)
            cr.paint()
            if state[0] == 'step':
                cr.set_source_rgb(1, 1, 1)
                cr.rectangle(0, int(state[1]), w, h)
                cr.fill()
            elif state == ['protected', 'white']:
                cr.set_source_rgb(1, 1, 1)
                cr.paint()
            elif state[0] == 'swatches':
                for i in range(-h // 24 - 1, w // 24 + 2):
                    cr.set_source_rgb(*[(0.23, 0.32, 0.45), (0.56, 0.66, 0.76),
                                       (0.72, 0.59, 0.67), (0.84, 0.76, 0.63)][i % 4])
                    x = i * 24
                    cr.move_to(x, 0); cr.line_to(x + 24, 0)
                    cr.line_to(x + h + 24, h); cr.line_to(x + h, h); cr.close_path(); cr.fill()
            (scratch / 'drawn').write_text(' '.join(state))

        def repaint():
            protected = (scratch / 'scene').read_text().startswith('protected ')
            win.set_title('Blocked optical test donor' if protected else 'Private optical test donor')
            area.queue_draw()
            return GLib.SOURCE_CONTINUE

        area.set_draw_func(paint)
        win = Gtk.ApplicationWindow(application=app)
        win.set_title('Private optical test donor')
        win.set_child(area); win.fullscreen(); win.present()
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGUSR1, repaint)

    app.connect('activate', activate)
    app.run([])


def wait_for(get, timeout=4):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = get()
        if value: return value
        time.sleep(.025)
    raise RuntimeError('Private surface did not reach expected state')


@contextlib.contextmanager
def process(argv, **kwargs):
    child = subprocess.Popen(argv, **kwargs)
    try: yield child
    finally:
        child.terminate()
        child.wait(timeout=5)


def frame():
    return Image.open(BytesIO(subprocess.check_output(['grim', '-t', 'png', '-']))).convert('RGB')


def test(niri):
    sample = scratch / 'shape.ini'
    sample.write_text('[general]\nmax-items=1\nduration-ms=10000\n[style]\n'
                      'key-min-width=80\nkey-font-px=16\nkey-padding-x=0\nkey-padding-y=6\n'
                      'key-border-width=0\nshadow=none\nforeground=transparent\n')
    (scratch / 'scene').write_text('black')
    with process([sys.executable, __file__, 'donor']) as bg:
        wait_for(lambda: (scratch / 'drawn').exists())
        def black_frame():
            im = frame()
            return im if im.getpixel((im.width//2, im.height//2)) == (0, 0, 0) else None
        black = wait_for(black_frame)

        def scene(name):
            (scratch / 'scene').write_text(name)
            os.kill(bg.pid, signal.SIGUSR1)
            wait_for(lambda: (scratch / 'drawn').read_text() == name)
            time.sleep(.08)

        @contextlib.contextmanager
        def overlay(*opts):
            cmd = [str(root/'seekey'), '--preview-child', *opts]
            with (scratch/'client.log').open('w+') as log, process(cmd, stdout=log, stderr=log) as p:
                def mapped():
                    if p.poll() is not None: raise RuntimeError((scratch/'client.log').read_text())
                    return 'input region set' in (scratch/'client.log').read_text()
                wait_for(mapped); time.sleep(.15)
                try: yield
                except BaseException:
                    print((scratch/'client.log').read_text(), file=sys.stderr)
                    raise
            wait_for(lambda: not any(layer['namespace'] == 'seekey' for layer in json.loads(
                subprocess.check_output([niri, 'msg', '-j', 'layers']))))

        with overlay('--config', str(sample), '--no-liquid-glass'):
            flat = frame()
            bounds = ImageChops.difference(flat, black).convert('L').point(lambda p: 255 if p > 8 else 0).getbbox()
            assert bounds, 'plain reference surface is missing'
        x, y, right, bottom = bounds
        assert (right-x, bottom-y) == (80, 32), bounds
        fill = flat.getpixel((x+40, y+16))
        assert flat.getpixel((x+5,y+2)) == (0,0,0) and flat.getpixel((x+17,y+2)) == fill, 'capsule end'
        assert flat.getpixel((x+18,y)) == fill, 'flat top, not an ellipse'
        big = scratch / 'tall.ini'
        big.write_text(sample.read_text().replace('key-padding-y=6', 'key-padding-y=18'))
        with overlay('--config', str(big), '--no-liquid-glass'):
            tall = frame()
            top = bottom - 56
            assert tall.getpixel((x+6, top+4)) == (0,0,0) and tall.getpixel((x+21,top+4)) == fill
        big.write_text(sample.read_text() + 'key-radius=0\n')
        with overlay('--config', str(big), '--no-liquid-glass'):
            assert frame().getpixel((x+1,y+1)) == fill, 'explicit square radius ignored'

        # The desktop launcher uses --xdg. Test its default palette lookup, not
        # just string resolution: repaint the *same* mapped, non-optical surface.
        profile = Path(os.environ['XDG_CONFIG_HOME']) / 'seekey' / 'config.ini'
        palette = Path(os.environ['XDG_CACHE_HOME']) / 'matugen' / 'colors.json'
        profile.parent.mkdir(parents=True, exist_ok=True)
        palette.parent.mkdir(parents=True, exist_ok=True)
        profile.write_text(sample.read_text().replace('[general]', '[general]\ntheme=matugen')
                           + 'border-color=@matugen:outline\n')
        def swatch(value):
            return {'colors': {'primary_container': value, 'on_primary_container': '#ffffff',
                               'outline': '#334455'}}
        def shows(rgb):
            pixel = frame().getpixel((x+40,y+16))
            return max(abs(a-b) for a,b in zip(pixel,rgb)) <= 2
        palette.write_text(json.dumps(swatch('#c82040')))
        with overlay('--xdg', '--no-liquid-glass'):
            assert shows((188,30,60)), 'flat fill did not read the Matugen cache'
            # Replace the palette over its old inode as wallpaper tools do.
            staged = palette.with_suffix('.tmp')
            staged.write_text(json.dumps(swatch({'default': {'color':'#20c840'}})))
            staged.replace(palette)
            wait_for(lambda: shows((30,188,60)))
            palette.write_text('{"colors":')
            time.sleep(.15)
            assert shows((30,188,60)), 'incomplete write blanked a live palette'
            palette.write_text(json.dumps(swatch('#4020c8')))
            wait_for(lambda: shows((60,30,188)))
        with overlay('--xdg', '--no-liquid-glass', '--swap-accent-edge'):
            assert shows((51,68,85)), 'flat fill did not switch to the Matugen edge'
        print('Flat: automatic 80×32 and 80×56 capsules, square override; Matugen fill, live replace/write and swapped edge.', flush=True)
        with overlay('--xdg', '--liquid-glass'):
            before = frame().getpixel((x+40,y+16))
            assert before[2] > before[0], ('blue glass tint', before)
            palette.write_text(json.dumps(swatch('#c82040')))
            def red_tint():
                rgb = frame().getpixel((x+40,y+16))
                return rgb[0] > rgb[2] and rgb != before
            wait_for(red_tint)
        # On the same swapped gray fill, Nord's dark ink works on the flat
        # face but not after the dark optical wash. Measure actual glyphs.
        ink_sample = scratch / 'ink.ini'
        ink_sample.write_text(sample.read_text().replace('[general]', '[general]\ntheme=nord')
                              .replace('foreground=transparent', 'border-color=#888888'))
        def luminance(rgb):
            def linear(v):
                s = v / 255
                return s / 12.92 if s <= .04045 else ((s + .055) / 1.055) ** 2.4
            return sum(w * linear(v) for w, v in zip((.2126, .7152, .0722), rgb))
        for mode in ('--no-liquid-glass', '--liquid-glass'):
            with overlay('--config', str(ink_sample), '--swap-accent-edge', mode):
                im = frame()
                face = luminance(im.getpixel((x + 6, y + 16))) + .05
                glyphs = im.crop((x + 14, y + 7, right - 14, bottom - 7))
                readable = 0
                for count, pixel in glyphs.getcolors(glyphs.width * glyphs.height):
                    ink = luminance(pixel) + .05
                    if (ink / face if mode == '--liquid-glass' else face / ink) >= 4.5:
                        readable += count
                assert readable >= 12, (mode, 'insufficient glyph contrast', readable)
        print('Swapped text: dark glyphs on flat gray, light glyphs on washed glass (at least 4.5:1).', flush=True)
        with overlay('--config', str(sample), '--liquid-glass'):
            opaque = frame()
            center = opaque.getpixel((x+40,y+16))
            # Neutral StackLife wash = dark surfaceContainerHigh #1d1f26 x .36.
            assert max(abs(a-b) for a,b in zip(center,(10,11,14))) <= 2, (bounds, center)
            # Independent Miuix Dual rim oracle on black: light 37/255 vs 3/255.
            # SrcOver white rim over the measured neutral wash and shape clip.
            upper = opaque.getpixel((x+5,y+4))[0]
            lower = opaque.getpixel((x+5,y+27))[0]
            assert abs(upper-(37+(1-37/255)*center[0])) <= 4, (upper,center)
            assert abs(lower-(3+(1-3/255)*center[0])) <= 4, (lower,center)
            # The SAME mapped surface must react to changes in a separate real window:
            # (40.5,2.5) refracts to (40.5,7.16856). A plain 4dp Gaussian sampling
            # in place is near black here. The centre, well below the step, stays bright.
            scene('step '+str(y+6))
            stepped = frame()
            near = stepped.getpixel((x+40,y+2))[0]
            deep = stepped.getpixel((x+40,y+17))[0]
            assert near > 100 and deep > 162, (near,deep)
            assert stepped.getpixel((x-15,y+2)) == (0,0,0), 'effect escaped its receiver'
            print(f'80x32: wash={center}, rim={upper}/{lower}, live refracted step={near}, interior={deep}',flush=True)
        # Transparent black is a specified colour in Compose. Its Hue pass has
        # alpha zero but the second tint pass replaces alpha with .75.
        specified = scratch / 'transparent.ini'
        specified.write_text(sample.read_text() + 'background=transparent\n')
        with overlay('--config', str(specified), '--liquid-glass'):
            capped = frame().getpixel((x+40,y+17))[0]
            assert abs(capped - 51) <= 3, ('specified transparent black', capped)
        with overlay('--config', str(sample), '--liquid-glass'):
            scene('step 0')
            visible = frame()
            assert visible.getpixel((x-15,y)) == (255,255,255)
            scene('protected white')
            def redacted():
                im = frame()
                return im if im.getpixel((x-15,y)) != (255,255,255) else None
            hidden = wait_for(redacted)
            assert hidden.getpixel((x+40,y+16)) != visible.getpixel((x+40,y+16))
            scene('protected black')
            assert not ImageChops.difference(frame().crop(bounds), hidden.crop(bounds)).getbbox(), \
                'glass in a capture revealed the changing protected donor'
            print('Capture redaction: switching a protected window from white to black is invisible through glass.', flush=True)
        scene('black')
        settings = Path(os.environ['XDG_CONFIG_HOME']) / 'gtk-4.0' / 'settings.ini'
        settings.parent.mkdir(exist_ok=True)
        settings.write_text('[Settings]\ngtk-theme-name=HighContrast\n')
        with overlay('--config', str(sample), '--liquid-glass'):
            assert frame().getpixel((x+40,y+16)) == flat.getpixel((x+40,y+16)), 'high contrast must keep the flat surface'
        settings.unlink()
        scene('swatches')
        def picture(path, *opts):
            with overlay('--theme', 'default', '--show-mouse', *opts):
                im = frame()
                im.crop((max(0, im.width-390), max(0, im.height-73), im.width, im.height)).save(scratch/path)
        picture('material.png','--liquid-glass')
        picture('swapped.png','--liquid-glass','--swap-accent-edge')
        picture('flat.png','--no-liquid-glass')
        original = Image.open(scratch/'material.png')
        for other in ('swapped.png','flat.png'):
            assert ImageChops.difference(original, Image.open(scratch/other)).getbbox(), other


if __name__ == '__main__':
    if sys.argv[1:] == ['donor']: donor()
    else: test(sys.argv[1])
