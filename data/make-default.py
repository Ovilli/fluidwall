#!/usr/bin/python3
"""Generates default.jpg: marbled paint, made from noise only, so it is free to share (CC0)."""
import subprocess, sys
import numpy as np

W, H = 3840, 2400
rng = np.random.default_rng(11)

def noise(x, y, cells):
    g = rng.random((3 * cells + 3, 3 * cells + 3))   # coordinates go up to 3
    x, y = x * cells, y * cells
    i, j = x.astype(int), y.astype(int)
    f, k = x - i, y - j
    f, k = f * f * (3 - 2 * f), k * k * (3 - 2 * k)
    return (g[j, i] * (1 - f) + g[j, i + 1] * f) * (1 - k) + (g[j + 1, i] * (1 - f) + g[j + 1, i + 1] * f) * k

def fbm(x, y, cells, octaves):
    return sum(noise(x, y, cells * 2 ** o) * .5 ** (o + 1) for o in range(octaves))

y, x = np.mgrid[0:H, 0:W].astype(np.float32)
x, y = x / W, y / W
a, b = fbm(x, y, 2, 4), fbm(x, y, 2, 4)
c = fbm(np.abs(x + .55 * a), np.abs(y + .55 * b), 3, 5)
bands = (x * 1.5 + 1.5 * a + .55 * c) * 9.5 + .1 * fbm(x, y, 60, 3)
stops = np.array([[14, 15, 20], [20, 40, 56], [31, 102, 112], [226, 196, 150], [238, 226, 204], [209, 118, 62],
                  [120, 38, 44], [44, 18, 38], [14, 15, 20], [58, 34, 40], [196, 150, 104], [22, 24, 32], [14, 15, 20]], float)
widths = np.array([0, .9, 1.35, 1.6, 2.1, 2.5, 3.2, 3.9, 4.5, 5.2, 5.45, 5.8, 6.6])
t = bands % 6.6
rgb = np.stack([np.interp(t, widths, stops[:, i]) for i in range(3)], -1)
rgb *= (.86 + .28 * fbm(x, y, 220, 2))[..., None]          # pigment grain
for _ in range(420):                                         # bubbles
    cx, cy, r = rng.random() * W, rng.random() * H, 2 + rng.exponential(5)
    x0, x1, y0, y1 = int(max(cx - 3 * r, 0)), int(min(cx + 3 * r, W)), int(max(cy - 3 * r, 0)), int(min(cy + 3 * r, H))
    yy, xx = np.mgrid[y0:y1, x0:x1]
    d = np.hypot(xx - cx, yy - cy) / r
    part = rgb[y0:y1, x0:x1]
    part *= (1 - .75 * np.exp(-(d * 1.1) ** 4))[..., None]
    part += (70 * np.exp(-((d - 1.15) / .18) ** 2))[..., None] * np.array([1, .75, .55])
data = np.clip(rgb, 0, 255).astype(np.uint8)
subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{W}x{H}', '-i', '-',
                '-q:v', '4', sys.argv[1] if len(sys.argv) > 1 else 'default.jpg'], input=data.tobytes(), check=True)
