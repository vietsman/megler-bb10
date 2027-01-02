#!/usr/bin/env python3
"""
The BlackBerry player's drawing on the graphics processor (app/bb10/gpu.c) tried on a PC (Linux, or WSL) by its own OpenGL ES, Mesa's: scenes of shapes, outlines, clips with
round corners within one another, layers and pictures, each drawn there and by the player's canvases in memory (smooth.c, which tools/test-smooth.py compares with Cairo).

    python3 tools/test-gpu.py [a folder to work in] [a folder with FreeType's headers]
"""
import ctypes as C, ctypes.util, math, os, random, subprocess, sys, time
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else '/tmp/megler-gpu')
FT = sys.argv[2] if len(sys.argv) > 2 else '/usr/include/freetype2'
os.makedirs(WORK, exist_ok=True)
so = os.path.join(WORK, 'gpu.so')
libdir = subprocess.run(['sh', '-c', 'ldconfig -p | grep "%s " | head -1 | sed "s/.*=> //"' % C.util.find_library('freetype')], stdout=subprocess.PIPE).stdout.decode().strip()
z = [os.path.join(ROOT, 'core/third_party/zlib', f) for f in ('adler32.c', 'crc32.c', 'deflate.c', 'inflate.c', 'inffast.c', 'inftrees.c', 'trees.c', 'zutil.c', 'compress.c', 'uncompr.c')]
r = subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-fPIC', '-shared', '-w', '-DPOSIX_MADV_DISCARD_NP=4', '-Dposix_madvise=t_discard', '-include', 'stddef.h', '-I' + FT] + ['-I' + os.path.join(ROOT, d) for d in ('tools/pc', 'app/bb10', 'core/include', 'core/src', 'core/third_party/zlib')] + ['-o', so] +
                   [os.path.join(ROOT, f) for f in ('tools/test-gpu.c', 'app/bb10/gpu.c', 'app/bb10/shaders.c', 'app/bb10/smooth.c', 'app/bb10/raster.c', 'core/tests/mg_gfx_standin.c')] + z +
                   [libdir, '-lEGL', '-lGLESv2', '-ldl', '-lm', '-lpthread'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
if r.returncode: sys.exit(r.stdout.decode()[-3500:])
os.environ.setdefault('LIBGL_ALWAYS_SOFTWARE', '1')
T = C.CDLL(so)
T.t_canvas.restype = C.c_void_p
T.t_said.restype = C.c_char_p
W, H = 200, 180
F, P, U = C.c_float, C.c_void_p, C.c_uint32
floats = lambda v: (F * max(1, len(v)))(*v)
R = random.Random(int(os.environ.get('SEED', '7')))


def rounded(l, t, r, b, q):
    o = (F * 48)()
    n = T.t_round_path(o, F(l), F(t), F(r), F(b), F(q))
    return list(o[:n])


class Canvas:
    def __init__(self, gpu):
        self.g = gpu
        self.px = np.zeros((H, W, 4), np.uint8)
        self.px[...] = (90, 60, 30, 255)
        self.c = P(T.t_canvas(gpu, self.px.ctypes.data_as(P), W, H))
        if not self.c.value: sys.exit('the canvas did not go to the graphics processor:\n' + T.t_said().decode())
        self.m([1, 0, 0, 0, 1, 0])
    def m(self, m): T.t_matrix(self.g, self.c, floats(m))
    def save(self): T.t_save(self.g, self.c)
    def layer(self, alpha, blend=3): T.t_layer(self.g, self.c, alpha, blend)
    def cliprect(self, l, t, r, b): T.t_clip_rect(self.g, self.c, F(l), F(t), F(r), F(b))
    def soft(self, l, t, r, b, q, color, style, width, blend): T.t_round(self.g, self.c, F(l), F(t), F(r), F(b), F(q), U(color), style, F(width), blend, 0)
    def softpath(self, path, color, style, width, blend): T.t_path_blend(self.g, self.c, floats(path), len(path), 0, U(color), style, F(width), blend)
    def blur(self, bounds, alpha, rx, ry, clamp): T.t_layer_blur(self.g, self.c, floats(bounds), alpha, F(rx), F(ry), clamp)
    def restore(self): T.t_restore(self.g, self.c)
    def clip(self, path, op=1): T.t_clip(self.g, self.c, floats(path), len(path), 0, op)
    def color(self, color): T.t_color(self.g, self.c, U(color), 3)
    def path(self, path, fill, color, style, width, cap, join): T.t_path(self.g, self.c, floats(path), len(path), fill, U(color), style, F(width), cap, join)
    def round(self, l, t, r, b, q, color, style, width, gradient): T.t_round(self.g, self.c, F(l), F(t), F(r), F(b), F(q), U(color), style, F(width), 3, gradient)
    def pattern(self, l, t, r, b, q, path, i, tile, m, color, filt):
        im = PICTURES[i]
        T.t_pattern(self.g, self.c, F(l), F(t), F(r), F(b), F(q), path, im.ctypes.data_as(ctypes.c_void_p), im.shape[1], im.shape[0], i + 1, tile, (F * 6)(*m) if m else None, U(color), int(filt))
    def rect(self, l, t, r, b, color, blend, gradient): T.t_round(self.g, self.c, F(l), F(t), F(r), F(b), F(0), U(color), 0, F(0), blend, gradient)
    def bitmap(self, im, id, src, dst, color, filt): T.t_bitmap(self.g, self.c, im.ctypes.data_as(P), im.shape[1], im.shape[0], id, floats(src), floats(dst), U(color), filt)
    def end(self): T.t_end(self.g, self.c); return self.px


def picture(w, h, clear):
    y, x = np.mgrid[0:h, 0:w]
    c = np.stack([(x * 5 + y * 3) % 256, (x * 2 + y * 4) % 256, (x + y) * 3 % 256], 2)
    a = np.where((x - w / 2) ** 2 + (y - h / 2) ** 2 < (min(w, h) / 2) ** 2, 255, 90)[..., None] if clear else np.full((h, w, 1), 255)
    return np.ascontiguousarray(np.concatenate([(c * a + 127) // 255, a], 2).astype(np.uint8))


PICTURES = [picture(40, 30, False), picture(64, 64, True), picture(17, 23, True)]


def figure(closed=True):
    p = [0, R.uniform(10, 190), R.uniform(10, 170)]
    for _ in range(R.randint(2, 5)):
        v = R.choice((1, 3))
        p += [v] + [R.uniform(5, 175) for _ in range(2 if v == 1 else 6)]
    return p + ([4] if closed else [])


def icon(x, y, s):
    """A house with a door and a ring round it, as icons are."""
    return [0, x, y - s, 1, x + s, y, 1, x + s * .7, y, 1, x + s * .7, y + s * .8, 1, x + s * .2, y + s * .8, 1, x + s * .2, y + s * .3, 1, x - s * .2, y + s * .3, 1, x - s * .2, y + s * .8,
            1, x - s * .7, y + s * .8, 1, x - s * .7, y, 1, x - s, y, 4]


def box():
    l, t = R.randint(5, 90), R.randint(5, 80)
    return l, t, l + R.randint(20, 100), t + R.randint(20, 90)


def matrix(turned):
    k = R.randrange(5 if turned else 4)
    if k < 2: return [1, 0, 0, 0, 1, 0]
    if k == 2: return [1, 0, R.uniform(-9, 9), 0, 1, R.uniform(-9, 9)]
    if k == 3: s = R.uniform(.6, 1.3); return [s, 0, R.uniform(-5, 20), 0, s, R.uniform(-5, 20)]
    a = R.uniform(-.6, .6)
    return [math.cos(a), -math.sin(a), 100 - 100 * math.cos(a) + 90 * math.sin(a), math.sin(a), math.cos(a), 90 - 100 * math.sin(a) - 90 * math.cos(a)]


def scene(kind):
    """What a scene is made of: 0 shapes, 1 with clips that have round corners, 2 with layers too, 3 with clips by any path."""
    ops, depth = [], 0
    for _ in range(R.randint(5, 18)):
        k = R.randrange(12)
        color = R.choice((255, 255, 150, 70)) << 24 | R.randrange(1 << 24)
        if k == 0: ops.append(('path', figure(), R.randrange(2), color, 0, 0, 0, 0))
        elif k == 1: ops.append(('path', icon(R.uniform(30, 170), R.uniform(30, 150), R.uniform(8, 25)), 0, color, 0, 0, 0, 0))
        elif k == 2: ops.append(('path', figure(R.random() < .5), 0, color, 1, R.choice((1.5, 3, 8)), R.randrange(3), R.choice((1, 2))))
        elif k == 3: ops.append(('round', *box(), R.choice((3, 8, 16, -1)), color, 0, 0, 0))
        elif k in (4, 5):
            l, t, r, b = box()
            q = R.choice((2, 8, 16, -1))
            if q < 0: r = l + (b - t)
            ops.append(('round', l, t, r, b, q, color, 1, R.choice((1, 2, 5)), 0))
        elif k == 6: ops.append(('round', *box(), R.choice((8, 0)), color | 0xFF000000, 0, 0, 1))
        elif k == 7: ops.append(('m', matrix(kind != 1 or R.random() < .2)))
        elif k == 8 and kind:
            l, t, r, b = box()
            ops.append(('clip', rounded(l, t, r + 40, b + 40, R.choice((0, 6, 14, 30)))) if kind < 3 or R.random() < .5 else ('clip', figure(), R.choice((1, 1, 0))))
        elif k == 9 and depth < 5: ops.append(('layer', R.choice((255, 140))) if kind == 2 and R.random() < .5 else ('save',)); depth += 1
        elif k == 10 and depth: ops.append(('restore',)); ops.append(('m', matrix(False))); depth -= 1
        else:
            i = R.randrange(3)
            im = PICTURES[i]
            l, t, r, b = box()
            ops.append(('bitmap', im, i + 1, [0, 0, im.shape[1], im.shape[0]], [l, t, r, b], R.choice((255, 255, 120)) << 24, R.random() < .2))
    return ops + [('restore',)] * depth


T.t_init()
bad, shown = 0, 0
for kind, name, count, most, mean in ((0, 'shapes, outlines and pictures', 160, 40, 1.6), (1, 'clips with round corners', 200, 40, 1.6), (2, 'and layers', 160, 40, 1.8), (3, 'and clips by any path', 100, 150, 2)):
    worst, wrong = [], 0
    for n in range(count):
        ops, out = scene(kind), []
        if n % 9 == 4: T.player_gpu_trim()     # as where the phone is short of memory: what was not drawn lately is put there again
        for gpu in (0, 1):
            c = Canvas(gpu)
            for op in ops: getattr(c, op[0])(*op[1:])
            out.append(c.end())
        d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
        far = int((d > 90).sum())
        worst.append((far, round(float(d.mean()), 2), n))
        # (A line's edges under a turn are further from the same in the two; and a scene's many edges lie on one another.)
        if far > most + 12 * len(ops) or d.mean() > mean:
            wrong += 1
            if shown < 6:
                shown += 1
                print('  DIFFERS: %s, scene %d: %s: %d pixels far off, %.2f on the average' % (name, n, ' '.join(o[0] for o in ops), far, d.mean()))
                try:
                    from PIL import Image
                    Image.fromarray(np.concatenate([out[0][..., [2, 1, 0]], out[1][..., [2, 1, 0]], np.repeat(np.minimum(d * 2, 255)[..., None], 3, 2).astype(np.uint8)], axis=1)).resize((W * 6, H * 2), 0).save(os.path.join(WORK, 'gpu%d.png' % shown))
                except ImportError: pass
    worst.sort(reverse=True)
    print('%s: %d scenes, %d differ; the worst (pixels far off, the average, which): %s; the average of all %.2f of 255' % (name, count, wrong, worst[:3], sum(w[1] for w in worst) / count))
    bad += wrong


# Shapes filled with a picture: the whole canvas in a small one repeated, faces made round, by each tile, under matrices of the picture's and of the canvas's, through clips, in layers, tinted.
worst = []
for n in range(int(os.environ.get('PATTERNS', '260'))):
    ops = [o for o in scene(0) if o[0] != 'm'][:3]
    if n % 6 == 1: ops.append(('clip', rounded(20, 20, 180, 160, 30)))
    if n % 6 == 2: ops.append(('clip', figure()))
    if n % 6 == 3: ops.append(('m', [1.25, 0, 3, 0, 1.25, 5]))
    if n % 6 == 4: ops.append(('m', matrix(True)))
    if n % 6 == 5: ops.append(('layer', R.choice((255, 160))))
    for _ in range(3):
        i, tile, s = R.randrange(3), R.randrange(3), R.choice((1, 1, R.uniform(.5, 3)))
        l, t, r, b = box()
        q = R.choice((0, 0, 9, 20, -1, -1))
        if q < 0: r = l + (b - t)
        whole = R.random() < .3
        m = R.choice((None, [s, 0, l, 0, s, t], [s, 0, R.uniform(-90, 90), 0, s, R.uniform(-90, 90)], [s * .8, -s * .6, l, s * .6, s * .8, t]))
        ops.append(('pattern', *((-1e6, -1e6, 1e6, 1e6, 0, 0) if whole and n % 6 != 4 else (0, 0, W, H, 0, 0) if whole else (l, t, r, b, q, q != 0 and R.random() < .4)), i, tile, m,
                    R.choice((255, 255, 120)) << 24, R.random() < .2))
    if n % 6 == 5: ops.append(('restore',))
    if n % 4 == 1:
        # (A picture with its shadow, again and again, moved by whole pixels, as a list's icons are.)
        i = R.randrange(3)
        im, at = PICTURES[i], [R.uniform(5, 40), R.uniform(5, 40)]
        for k in range(5): ops += [('m', [1, 0, k * 23, 0, 1, k * 11]), ('bitmap', im, i + 1, [0, 0, im.shape[1], im.shape[0]], [at[0], at[1], at[0] + im.shape[1], at[1] + im.shape[0]], 255 << 24, 2)]
    out = []
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int((d > 60).sum()), round(float(d.mean()), 2), n % 6, n))
    if os.environ.get('PATTERN_SHOW') and str(n) in os.environ['PATTERN_SHOW'].split(','):
        from PIL import Image
        Image.fromarray(np.concatenate([out[0][..., [2, 1, 0]], out[1][..., [2, 1, 0]], np.repeat(np.minimum(d * 2, 255)[..., None], 3, 2).astype(np.uint8)], axis=1)).resize((W * 6, H * 2), 0).save(os.path.join(WORK, 'pattern-%d.png' % n))
worst.sort(reverse=True)
wrong = sum(w[0] > 500 or w[1] > 2.2 for w in worst)
bad += wrong
print('shapes filled with a picture: %d scenes, %d differ; the worst (pixels far off, the average, through what, which): %s; the average of all %.2f of 255' % (len(worst), wrong, worst[:8], sum(w[1] for w in worst) / len(worst)))

# Rectangles by each blend mode, of a colour and of a gradient, on the picture and in a layer, through clips: a list's edge that fades is one (a gradient by DST_OUT).
worst = []
for n in range(int(os.environ.get('BLENDS', '228'))):
    blend = n % 19
    ops = [o for o in scene(0) if o[0] != 'm'][:5]
    if n % 2: ops.insert(0, ('layer', R.choice((255, 160))))
    if n % 5 == 1: ops.append(('clip', rounded(20, 20, 180, 160, 30)))
    if n % 5 == 2: ops.append(('clip', figure()))
    if n % 5 == 3: ops.append(('m', [1.25, 0, 3, 0, .8, 5]))
    ops += [('rect', *box(), R.choice((0xFF000000, 0x90000000, 0xFF000000)) | R.randrange(1 << 24), blend, R.randrange(2)) for _ in range(2)]
    if n % 2: ops.append(('restore',))
    out = []
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int((d > 60).sum()), round(float(d.mean()), 2), blend, n))
    if os.environ.get('BLEND_SHOW') and str(n) in os.environ['BLEND_SHOW'].split(','):
        from PIL import Image
        Image.fromarray(np.concatenate([out[0][..., [2, 1, 0]], out[1][..., [2, 1, 0]], np.repeat(np.minimum(d * 2, 255)[..., None], 3, 2).astype(np.uint8)], axis=1)).resize((W * 6, H * 2)).save(os.path.join(WORK, 'blend-%d.png' % n))
