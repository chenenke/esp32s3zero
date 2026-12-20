#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""极简 STL 软渲染器：正交投影 + 画家算法 + 法线着色，用于打印前目检。"""
import sys, math
from PIL import Image, ImageDraw

def load(path):
    tris = []
    for line in open(path):
        if line.strip().startswith("vertex"):
            tris.append([float(x) for x in line.split()[1:4]])
    return [tris[i:i+3] for i in range(0, len(tris), 3)]

def render(path, out, eye=(1.2, -1.6, 0.8), size=620):
    tris = load(path)
    pts = [p for t in tris for p in t]
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]; zs = [p[2] for p in pts]
    print("%s bbox: x[%.1f,%.1f] y[%.1f,%.1f] z[%.1f,%.1f]" %
          (path.split("\\")[-1].split("/")[-1], min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)))
    cx, cy, cz = (min(xs)+max(xs))/2, (min(ys)+max(ys))/2, (min(zs)+max(zs))/2
    span = max(max(xs)-min(xs), max(ys)-min(ys), max(zs)-min(zs)) * 1.25
    ex, ey, ez = eye
    l = math.sqrt(ex*ex+ey*ey+ez*ez)
    ex, ey, ez = ex/l, ey/l, ez/l          # 视线方向（相机在 +eye 看向原点）
    # 屏幕基：right = view x up(0,0,1)
    rx, ry, rz = ey, -ex, 0.0
    rl = math.sqrt(rx*rx+ry*ry)
    rx, ry = rx/rl, ry/rl
    ux, uy, uz = ry*ez - rz*ey, rz*ex - rx*ez, rx*ey - ry*ex  # up = right x view

    img = Image.new("RGB", (size, size), (24, 26, 30))
    dr = ImageDraw.Draw(img)

    def project(p):
        d = (p[0]-cx, p[1]-cy, p[2]-cz)
        depth = d[0]*ex + d[1]*ey + d[2]*ez
        sx = (d[0]*rx + d[1]*ry + d[2]*rz) / span * size + size/2
        sy = -(d[0]*ux + d[1]*uy + d[2]*uz) / span * size + size/2
        return sx, sy, depth

    items = []
    for t in tris:
        u = [t[1][i]-t[0][i] for i in range(3)]
        v = [t[2][i]-t[0][i] for i in range(3)]
        n = (u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
        ln = math.sqrt(sum(c*c for c in n)) or 1
        n = [c/ln for c in n]
        face = -(n[0]*ex + n[1]*ey + n[2]*ez)
        if face <= 0:
            continue
        pts2 = [project(p) for p in t]
        avg_d = sum(p[2] for p in pts2)/3
        lit = max(0.25, face)
        col = (int(90+120*lit), int(140+90*lit), int(120+70*lit))
        items.append((avg_d, [ (p[0], p[1]) for p in pts2 ], col))
    items.sort(key=lambda it: -it[0])
    for d, poly, col in items:
        dr.polygon(poly, fill=col, outline=(20, 22, 26))
    img.save(out)
    print("  ->", out)

if __name__ == "__main__":
    base = sys.argv[1] if len(sys.argv) > 1 else "."
    for name in ("face_front", "back_cover", "stand"):
        render("%s/%s.stl" % (base, name), "%s/preview_%s.png" % (base, name),
               eye=(1.1, -1.5, 0.7))
