#!/usr/bin/env python3
# scope video of scenario 1, 1080p 30 fps
import os, subprocess, sys, datetime
import matplotlib; matplotlib.use('Agg')
from PIL import Image, ImageDraw, ImageFont
import analyze
R = sys.argv[1] if len(sys.argv) > 1 else 'results'
analyze.R = R
tr, ev, tel, log = analyze.load(1)
fig, ax = analyze.scope(1, tr, ev, tel, f'{R}/_full.png')
x0 = ax[3].transData.transform((0, 0))[0]; tend = float(tr[-1]['t_s']) / 3600
x1 = ax[3].transData.transform((tend, 0))[0]
H = fig.bbox.height
ytop = H - ax[0].get_window_extent().y1; ybot = H - ax[3].get_window_extent().y0
for a in ax:
    for ln in a.get_lines():
        xd = ln.get_xdata()
        if not (len(xd) == 2 and list(xd) == [0, 1]): ln.set_visible(False)   # keep threshold lines
fig.savefig(f'{R}/_empty.png', facecolor=fig.get_facecolor())
full = Image.open(f'{R}/_full.png').convert('RGB'); empty = Image.open(f'{R}/_empty.png').convert('RGB')
assert full.size == (1920, 1080), full.size
font = ImageFont.truetype('/usr/share/fonts/opentype/inter/Inter-SemiBold.otf', 30)
FPS, REVEAL, HOLD = 30, 24, 3
N = (REVEAL + HOLD) * FPS
tmp = f'{R}/scenario1_scope.part.mp4'; out = f'{R}/scenario1_scope.mp4'
p = subprocess.Popen(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', '1920x1080', '-r', str(FPS), '-i', '-',
                      '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '20', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', '-map_metadata', '-1', '-fflags', '+bitexact', '-flags:v', '+bitexact', '-bsf:v', 'filter_units=remove_types=6', '-f', 'mp4', tmp], stdin=subprocess.PIPE)
start = datetime.datetime(2026, 11, 19, 14, 0)
for k in range(N):
    f = min(1.0, k / (REVEAL * FPS))
    xp = int(x0 + (x1 - x0) * f)
    fr = empty.copy(); fr.paste(full.crop((0, 0, xp, 1080)), (0, 0))
    d = ImageDraw.Draw(fr)
    if f < 1: d.line([(xp, ytop), (xp, ybot)], fill=(255, 255, 255), width=2)
    th = tend * f; clock = start + datetime.timedelta(hours=th)
    d.text((40, 20), f't = {th:5.1f} h   ({clock:%a %H:%M})', font=font, fill=(242, 201, 76))
    p.stdin.write(fr.tobytes())
p.stdin.close()
if p.wait() == 0: os.replace(tmp, out); print('ok', out)
for f in ('_full.png', '_empty.png'): os.remove(f'{R}/{f}')