worst.sort(reverse=True)
# (An edge between two pixels is smooth in memory and on one of the two here, as every rectangle's is; and so is a path's as a clip. Two rectangles have up to 760 pixels of it.)
wrong = sum(w[0] > 700 or w[1] > 1.7 for w in worst)
bad += wrong
print('rectangles by each blend mode: %d scenes, %d differ; the worst (pixels far off, the average, the mode, which): %s; the average of all %.2f of 255' % (len(worst), wrong, worst[:6], sum(w[1] for w in worst) / len(worst)))

# Round shapes and paths by each blend mode, smooth at their edges: a hole with round corners, a layer cut to a circle.
state = R.getstate()
R.seed(int(os.environ.get('SEED', '7')) + 1)
worst = []
for n in range(int(os.environ.get('SOFT', '190'))):
    blend = n % 19
    ops = [('layer', R.choice((255, 160)))] if n % 2 else []
    ops += [o for o in scene(0) if o[0] != 'm'][:4]
    if n % 5 == 1: ops.append(('clip', rounded(20, 20, 180, 160, 30)))
    if n % 5 == 2: ops.append(('clip', figure()))
    if n % 5 == 3: ops.append(('m', matrix(True)))
    for _ in range(2):
        color, style = R.choice((0xFF000000, 0x90000000, 0)) | R.randrange(1 << 24), R.randrange(2)
        ops.append(('soft', *box(), R.choice((6, 14, -1)), color, style, 5, blend) if R.random() < .6 else ('softpath', icon(R.uniform(50, 150), R.uniform(50, 130), R.uniform(12, 30)), color, style, 4, blend))
    if n % 2: ops.append(('restore',))
    out = []
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int((d > 90).sum()), round(float(d.mean()), 2), blend, n))
worst.sort(reverse=True)
wrong = sum(w[0] > 150 or w[1] > 1.8 for w in worst)
bad += wrong
print('round shapes and paths by each blend mode: %d scenes, %d differ; the worst (pixels far off, the average, the mode, which): %s; the average of all %.2f of 255' % (len(worst), wrong, worst[:6], sum(w[1] for w in worst) / len(worst)))

