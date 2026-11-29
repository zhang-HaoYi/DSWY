# -*- coding: utf-8 -*-
"""T-P0-rhi-batch 质量轮独立像素复算（Pillow 定量，禁目视）。"""
from PIL import Image
import sys, os

CLEAR = (14, 20, 26)      # #0E141A 清屏色
PANEL = (22, 30, 38)      # #161E26 面板色
WHITE = (255, 255, 255)   # 网格白
BTN_BG = (43, 53, 64)     # #2B3540 按钮可用底
BTN_BG_DIS = (34, 41, 48) # #222930 按钮禁用底
BTN_FG = (233, 240, 246)  # #E9F0F6 按钮字
BTN_FG_DIS = (133, 147, 160)  # #8593A0 禁用字

def rel_lum(rgb):
    def lin(c):
        c = c / 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    r, g, b = [lin(v) for v in rgb]
    return 0.2126 * r + 0.7152 * g + 0.0722 * b

def contrast(a, b):
    la, lb = rel_lum(a), rel_lum(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)

def luminance(rgb):
    return rel_lum(rgb)

def count_color(im, target, box=None):
    px = im.load()
    w, h = im.size
    x0, y0, x1, y1 = (0, 0, w, h) if box is None else box
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = px[x, y][:3]
            if (r, g, b) == target:
                n += 1
    return n

def row_segments(im, x0, x1, y0, y1, target):
    """每行 target 色的连续段 [(y, start, end)]"""
    px = im.load()
    segs = []
    for y in range(y0, y1):
        run = None
        for x in range(x0, x1 + 1):
            hit = x <= x1 and px[x, y][:3] == target
            if hit and run is None:
                run = x
            elif not hit and run is not None:
                segs.append((y, run, x - 1))
                run = None
        if run is not None:
            segs.append((y, run, x1))
    return segs

def analyze(path, label):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    total = w * h
    print(f"== {label}: {path} size={w}x{h}")
    for name, c in (("clear", CLEAR), ("panel", PANEL), ("white", WHITE)):
        n = count_color(im, c)
        print(f"   {name} {c} = {n} px = {100.0*n/total:.2f}%")

    # 工具栏条 x=966..1274, y=740..766
    tb = (966, 740, 1274, 766)
    n_clear_tb = count_color(im, CLEAR, tb)
    n_panel_tb = count_color(im, PANEL, tb)
    n_bg_tb = count_color(im, BTN_BG, tb)
    print(f"   toolbar[966..1274]x[740..766]: clear={n_clear_tb} panel={n_panel_tb} btnbg2B3540={n_bg_tb}")

    # 找按钮：在工具栏条内找 BTN_BG 的 x 连续簇（按列是否含该色聚类）
    px = im.load()
    cols = []
    for x in range(966, 1275):
        hit = any(px[x, y][:3] == BTN_BG for y in range(740, 767))
        cols.append((x, hit))
    clusters = []
    start = None
    for x, hit in cols:
        if hit and start is None:
            start = x
        elif not hit and start is not None:
            if x - start >= 20:
                clusters.append((start, x - 1))
            start = None
    if start is not None:
        clusters.append((start, 1274))
    print(f"   btn clusters(x ranges): {clusters}")
    for (bx0, bx1) in clusters:
        # 按钮矩形：该簇内 y 范围
        ys = [y for y in range(740, 767) if any(px[x, y][:3] == BTN_BG for x in range(bx0, bx1 + 1))]
        if not ys:
            continue
        by0, by1 = min(ys), max(ys)
        from collections import Counter
        cnt = Counter()
        lum = []
        for y in range(by0, by1 + 1):
            for x in range(bx0, bx1 + 1):
                c = px[x, y][:3]
                cnt[c] += 1
                lum.append((luminance(c), c, x, y))
        mode_c, mode_n = cnt.most_common(1)[0]
        area = (bx1 - bx0 + 1) * (by1 - by0 + 1)
        lum.sort(reverse=True)
        # 字色：区域内亮度最高、且不是模式色的像素
        text_c = None
        for L, c, x, y in lum:
            if c != mode_c:
                text_c = c
                break
        cr = contrast(mode_c, text_c) if text_c else float("nan")
        print(f"   btn x[{bx0}..{bx1}] y[{by0}..{by1}] area={area} mode={mode_c} n={mode_n} ({100.0*mode_n/area:.1f}%) text={text_c} contrast={cr:.2f}:1")

    # 左区 x=2..227 行覆盖（y=100..771）
    panel_segs = row_segments(im, 2, 227, 100, 771, PANEL)
    clear_segs = row_segments(im, 2, 227, 100, 771, CLEAR)
    rows_with_clear = sorted(set(s[0] for s in clear_segs))
    # 每行清屏段数 -> 统计行段数分布
    from collections import Counter as C2
    per_row_clear = C2(s[0] for s in clear_segs)
    per_row_panel = C2(s[0] for s in panel_segs)
    print(f"   left[2..227]x[100..771]: panel_segs={len(panel_segs)} rows_with_panel={len(per_row_panel)} clear_segs={len(clear_segs)} rows_with_clear={len(per_row_clear)}")
    if per_row_clear:
        dist = C2(per_row_clear.values())
        print(f"      clear segs-per-row dist: {dict(sorted(dist.items()))}")
    # 面板色行覆盖：抽样打印若干行的段
    sample_rows = [100, 130, 300, 500, 740, 760, 771]
    for y in sample_rows:
        pr = [s for s in panel_segs if s[0] == y]
        cr2 = [s for s in clear_segs if s[0] == y]
        print(f"      y={y}: panel_runs={[(a,b) for _,a,b in pr][:8]} clear_runs={[(a,b) for _,a,b in cr2][:8]}")
    return im

def math_contrast():
    print("== 纯数学对比度复算（WCAG）")
    print(f"   #2B3540 vs #E9F0F6 = {contrast(BTN_BG, BTN_FG):.2f}:1 (claim 10.83)")
    print(f"   #222930 vs #8593A0 = {contrast(BTN_BG_DIS, BTN_FG_DIS):.2f}:1 (claim 4.59)")
    print(f"   #2B3540 vs #E9F0F6 check: lum_bg={rel_lum(BTN_BG):.4f} lum_fg={rel_lum(BTN_FG):.4f}")

if __name__ == "__main__":
    math_contrast()
    for arg in sys.argv[1:]:
        p, lab = arg.split("::") if "::" in arg else (arg, os.path.basename(arg))
        if os.path.exists(p):
            analyze(p, lab)
        else:
            print(f"!! missing: {p}")
