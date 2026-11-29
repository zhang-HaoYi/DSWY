# -*- coding: utf-8 -*-
"""复现旧版 add_rounded_rect_vertices 分解（5矩形+4角扇8段）的栅格覆盖，
与解析面积对比，验证手册「角扇与矩形留缝 ⇒ 缺墨」的历史叙述是否成立。"""
import math

def old_decomposition(x, y, w, h, rad):
    """返回旧实现的图元列表：('rect', rx,ry,rw,rh) 与 ('fan', cx,cy,r, a0,a1)"""
    prims = []
    prims.append(('rect', x + rad, y, w - 2 * rad, h))          # 1 中心竖条（整高）
    prims.append(('rect', x + rad, y, w - 2 * rad, rad))         # 2 顶部横条
    prims.append(('rect', x + rad, y + h - rad, w - 2 * rad, rad))  # 3 底部横条
    prims.append(('rect', x, y + rad, rad, h - 2 * rad))         # 4 左侧竖条
    prims.append(('rect', x + w - rad, y + rad, rad, h - 2 * rad))  # 5 右侧竖条
    prims.append(('fan', x + rad, y + rad, rad, 180, 270))       # 左上
    prims.append(('fan', x + w - rad, y + rad, rad, 270, 360))   # 右上
    prims.append(('fan', x + w - rad, y + h - rad, rad, 0, 90))  # 右下
    prims.append(('fan', x + rad, y + h - rad, rad, 90, 180))    # 左下
    return prims

def raster_old(x, y, w, h, rad, kSeg=8):
    """逐像素判定（像素中心采样）。返回覆盖像素数。"""
    prims = old_decomposition(x, y, w, h, rad)
    rects, fans = [], []
    for p in prims:
        if p[0] == 'rect':
            _, rx, ry, rw, rh = p
            if rw > 0 and rh > 0:
                rects.append((rx, ry, rw, rh))
        else:
            _, cx, cy, r, a0, a1 = p
            fans.append((cx, cy, r, a0, a1))
    n = 0
    for py in range(y, y + h):
        for px in range(x, x + w):
            cxp = px + 0.5
            cyp = py + 0.5
            hit = False
            for (rx, ry, rw, rh) in rects:
                if rx <= cxp < rx + rw and ry <= cyp < ry + rh:
                    hit = True
                    break
            if not hit:
                for (fcx, fcy, fr, a0, a1) in fans:
                    # 忠实复刻：扇 = 中心 + 8 段弦多边形（射线法点在多边形内）
                    verts = [(fcx, fcy)]
                    seg = kSeg
                    for i in range(seg + 1):
                        a = math.radians(a0 + (a1 - a0) * i / seg)
                        verts.append((fcx + fr * math.cos(a), fcy + fr * math.sin(a)))
                    inside = False
                    j = len(verts) - 1
                    for i in range(len(verts)):
                        xi, yi = verts[i]
                        xj, yj = verts[j]
                        if (yi > cyp) != (yj > cyp):
                            xint = (xj - xi) * (cyp - yi) / (yj - yi) + xi
                            if cxp < xint:
                                inside = not inside
                        j = i
                    if inside:
                        hit = True
                        break
            if hit:
                n += 1
    return n

def raster_new_contains(x, y, w, h, rad):
    n = 0
    for py in range(y, y + h):
        for px in range(x, x + w):
            cxp, cyp = px + 0.5, py + 0.5
            if cxp < x or cxp > x + w or cyp < y or cyp > y + h:
                continue
            # 角判定
            fx0, fy0, fx1, fy1 = float(x), float(y), float(x + w), float(y + h)
            fr = float(rad)
            inside = True
            if fx0 <= cxp < fx0 + fr and fy0 <= cyp < fy0 + fr:
                inside = (cxp - (fx0 + fr)) ** 2 + (cyp - (fy0 + fr)) ** 2 <= fr * fr
            elif fx1 - fr < cxp <= fx1 and fy0 <= cyp < fy0 + fr:
                inside = (cxp - (fx1 - fr)) ** 2 + (cyp - (fy0 + fr)) ** 2 <= fr * fr
            elif fx1 - fr < cxp <= fx1 and fy1 - fr < cyp <= fy1:
                inside = (cxp - (fx1 - fr)) ** 2 + (cyp - (fy1 - fr)) ** 2 <= fr * fr
            elif fx0 <= cxp < fx0 + fr and fy1 - fr < cyp <= fy1:
                inside = (cxp - (fx0 + fr)) ** 2 + (cyp - (fy1 - fr)) ** 2 <= fr * fr
            if inside:
                n += 1
    return n

for (w, h, rad) in [(93, 26, 6), (120, 40, 12), (200, 60, 20)]:
    x, y = 10, 20
    analytic = w * h - (4 - math.pi) * rad * rad
    old = raster_old(x, y, w, h, rad)
    new = raster_new_contains(x, y, w, h, rad)
    print(f"{w}x{h} r={rad}: analytic={analytic:.1f} old_raster={old} ({old/analytic*100:.3f}%) "
          f"new_contains={new} ({new/analytic*100:.3f}%)")