# Many layers, one after another and within one another, each a part of the canvas or all of it, put on by several blend modes and through clips of any kind: each is drawn into a texture of
# its own size before the picture is (gpu.c, rec_run).
worst = []
for n in range(int(os.environ.get('LAYERS', '150'))):
    ops, depth = [], 0
    for _ in range(R.randint(6, 40)):
        k = R.randrange(9)
        color = R.choice((255, 200, 90)) << 24 | R.randrange(1 << 24)
        if k < 3 and depth < 7:
            ops.append(('save',)); depth += 1
            if R.random() < .7: ops.append(('cliprect', *box()))
            if R.random() < .3: ops.append(('clip', R.choice((figure(), rounded(*box(), 9))), R.choice((1, 1, 0))))
            ops.append(('layer', R.choice((255, 140)), R.choice((3, 3, 3, 1, 5, 6, 8, 10)))); depth += 1
        elif k < 6 and depth: ops.append(('restore',)); depth -= 1
        elif k == 6: ops.append(('softpath', figure(), color, 0, 1, 3))
        elif k == 7: ops.append(('clip', figure(), R.choice((1, 0)))) if depth else None
        else: ops.append(('soft', *box(), R.choice((0, 8, -1)), color, 0, 1, R.choice((3, 3, 0, 8))))
    ops = [o for o in ops if o] + [('restore',)] * depth
    out = []
    if n % 9 == 4: T.player_gpu_trim()
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int((d > 90).sum()), round(float(d.mean()), 2), len(ops), n))
worst.sort(reverse=True)
wrong = sum(w[0] > 150 + 12 * w[2] or w[1] > 2.5 for w in worst)
bad += wrong
print('many layers: %d scenes, %d differ; the worst (pixels far off, the average, steps, which): %s; the average of all %.2f of 255' % (len(worst), wrong, worst[:6], sum(w[1] for w in worst) / len(worst)))
R.setstate(state)

