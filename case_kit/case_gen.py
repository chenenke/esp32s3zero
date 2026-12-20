#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ESP32-S3-Nano + 1.69" ST7789 (金逸晨 8 针蓝板) 桌面摆件外壳生成器
输出 3 个 ASCII STL（单位 mm，Z 轴向上）：
  1) face_front.stl  前壳：面板+屏兜+屏柱+Nano导轨+腔体侧墙（顶墙留 USB 缺口）
  2) back_cover.stl  背板：4 角 M2 过孔 + USB 缺口 + 散热槽（自攻螺丝锁进前壳角柱）
  3) stand.stl       斜靠底座：底脚带卡槽 + 20° 后仰背板（外壳整卡插入即立）

尺寸来源：
  屏模块 CAD 图纸（模块不带字库图纸）：PCB 31.38x48.56，V/A 29.37x34.33
    （距顶边约 8mm、左右各约 1mm），四角孔 Ø2.0（下孔距 26.02，孔心距边约 3mm）
  Nano 官方尺寸图：43.18x17.78，孔跨 40.64x15.24，USB-C 在短边

纯 box/cylinder/rotated-box 组合，无布尔运算，任何切片器可直接用。
"""
import math, struct, sys, os

OUT = os.path.dirname(os.path.abspath(__file__))

# ---------------- 参数（mm） ----------------
SCR_W, SCR_H, SCR_T = 31.38, 48.56, 3.0          # 屏 PCB
HOLE_DX, HOLE_DY = 26.02, 42.56                  # 屏孔间距
HOLE_IN = 3.0                                    # 孔心距边
VA_DX, VA_DY, VA_W, VA_H = 1.0, 8.0, 29.37, 34.33  # 可视区在屏上位置

NANO_W, NANO_L = 17.78, 43.18                    # Nano 宽/长

CASE_W, CASE_H = 46.0, 78.0                      # 外壳外形
WALL = 2.4                                       # 壁厚
FRONT_T = 2.4                                    # 面板厚
POCKET_CLR = 0.3                                 # 屏兜间隙
COVER_T = 2.0                                    # 背板厚
SCREW_HOLE = 2.3                                 # 背板 M2 方过孔

SCR_OX = (CASE_W - SCR_W) / 2                    # 屏在壳内偏移
SCR_OY = (CASE_H - SCR_H) / 2
POCKET_D = SCR_T + 0.3                           # 屏兜深
CAVITY_D = 10.6                                  # 腔体深（走线+Nano）
BODY_H = FRONT_T + POCKET_D + CAVITY_D           # 前壳总高（背板另算）

SCR_BOSSES = [                                   # 屏固定柱（自攻 M2x6 从腔内锁）
    (SCR_OX + HOLE_IN,        SCR_OY + HOLE_IN),
    (SCR_OX + HOLE_IN + HOLE_DX, SCR_OY + HOLE_IN),
    (SCR_OX + HOLE_IN,        SCR_OY + HOLE_IN + HOLE_DY),
    (SCR_OX + HOLE_IN + HOLE_DX, SCR_OY + HOLE_IN + HOLE_DY),
]
CORNER_BOSSES = [(6.0, 6.0), (CASE_W - 6.0, 6.0), (6.0, CASE_H - 6.0), (CASE_W - 6.0, CASE_H - 6.0)]
BOSS_R = 2.3                                     # 柱半径 Ø4.6

USB_X0, USB_X1 = 18.0, 28.0                      # Nano 顶部 USB 缺口（x 范围）
USB_Z0, USB_Z1 = 6.0, 13.0                       # z 范围（穿透顶墙）

NANO_CX = CASE_W / 2                             # Nano 水平居中，竖放 USB 朝上
RAIL_W = 1.6                                     # Nano 导轨条宽
RAIL_H = 6.4                                     # 导轨高出兜底
RAIL_IN = NANO_W / 2                             # 距中心（夹持 0.0 预紧，靠摩擦）

VENTS = [(15.0, 28.0), (33.0, 28.0), (15.0, 46.0), (33.0, 46.0)]  # 背板散热槽 (cx, len)

# 斜靠底座
ST_FOOT_W, ST_FOOT_D, ST_FOOT_H = 60.0, 80.0, 6.0
ST_GROOVE_W = 19.5                               # 卡槽宽（外壳厚 ~18.3 + 间隙）
ST_GROOVE_Y0, ST_GROOVE_Y1 = 8.0, 52.0
ST_PLATE_T = 3.0
ST_PLATE_L = 78.0                                # 背板长度
ST_TILT = math.radians(25.0)                     # 后仰角（与竖直面夹角）
ST_ANCHOR_Y = 54.0                               # 背板底边锚点（嵌入后块）

# ---------------- STL 基础 ----------------
def tri(mesh, a, b, c):
    u = [b[i] - a[i] for i in range(3)]
    v = [c[i] - a[i] for i in range(3)]
    n = (u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
    ln = math.sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]) or 1.0
    mesh.append((n[0]/ln, n[1]/ln, n[2]/ln, a, b, c))

def box(mesh, x0, y0, z0, x1, y1, z1, xf=None):
    """轴对齐盒；xf=点变换函数（用于旋转体）"""
    p = lambda x, y, z: (xf((x, y, z)) if xf else (x, y, z))
    v = [p(x0,y0,z0), p(x1,y0,z0), p(x1,y1,z0), p(x0,y1,z0),
         p(x0,y0,z1), p(x1,y0,z1), p(x1,y1,z1), p(x0,y1,z1)]
    for a, b, c in [(0,2,1),(0,3,2),(4,5,6),(4,6,7),
                    (0,1,5),(0,5,4),(1,2,6),(1,6,5),
                    (2,3,7),(2,7,6),(3,0,4),(3,4,7)]:
        tri(mesh, v[a], v[b], v[c])

def cyl(mesh, cx, cy, z0, z1, r, n=24):
    for i in range(n):
        a0 = 2*math.pi*i/n
        a1 = 2*math.pi*(i+1)/n
        p0 = (cx+r*math.cos(a0), cy+r*math.sin(a0), z0)
        p1 = (cx+r*math.cos(a1), cy+r*math.sin(a1), z0)
        q0 = (cx+r*math.cos(a0), cy+r*math.sin(a0), z1)
        q1 = (cx+r*math.cos(a1), cy+r*math.sin(a1), z1)
        tri(mesh, (cx, cy, z1), q0, q1)      # 顶面
        tri(mesh, (cx, cy, z0), p1, p0)      # 底面
        tri(mesh, p0, q0, q1); tri(mesh, p0, q1, p1)  # 侧面

def plate_with_cutouts(mesh, x0, y0, z0, x1, y1, z1, cutouts):
    """带矩形挖孔的板（孔为方孔）：cutouts=[(cx0,cy0,cx1,cy1),...]，孔全穿透 z。"""
    # 按 y 分带：孔边界把 y 轴切开
    ys = sorted({y0, y1} | {c[1] for c in cutouts} | {c[3] for c in cutouts})
    for ya, yb in zip(ys, ys[1:]):
        ymid = (ya + yb) / 2
        hits = [c for c in cutouts if c[1] < ymid < c[3]]
        if not hits:
            box(mesh, x0, ya, z0, x1, yb, z1)
            continue
        xs = sorted({x0, x1} | {c[0] for c in hits} | {c[2] for c in hits})
        for xa, xb in zip(xs, xs[1:]):
            xmid = (xa + xb) / 2
            if any(c[0] < xmid < c[2] and c[1] < ymid < c[3] for c in cutouts):
                continue
            box(mesh, xa, ya, z0, xb, yb, z1)

def save(mesh, name):
    path = os.path.join(OUT, name)
    with open(path, "w") as f:
        f.write("solid %s\n" % name[:-4])
        for facet in mesh:
            n = facet[0:3]
            a, b, c = facet[3], facet[4], facet[5]
            f.write(" facet normal %.5f %.5f %.5f\n" % n)
            f.write("  outer loop\n")
            for p in (a, b, c):
                f.write("   vertex %.4f %.4f %.4f\n" % p)
            f.write("  endloop\n endfacet\n")
        f.write("endsolid %s\n" % name[:-4])
    print("saved", path, "(%d facets)" % len(mesh))

# ---------------- 1) 前壳 ----------------
def gen_front():
    m = []
    # 面板（带显示窗）
    win_cx = SCR_OX + VA_DX + VA_W / 2
    win_cy = SCR_OY + VA_DY + VA_H / 2
    win_w, win_h = VA_W - 0.4, VA_H + 1.2       # 窗口：左右各压 0.2，上下放宽 0.6
    plate_with_cutouts(m, 0, 0, 0, CASE_W, CASE_H, FRONT_T,
                       [(win_cx - win_w/2, win_cy - win_h/2, win_cx + win_w/2, win_cy + win_h/2)])
    # 屏兜四壁（唇边）
    px0, py0 = SCR_OX - POCKET_CLR, SCR_OY - POCKET_CLR
    px1, py1 = SCR_OX + SCR_W + POCKET_CLR, SCR_OY + SCR_H + POCKET_CLR
    pz0, pz1 = FRONT_T, FRONT_T + POCKET_D
    box(m, 0,   0,   pz0, px1, py1, pz1)   # 左（到板边）
    box(m, px0, 0,   pz0, CASE_W, py1, pz1) # 上（到板边）
    box(m, px0, py0, pz0, CASE_W, CASE_H, pz1) # 右
    box(m, 0,   py0, pz0, px1, CASE_H, pz1)   # 下
    # 腔体侧墙（顶墙留 USB 缺口）
    wz0, wz1 = FRONT_T, BODY_H
    box(m, 0, 0, wz0, WALL, CASE_H, wz1)                      # 左墙
    box(m, CASE_W - WALL, 0, wz0, CASE_W, CASE_H, wz1)        # 右墙
    box(m, WALL, 0, wz0, CASE_W - WALL, WALL, wz1)            # 底墙
    box(m, WALL, CASE_H - WALL, wz0, USB_X0, CASE_H, wz1)     # 顶墙左段
    box(m, USB_X1, CASE_H - WALL, wz0, CASE_W - WALL, CASE_H, wz1)  # 顶墙右段
    box(m, WALL, CASE_H - WALL, wz0, CASE_W - WALL, USB_Z0, wz1)    # 缺口下梁
    box(m, WALL, CASE_H - WALL, USB_Z1, CASE_W - WALL, CASE_H, wz1)  # 缺口上梁
    # 屏固定柱
    for bx, by in SCR_BOSSES:
        cyl(m, bx, by, pz1, pz1 + 6.0, BOSS_R)
    # 角柱（锁背板）
    for bx, by in CORNER_BOSSES:
        cyl(m, bx, by, wz0, BODY_H, BOSS_R)
    # Nano 导轨（竖放，USB 朝上）
    ny0 = (CASE_H - NANO_L) / 2
    ny1 = ny0 + NANO_L
    rail_x0 = NANO_CX - RAIL_IN - RAIL_W
    rail_x1 = NANO_CX + RAIL_IN + RAIL_W
    inn_x0, inn_x1 = NANO_CX - RAIL_IN, NANO_CX + RAIL_IN
    box(m, rail_x0, ny0 - 1, pz1, inn_x0, ny1 + 1, pz1 + RAIL_H)
    box(m, inn_x1, ny0 - 1, pz1, rail_x1, ny1 + 1, pz1 + RAIL_H)
    # Nano 底托（限位，靠摩擦+背板棉压持）
    box(m, inn_x0 - 1, ny0 - 1.6, pz1, inn_x1 + 1, ny0 - 0.4, pz1 + 3.0)
    save(m, "face_front.stl")

# ---------------- 2) 背板 ----------------
def gen_cover():
    m = []
    cutouts = [(x - SCREW_HOLE/2, y - SCREW_HOLE/2, x + SCREW_HOLE/2, y + SCREW_HOLE/2)
               for x, y in CORNER_BOSSES]
    cutouts.append((USB_X0, CASE_H - WALL - 1, USB_X1, CASE_H))       # USB 缺口（到边）
    for cx, ln in VENTS:
        cutouts.append((cx - 1.6, CASE_H/2 - ln/2, cx + 1.6, CASE_H/2 + ln/2))
    plate_with_cutouts(m, 0, 0, 0, CASE_W, CASE_H, COVER_T, cutouts)
    # 内折边（扣住前壳墙内侧 0.25 间隙）
    g = 0.25
    rim0, rim1 = WALL - g, WALL + 1.2
    box(m, WALL - g, WALL - g, COVER_T, WALL + 1.2, CASE_H - WALL + g, COVER_T + 1.2)
    box(m, CASE_W - WALL - 1.2, WALL - g, COVER_T, CASE_W - WALL + g, CASE_H - WALL + g, COVER_T + 1.2)
    box(m, WALL + 1.2, WALL - g, COVER_T, CASE_W - WALL - 1.2, WALL + 1.2, COVER_T + 1.2)
    box(m, WALL + 1.2, CASE_H - WALL - 1.2, COVER_T, CASE_W - WALL - 1.2, CASE_H - WALL + g, COVER_T + 1.2)
    save(m, "back_cover.stl")

# ---------------- 3) 斜靠底座 ----------------
def gen_stand():
    m = []
    gx0 = (ST_FOOT_W - ST_GROOVE_W) / 2
    gx1 = gx0 + ST_GROOVE_W
    # 底脚 = 前唇 + 左右块 + 后块，围出卡槽（槽深至 z=0）
    box(m, 0, 0, 0, ST_FOOT_W, ST_GROOVE_Y0, ST_FOOT_H)                 # 前唇
    box(m, 0, ST_GROOVE_Y0, 0, gx0, ST_FOOT_D, ST_FOOT_H)               # 左
    box(m, gx1, ST_GROOVE_Y0, 0, ST_FOOT_W, ST_FOOT_D, ST_FOOT_H)       # 右
    box(m, gx0, ST_GROOVE_Y1, 0, gx1, ST_FOOT_D, ST_FOOT_H)             # 后
    # 后仰背板：局部 (t=沿板向上, s=厚度) -> 世界
    #   沿板方向 u=(0, sinT, cosT)，法向 n=(0, cosT, -sinT)
    ay = ST_ANCHOR_Y
    def xfr(p):
        x, y, z = p
        t = y - ay
        s = z
        yy = ay + t * math.sin(ST_TILT) + s * math.cos(ST_TILT)
        zz = ST_FOOT_H + t * math.cos(ST_TILT) - s * math.sin(ST_TILT)
        return (x, yy, zz)
    box(m, 8.0, ay, 0, ST_FOOT_W - 8.0, ay + ST_PLATE_L, ST_PLATE_T, xf=xfr)
    # 背板顶端前唇（防滑凸台，卡住外壳上缘）
    box(m, 8.0, ay + ST_PLATE_L - 5, ST_PLATE_T, ST_FOOT_W - 8.0, ay + ST_PLATE_L, ST_PLATE_T + 4.0, xf=xfr)
    save(m, "stand.stl")

if __name__ == "__main__":
    gen_front()
    gen_cover()
    gen_stand()
    print("done")