# An app's own programs (RuntimeShader's) by the graphics processor: asked for, made between two frames, and drawn as the core works them out; through matrices, clips and in layers.
state = R.getstate()
R.seed(int(os.environ.get('SEED', '7')) + 2)
c = Canvas(1)
first = T.t_program(1, c.c, F(0), F(0), F(W), F(H), F(90), F(80), F(50), U(0xFF000000), None)
T.t_show(c.c, 0, 0, W, H)
c.end()
worst = []
for n in range(60):
    ops = [o for o in scene(0) if o[0] != 'm'][:4]
    if n % 2: ops.insert(0, ('layer', R.choice((255, 160))))
    if n % 5 == 1: ops.append(('clip', rounded(20, 20, 180, 160, 30)))
    if n % 5 == 2: ops.append(('clip', figure()))
    if n % 5 == 3: ops.append(('m', matrix(True)))
    if n % 5 == 4: ops.append(('m', [1.25, 0, 3, 0, .8, 5]))
    ops += [('program', 0, 0, W, H, R.uniform(40, 160), R.uniform(40, 140), R.uniform(10, 70), R.choice((0xFF000000, 0x90000000)), R.choice((None, [1, 0, 12, 0, 1, -7], [1.5, 0, 0, 0, 1.5, 0]))) for _ in range(2)]
    if n % 2: ops.append(('restore',))
    out, drawn_ = [], 1
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops:
            if op[0] == 'program': drawn_ &= T.t_program(gpu, c.c, *[F(v) for v in op[1:8]], U(op[8]), floats(op[9]) if op[9] else None)
            else: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int((d > 60).sum()) if drawn_ else 99999, round(float(d.mean()), 2), n))
worst.sort(reverse=True)
wrong = sum(w[0] > 150 or w[1] > 1.8 for w in worst) + (first != 0) + (T.t_rings() != 0)
bad += wrong
print("programs of an app's own: %d scenes, %d differ; the worst (pixels far off, the average, which): %s; the average of all %.2f of 255; the first asking %d, shaders left %d" % (len(worst), wrong, worst[:5], sum(w[1] for w in worst) / len(worst), first, T.t_rings()))
R.setstate(state)

# Blurred layers, by the exact Gaussian of the canvas in memory: any radius, bounds within the canvas and all of it, edges clamped and not, one within another, under a matrix that scales.
worst = []
for n in range(int(os.environ.get('BLURS', '160'))):
    radius, clamp = R.choice((1, 2, 3, 4, 6, 8, 12, 16, 20, 25, 40, 70, 150)), R.randrange(2)
    bounds = R.choice((box(), box(), (0, 0, W, H), (21, 13, 170, 151)))
    ops = [o for o in scene(0) if o[0] != 'm'][:6]
    if n % 3 == 0: ops.insert(0, ('color', R.choice((0xFFE02020, 0xFFFFFFFF, 0x8020A0E0))))
    ops = [('blur', bounds, R.choice((255, 255, 130)), radius, radius, clamp)] + ops + [('restore',)]
    if n % 8 == 5: ops = [('m', matrix(False))] + ops
    if n % 8 == 6: ops = [('blur', (5, 5, 190, 170), 255, 5, 5, 1)] + ops + [('path', figure(), 0, 0xFF20C040, 0, 0, 0, 0), ('restore',)]
    if n % 8 == 7: ops = [('clip', rounded(20, 20, 180, 160, 30))] + ops
    if n % 9 == 4: T.player_gpu_trim()
    out = []
    for gpu in (0, 1):
        c = Canvas(gpu)
        for op in ops: getattr(c, op[0])(*op[1:])
        out.append(c.end())
    d = np.abs(out[0].astype(int) - out[1].astype(int)).max(axis=2)
    worst.append((int(np.percentile(d, 99.5)), int(d.max()), round(float(d.mean()), 2), radius, clamp, n))
    if os.environ.get('BLUR_SHOW') and worst[-1][0] > 12:
        from PIL import Image
        Image.fromarray(np.concatenate([out[0][..., [2, 1, 0]], out[1][..., [2, 1, 0]], np.repeat(np.minimum(d * 8, 255)[..., None], 3, 2).astype(np.uint8)], axis=1)).resize((W * 6, H * 2)).save(os.path.join(WORK, 'blur-%d.png' % n))
worst.sort(reverse=True)
# (Under a matrix that scales, a rectangle's edge can be a pixel away in the two before it is blurred.)
wrong = sum(w[0] > 24 or w[2] > 1.5 for w in worst)
bad += wrong
print('blurred layers: %d, %d differ; the worst (99.5 of 100 pixels within, the furthest, the average; radius, clamped, which): %s; the average of all %.2f of 255' % (len(worst), wrong, worst[:6], sum(w[2] for w in worst) / len(worst)))
for r in sorted({w[3] for w in worst}):
    if os.environ.get('BLUR_SHOW'): print('  radius %d: %s' % (r, [w[:3] for w in worst if w[3] == r][:3]))

# A part of such a layer drawn by itself, through a clip of any kind, is the whole's part: what lies beyond the clip is carried in by the blur (megler.h, save_layer_blur).
worst = []
for n in range(int(os.environ.get('PARTS', '120'))):
    radius, clamp = R.choice((1, 2, 4, 7, 12, 20, 33, 60)), R.randrange(2)
    ops = [o for o in scene(3 if n % 5 == 2 else 0) if o[0] != 'm'][:7]
    ops = [('blur', R.choice((box(), (0, 0, W, H), (21, 13, 170, 151))), R.choice((255, 140)), radius, radius, clamp)] + ops + [('restore',)] * (1 + sum(o[0] in ('save', 'layer') for o in ops) - sum(o[0] == 'restore' for o in ops))
    if n % 7 == 3: ops = [('m', matrix(True))] + ops
    l, t, r, b = box()
    clip = ('clip', ([0, l, t, 1, r, t, 1, r, b, 1, l, b, 4], rounded(l, t, r, b, 9), figure())[n % 3])
    one = []
    for gpu in (0, 1):
        for part in (0, 1):
            c = Canvas(gpu)
            for op in ([clip] if part else []) + ops: getattr(c, op[0])(*op[1:])
            one.append(c.end())
    # (Well within the clip: its edge is smooth in memory, and here where it is round.)
    seen = np.ones((H, W), bool)
    for gpu in (0, 1):
        c = Canvas(gpu)
        c.color(0xFF000000), c.clip(*clip[1:]), c.color(0xFFFFFFFF)
        seen &= c.end()[..., 0] == 255
    for gpu in (0, 1):
        d = np.abs(one[2 * gpu].astype(int) - one[2 * gpu + 1].astype(int)).max(axis=2)[seen]
        if len(d): worst.append((int(d.max()), round(float(d.mean()), 3), 'by the GPU' if gpu else 'in memory', radius, clamp, n))
worst.sort(reverse=True)
wrong = sum(w[0] > 4 for w in worst)
bad += wrong
print('parts of blurred layers: %d, %d differ from the whole; the worst (the furthest, the average, where, radius, clamped, which): %s' % (len(worst), wrong, worst[:6]))

# An app out of sight gives its pictures back (gpu.c, hidden_give): what is drawn in the window afterwards, all of it, is what it would have been.
wrong = 0
for n in range(int(os.environ.get('GIVEN', '60'))):
    before, after = [scene(R.choice((0, 1, 2))) for _ in range(2)]
    whole = [('m', [1, 0, 0, 0, 1, 0]), ('color', 0xFF406080), ('save',)] + after + [('restore',)] * (1 + sum(o[0] in ('save', 'layer', 'blur') for o in after) - sum(o[0] == 'restore' for o in after))
    first = [('save',)] + before + [('restore',)] * (1 + sum(o[0] in ('save', 'layer', 'blur') for o in before) - sum(o[0] == 'restore' for o in before))
    got = []
    for given in (0, 1, 2):
        c = Canvas(1)
        for op in (first if given else []): getattr(c, op[0])(*op[1:])
        for _ in range(given): T.t_give()
        for op in whole: getattr(c, op[0])(*op[1:])
        got.append(c.end().copy())
    if not np.array_equal(got[0], got[1]) or not np.array_equal(got[0], got[2]): wrong += 1
bad += wrong
print('windows drawn again after their pictures were given back: %d, %d differ' % (n + 1, wrong))

# OpenGL views (gpu.c, w_gl_window): each surface an app draws on is a window of Screen's, where the views have it, seen from its first frame on; the views let it be seen there and nowhere else.
T.t_gl_window.restype = T.t_views_window.restype = P
ABOVE, TRANSLUCENT, OVERLAY = 1, 2, 4
told = lambda w: tuple(T.t_window(P(w), k, i) for k, i in ((0, 0), (1, 0), (1, 1), (2, 0), (2, 1), (3, 0), (4, 0)))
views = int(T.t_window(P(T.t_views_window()), 3, 0))
T.t_memory.restype = C.c_int

def gl(what, ok, more=''):
    global bad
    if not ok: print('  WRONG OpenGL views: %s %s' % (what, more)); bad += 1
def shown_as():
    px = np.zeros((H, W, 4), np.uint8)
    T.t_shown(px.ctypes.data_as(P), W, H)
    return px[::-1]
c = Canvas(1)
first = T.t_gl_window(0, 160, 120, 8, 8)
gl('a window is given', bool(first))
gl('of the size asked for, with alpha, not seen yet', (T.t_window(P(first), 5, 0), T.t_window(P(first), 5, 1), T.t_window(P(first), 6, 0), T.t_window(P(first), 0, 0)) == (160, 120, 1, 0))
T.t_gl_place(0, 10, 20, 80, 60, 0)
c.color(0xFF908070), c.rect(10, 20, 90, 80, 0, 1, 0), c.rect(120, 100, 150, 130, 0, 1, 0), T.t_show(c.c, 0, 0, 0, 0)
gl('placed before it has a frame it is not seen', T.t_window(P(first), 0, 0) == 0)
T.t_gl_shown(0, P(first))
gl('seen with its first frame, where the view is, under the views', told(first)[:5] == (1, 10, 20, 80, 60) and told(first)[5] < views and not told(first)[6], told(first))
px = shown_as()
gl('the views let it be seen there', not px[20:80, 10:90, 3].any(), int(px[20:80, 10:90, 3].max()))
px[20:80, 10:90, 3] = 255
gl('and nowhere else', (px[..., 3] == 255).all())
T.t_gl_place(0, 30, 40, 100, 50, 0)
gl('moved with the views, not before them', told(first)[1:5] == (10, 20, 80, 60))
T.t_show(c.c, 0, 0, 0, 0)
gl('moved', told(first)[:5] == (1, 30, 40, 100, 50), told(first))
second = T.t_gl_window(0, 100, 50, 5, 0)
gl('a frame in memory OpenGL ES draws on and the processor reads', T.t_memory(100, 50, 8) == 512)
gl('another of the layer waits for its frame, of 16 bits', told(first)[0] == 1 and told(second)[0] == 0 and T.t_window(P(second), 6, 0) == 0)
T.t_gl_shown(0, P(second))
gl('and takes the first one\'s place', told(first)[0] == 0 and told(second)[:5] == (1, 30, 40, 100, 50), (told(first), told(second)))
T.t_gl_gone(P(first))
gl('one given up is hidden, and there for a moment more', told(first)[0] == 0 and T.t_window_there(P(first)) == 1)
over = T.t_gl_window(1, 40, 40, 8, 8)
T.t_gl_place(1, 0, 0, 40, 40, ABOVE | TRANSLUCENT), T.t_gl_shown(1, P(over)), T.t_show(c.c, 0, 0, 0, 0)
gl('one over the views is over them, and seen through', told(over)[0] == 1 and told(over)[5] > views and told(over)[6], told(over))
gl('and the views are whole under it', (shown_as()[:40, :30, 3] == 255).all())
media = T.t_gl_window(2, 40, 40, 8, 0)
T.t_gl_place(2, 30, 40, 40, 40, OVERLAY), T.t_gl_shown(2, P(media)), T.t_show(c.c, 0, 0, 0, 0)
gl('a media overlay lies between the others and the views', told(second)[5] < told(media)[5] < views, (told(second), told(media), views))
T.t_gl_place(0, 0, 0, 0, 0, 0)
gl('a layer that shows nothing any more is hidden at once', told(second)[0] == 0)
T.t_gl_place(0, 10, 20, 80, 60, 0), T.t_gl_shown(0, P(second)), T.t_show(c.c, 0, 0, 0, 0)
gl('and seen again', told(second)[:5] == (1, 10, 20, 80, 60), told(second))
time.sleep(2.1)
T.t_show(c.c, 0, 0, 0, 0)
gl('the one given up is gone two seconds later', T.t_window_there(P(first)) == 0 and T.t_window_there(P(second)) == 1)
for k, w in ((0, second), (1, over), (2, media)): T.t_gl_place(k, 0, 0, 0, 0, 0), T.t_gl_gone(P(w))
T.t_show(c.c, 0, 0, 0, 0)
gl('and the views are whole again', (shown_as()[..., 3] == 255).all())
c.end()
print('OpenGL views in windows of their own: tried')

# A page in a window of its own under the views' (gpu.c, page_let_through): what is seen, the views' picture over the page's, is what the page drawn among them would look like -- faded, cut by
# clips of any shape, with other views over it.
class PageCanvas(Canvas):
    def page(self, l, t, r, b, color, alpha): T.t_page(self.c, F(l), F(t), F(r), F(b), alpha)
class PageDrawn(Canvas):
    n = 1000
    def page(self, l, t, r, b, color, alpha):
        im = np.zeros((16, 16, 4), np.uint8)
        im[...] = [color & 255, color >> 8 & 255, color >> 16 & 255, 255]
        PageDrawn.n += 1             # (a picture is known by its number)
        self.bitmap(im, PageDrawn.n, (0, 0, 16, 16), (l, t, r, b), alpha << 24, 0)
wrong, worst = 0, []
c = Canvas(1)
if not T.t_page_drawn(128, 128): print('  WRONG no window for a page'); bad += 1
c.end()
for n in range(int(os.environ.get('PAGES', '120'))):
    l, t, r, b = box()
    color, alpha = R.randrange(1 << 24), R.choice((255, 255, 255, 180, 60))
    # (An edge that comes to lie in the middle of a pixel is on either side of it: a line of them, scene 69 with these numbers.)
    if n % 4 == 1: l, t, r, b = (v + (v % 4 == 2) for v in (l, t, r, b))
    behind, over = [o for o in scene(0) if o[0] != 'm'][:5], [o for o in scene(0) if o[0] != 'm'][:4]
    clip = R.choice((None, rounded(*box(), 12), figure(), [0, l + 7, t + 5, 1, r - 9, t + 5, 1, r - 9, b - 11, 1, l + 7, b - 11, 4]))
    ops = [('color', 0xFF908070)] + behind + [('restore',)] * max(0, sum(o[0] in ('save', 'layer', 'blur') for o in behind) - sum(o[0] == 'restore' for o in behind)) + [('save',)]
    if clip: ops.append(('clip', clip))
    if n % 4 == 1: ops.append(('m', [1.25, 0, -11, 0, 1.25, 4]))
    ops += [('page', l, t, r, b, color, alpha), ('restore',), ('m', [1, 0, 0, 0, 1, 0])] + over
    ops += [('restore',)] * max(0, sum(o[0] in ('save', 'layer', 'blur') for o in over) - sum(o[0] == 'restore' for o in over))
    ref = PageDrawn(1)
    for op in ops: getattr(ref, op[0])(*op[1:])
    ref = ref.end().astype(int)
    seen = PageCanvas(1)
    for op in ops: getattr(seen, op[0])(*op[1:])
    seen = seen.end().astype(int)
    under = np.array([color & 255, color >> 8 & 255, color >> 16 & 255])
    seen = seen[..., :3] + (under * (255 - seen[..., 3:4]) + 127) // 255
    d = np.abs(ref[..., :3] - seen).max(axis=2)
    far = int((d > 6).sum())
    worst.append((far, round(float(d.mean()), 2), n))
    wrong += far > 150
worst.sort(reverse=True)
if T.t_redraws(): print('  WRONG a page asked to be drawn again where a window does'); bad += 1
bad += wrong
print('pages under the views: %d, %d differ from the page drawn among them; the worst (pixels far off, the average, which): %s' % (n + 1, wrong, worst[:4]))
# Turned, a window is no place for it: the app is asked to draw it again, and it gets no window until it has been drawn upright some times.
c = PageCanvas(1)
c.m([0.9, -0.3, 40, 0.3, 0.9, 0]), c.page(20, 20, 90, 90, 0x808080, 255)
if T.t_redraws() != 1 or T.t_page_drawn(128, 128): print('  WRONG a turned page: asked again %d times' % T.t_redraws()); bad += 1
c.end(), T.t_page_gone()

# Two pages: a window each where they lie apart; where one lies over the other the later drawn is asked for again and is a picture among the views, whose order is then what is seen.
def two(ops, windows):
    c = PageCanvas(1)
    for op in ops:
        if op[0] == 'page': T.t_page_use(op[7])
        getattr(c, op[0])(*(op[1:7] if op[0] == 'page' else op[1:]))
    out = c.end().astype(int)
    under = np.zeros(out.shape[:2] + (3,), int)
    for op in ops:
        if op[0] == 'page' and op[7] in windows: under[op[2]:op[4], op[1]:op[3]] = [op[5] & 255, op[5] >> 8 & 255, op[5] >> 16 & 255]
    return out[..., :3] + (under * (255 - out[..., 3:4]) + 127) // 255
wrong, over_each_other, asked = 0, 0, T.t_redraws()
for n in range(int(os.environ.get('PAGES', '120')) // 2):
    boxes = [[int(v) for v in box()] for _ in range(2)]
    colors = [R.randrange(1 << 24) for _ in range(2)]
    a, b = boxes
    meet = a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]
    over_each_other += meet
    between = [o for o in scene(0) if o[0] in ('round', 'path')][:3]
    ops = [('color', 0xFF908070), ('page', *a, colors[0], 255, 0)] + between + [('page', *b, colors[1], 255, 1)] + between[:1]
    for k in range(2):
        T.t_page_use(k)
        if not T.t_page_drawn(128, 128): print('  WRONG scene %d: page %d has no window' % (n, k)); bad += 1
    seen = two(ops, (0, 1))
    if T.t_redraws() - asked != meet: print('  WRONG scene %d: %d pages asked for again, %d over another' % (n, T.t_redraws() - asked, meet)); bad += 1
    asked = T.t_redraws()
    if meet:
        T.t_page_use(1)
        if T.t_page_drawn(128, 128): print('  WRONG scene %d: a window for a page over a page' % n); bad += 1
        px = np.zeros((16, 16, 4), np.uint8)
        px[...] = [colors[1] >> 16 & 255, colors[1] >> 8 & 255, colors[1] & 255, 255]
        for _ in range(4):               # (it stays a picture for as long as it lies there)
            if not T.t_page_texture(px.ctypes.data): print('  WRONG scene %d: the page is not taken as a texture' % n); bad += 1
            seen = two(ops, (0,))
        if T.t_page_drawn(128, 128): print('  WRONG scene %d: a window again for a page over a page' % n); bad += 1
    ref = PageDrawn(1)
    for op in ops: getattr(ref, op[0])(*(op[1:7] if op[0] == 'page' else op[1:]))
    d = np.abs(ref.end().astype(int)[..., :3] - seen).max(axis=2)
    wrong += int((d > 6).sum()) > 150
    if meet:                             # by itself it has its window again after a while
        for _ in range(3): two([('page', *b, colors[1], 255, 1)], ())
        T.t_page_use(1)
        if not T.t_page_drawn(128, 128): print('  WRONG scene %d: no window for the page by itself' % n); bad += 1
    asked = T.t_redraws()
for k in range(2): T.t_page_use(k), T.t_page_gone()
T.t_page_use(0)
bad += wrong
print('two pages: %d, %d of them one over the other, %d differ from the pages drawn among the views' % (n + 1, over_each_other, wrong))

# Frame after frame of a window with a page in it, each drawn in the part that changed, as the views are: what is on the screen is the views' picture as it is now, whether a frame was shown or
# left out because the page alone had moved on. A sign over the page comes and goes, a bar beside it grows, the page fades and moves, a key's sign is put in the corner.
class Window(PageCanvas):
    def now(self): return dict(sign=None, bar=20, alpha=255, at=(20, 40, 180, 160), key=0, back=0xFF908070, cut=0, behind=0xFF908070)
    def draw(self, v, part, corners=None):
        self.save(), T.t_clip_rect(self.g, self.c, *map(F, part)), T.t_color(self.g, self.c, U(0), 0)
        self.color(v['back']), self.rect(0, 10, v['bar'], 20, 0xFF2040FF, 3, 0)
        self.save(), self.rect(*v['at'], v['behind'], 3, 0)
        if v['cut']: self.clip(rounded(*v['at'], v['cut']))
        self.page(*v['at'], 0, v['alpha']), self.restore()
        if v['sign']: self.rect(*v['sign'], 0xFFFFFFFF, 3, 0)
        self.restore()
join = lambda a, b: (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))
ALL = (0, 0, W, H)
def frames(name, steps, left_out=None):
    """steps: what changes in each frame, the part drawn, and whether the page has a frame of its own by then"""
    global bad
    c = Window(1)
    if not T.t_page_drawn(160, 120): print('  WRONG %s: no window for a page' % name); bad += 1
    v, swaps, wrong = c.now(), 0, []
    T.t_capsule(0), c.draw(v, ALL), T.t_show(c.c, 0, 0, W, H)
    for n, (change, part, own) in enumerate(steps):
        v.update(change)
        if own: T.t_page_drawn(160, 120)
        T.t_capsule(v['key'])
        before = T.t_swaps()
        c.draw(v, part), T.t_show(c.c, part[0], part[1], part[2] - part[0], part[3] - part[1])
        swaps += T.t_swaps() - before
        px = shown_as().astype(int)
        back = [v['back'] >> k & 255 for k in (16, 8, 0)] + [255]
        ref = np.full((H, W, 4), back)
        ref[10:20, :v['bar']] = (0x20, 0x40, 0xFF, 255)
        l, t, r, b = v['at']
        ref[t:b, l:r] = (np.array([v['behind'] >> k & 255 for k in (16, 8, 0)] + [255]) * (255 - v['alpha']) + 127) // 255
        far = np.abs(ref - px).max(axis=2) > 3
        if v['cut']:                         # (the corners by themselves: the page is seen in none of the outermost pixels of them)
            q = v['cut']
            far[t:b, l:r] = False
            far[t + 1:t + 4, l + 1:l + 4] = np.abs(px[t + 1:t + 4, l + 1:l + 4, :3] - [v['behind'] >> k & 255 for k in (16, 8, 0)]).max(axis=2) > 3
        if v['sign']: l, t, r, b = v['sign']; far[t:b, l:r] = np.abs(px[t:b, l:r] - 255).max(axis=2) > 3
        if v['key']: far[:72, W - 72:] = np.abs(px[4:8, W - 8:W - 4] - ((0, 255, 0, 255) if v['key'] == 1 else (255, 0, 0, 255))).max() > 3
        if far.any(): wrong.append((n, int(far.sum())))
    T.t_capsule(0), c.end(), T.t_page_gone()
    if wrong or (left_out is not None and len(steps) - swaps != left_out):
        print('  WRONG %s: not what the views are in frames (which, pixels) %s; %d of %d left out%s' %
              (name, wrong[:6], len(steps) - swaps, len(steps), '' if left_out is None else ', not %d' % left_out)); bad += 1
    return len(steps) - swaps
PAGE, SIGN = (20, 40, 180, 160), (80, 80, 120, 120)
page = ({}, PAGE, True)
frames('a page that moves', [page] * 8, 8)
frames('a page that moves, and a frame of the views before its next', [page, ({}, PAGE, False)] * 3)
frames('a sign over a page that goes', [page, ({'sign': SIGN}, SIGN, True), page, ({'sign': None}, SIGN, True), page, page, page])
frames('a page that fades in', [({'alpha': a}, PAGE, True) for a in (0, 60, 120, 255, 255, 255)])
frames('a page that moves on the screen', [page, ({'at': (30, 50, 190, 170)}, (20, 40, 190, 170), True), ({}, (30, 50, 190, 170), True), ({}, (30, 50, 190, 170), True)])
frames('a bar that grows beside it', [page, page, ({'bar': 90}, (0, 10, 90, 20), True), page, ({'bar': 150}, (0, 10, 150, 160), True), page, ({'bar': 10}, (0, 10, 150, 20), False), page])
frames('a key pressed while a page is all of the window', [({'at': ALL}, ALL, True), ({}, ALL, True), ({'key': 1}, ALL, True), ({}, ALL, True), ({'key': 2}, ALL, True), ({'key': 0}, ALL, True), ({}, ALL, True)])
frames('a page with round corners, what is behind them another colour', [({'cut': 24}, ALL, True), page, ({'behind': 0xFF306090}, PAGE, True), page, ({'behind': 0xFF609030}, PAGE, True), ({}, ALL, True)])
BOTH = (0, 10, 180, 160)
frames('a bar and a page drawn again as they were', [({}, BOTH, True)] * 6, 5)
frames('and the bar another in between', [({}, BOTH, True), ({}, BOTH, True), ({'bar': 60}, BOTH, True), ({}, BOTH, True), ({'bar': 20}, BOTH, False), ({}, BOTH, False)], 3)
# What a frame draws told by more than its calls: a bitmap written into since, a gradient of other colours that lies where the last one lay, another matrix; and the same once more is left out.
c = Canvas(1)
def again(what, shown, *ops):
    global bad
    before = T.t_swaps()
    T.t_save(1, c.c), T.t_clip_rect(1, c.c, F(0), F(0), F(W), F(H)), T.t_color(1, c.c, U(0), 0)
    for op in ops: getattr(c, op[0])(*op[1:])
    T.t_restore(1, c.c), T.t_show(c.c, 0, 0, W, H)
    if (T.t_swaps() - before == 1) != shown: print('  WRONG a frame is %sshown: %s' % ('not ' if shown else '', what)); bad += 1
back, im = ('color', 0xFF908070), np.full((20, 20, 4), 255, np.uint8)
put = lambda id: ('bitmap', im, id, [0, 0, 20, 20], [30, 30, 90, 90], 0xFF000000, False)
again('the first', True, back, put(900))
again('the same', False, back, put(900))
again('another bitmap', True, back, put(901))
again('the same again', False, back, put(901))
for k in range(3): again('a gradient made anew', True, back, ('rect', 10, 10, 90, 60, 0xFF000000, 3, 1))
again('a colour', True, back, ('rect', 10, 10, 90, 60, 0xFF102030, 3, 0))
again('the same colour', False, back, ('rect', 10, 10, 90, 60, 0xFF102030, 3, 0))
again('another colour', True, back, ('rect', 10, 10, 90, 60, 0xFF102031, 3, 0))
again('moved by the matrix', True, back, ('m', [1, 0, 1, 0, 1, 0]), ('rect', 10, 10, 90, 60, 0xFF102031, 3, 0))
c.end()
kept = steps = 0
for n in range(int(os.environ.get('WINDOWS', '60'))):
    v, some = Window.now(None), []
    for _ in range(24):
        old, what = dict(v), R.randrange(12)
        change, part = {}, v['at']
        if what == 0: change, part = {'sign': None if v['sign'] else (60, 70, 100, 110)}, (60, 70, 100, 110)
        if what == 1: change = {'bar': R.randrange(1, 180)}; part = (0, 10, max(v['bar'], change['bar']), 20)
        if what == 2: change = {'alpha': R.choice((255, 255, 128))}
        if what == 3: change = {'at': R.choice((PAGE, (30, 50, 190, 170), (20, 40, 180, 100)))}; part = join(v['at'], change['at'])
        if what == 4: change, part = {'key': R.randrange(3)}, ALL
        if what == 5: change, part = {'back': 0xFF000000 | R.randrange(1 << 24)}, ALL
        if what == 6: part = join(v['at'], (50, 60, 90, 90))
        if what == 7: part = (50, 60, 90, 90)
        if what == 8: change = {'behind': 0xFF000000 | R.randrange(1 << 24)}
        v.update(change)
        some.append((change, part, R.random() < 0.8))
    kept += frames('any frames, %d' % n, some)
    steps += len(some)
print('frames of a window with a page in it: %d, %d of them left out' % (steps, kept))


def drawn(*ops):
    c = Canvas(1)
    for op in ops: getattr(c, op[0])(*op[1:])
    return c.end()


def check(what, ok):
    global bad
    if not ok: print('  WRONG', what); bad += 1


# (Their edges smooth, which the stencil's are not: pixels that are neither the one colour nor the other at each of the corners, and none along the sides.)
between = lambda px: ((px[..., 0] > 95) & (px[..., 0] < 250))
one = drawn(('clip', rounded(20, 20, 180, 160, 30)), ('color', 0xFFFFFFFF))
corners = [between(one[20:52, 20:52]), between(one[20:52, 148:180]), between(one[128:160, 20:52]), between(one[128:160, 148:180])]
check('a clip with round corners is smooth at each', all(25 < k.sum() < 90 for k in corners) and not between(one[60:120]).any() and one[90, 100, 0] == 255 and one[22, 22, 0] == 90)
check('its corners are alike', np.array_equal(corners[0], corners[1][:, ::-1]) and np.array_equal(corners[0], corners[2][::-1]))
top = rounded(20, 20, 180, 160, 30)
flat = [0, 50, 20, 1, 150, 20, 3, 166.569, 20, 180, 33.431, 180, 50, 1, 180, 160, 1, 20, 160, 1, 20, 50, 3, 20, 33.431, 33.431, 20, 50, 20, 4]
two = drawn(('clip', flat), ('color', 0xFFFFFFFF))
check('two corners round and two not', np.abs(two[20:90].astype(int) - one[20:90]).max() <= 3 and two[158, 22, 0] == 255 and two[158, 177, 0] == 255)
inner = drawn(('clip', rounded(10, 10, 190, 170, 40)), ('save',), ('clip', top), ('color', 0xFFFFFFFF), ('restore',), ('path', [0, 0, 90, 1, 200, 90, 1, 200, 100, 1, 0, 100, 4], 0, 0xFF000000, 0, 0, 0, 0))
check('one within another, and the outer one after it', 25 < between(inner[20:52, 20:52]).sum() < 90 and inner[95, 100, 0] == 0 and inner[95, 5, 0] == 90 and inner[95, 12, 0] == 0)
layered = drawn(('clip', top), ('layer', 255), ('color', 0xFFFFFFFF), ('restore',))
check('a layer put on through it is cut once', np.abs(layered.astype(int) - one).max() <= 2)
# What Shift and Alt are at, in the corner of the window: ours, and the phone's own picture, which is another size, once it is there (capsule.c); and gone with the state.
c = Canvas(1)
def corner():
    T.t_show(c.c, 0, 0, W, H)
    px = np.zeros((H, W, 4), np.uint8)
    T.t_shown(px.ctypes.data_as(P), W, H)
    return px[::-1]
T.t_capsule(0)
bare = corner().copy()
T.t_capsule(1)
ours = (corner() != bare).any(axis=2).copy()
T.t_capsule_phone()
phones = (corner() != bare).any(axis=2).copy()
T.t_capsule(0)
gone = (corner() != bare).any()
c.end()
check('the sign of Shift in the corner, 72 x 72', ours[:72, W - 72:].all() and ours.sum() == 72 * 72)
check("the phone's own once it is read, 74 x 84", phones[:84, W - 74:].all() and phones.sum() == 74 * 84)
check('and gone with it', not gone)
said = T.t_said().decode()
if 'not compiled' in said or 'not made' in said: print(said); bad += 1
print('all right' if not bad else '%d WRONG' % bad)
sys.exit(bad != 0)
