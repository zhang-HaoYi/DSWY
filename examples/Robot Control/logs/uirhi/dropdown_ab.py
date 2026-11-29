# -*- coding: utf-8 -*-
"""T-P0-rhi-batch 修复轮 P2-a：dropdown 行 draw_rect 暗底底衬移除前后 A/B 定量。

口径（Pillow 定量，禁目视）：
  1. 全图三色占比：清屏 #0E141A / 面板 #161E26 / 网格白 —— 与质量轮 analyze.py 同口径，
     用于确认「按钮对比度/面板占比不回退」。
  2. dropdown 单元（#25313D）连通簇：包围盒、填充数、边框数、中心/四角取色。
     底衬在时四角是方角（边框色 #4A5763 铺满）；底衬移除后圆角切角 → 四角回落为
     背景色，而**中心与四边内侧必须仍是 #25313D**（= dropdown 自身 draw_rounded_rect
     填充完整上墨，否则即回退）。
  3. 文字对比度：簇内出现次数最多的底色 vs 非底色中最亮像素（WCAG 2.x）。

用法：python dropdown_ab.py <before.png> <after.png>
"""
import sys
from collections import Counter
from PIL import Image

CLEAR = (14, 20, 26)       # #0E141A 清屏色
PANEL = (22, 30, 38)       # #161E26 面板色
WHITE = (255, 255, 255)    # 网格白
DD_BG = (37, 49, 61)       # #25313D dropdown 可用底（底衬与自身填充同色）
DD_EDGE = (74, 87, 99)     # #4A5763 dropdown 边框
DD_FG = (234, 241, 247)    # #EAF1F7 dropdown 文字/箭头
BTN_BG = (43, 53, 64)      # #2B3540 工具栏按钮底
BTN_FG = (233, 240, 246)   # #E9F0F6 按钮字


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


def count_color(im, target, box=None):
    px = im.load()
    w, h = im.size
    x0, y0, x1, y1 = (0, 0, w, h) if box is None else box
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            if px[x, y][:3] == target:
                n += 1
    return n


def dropdown_clusters(im, min_area=300):
    """#25313D 的 2D 连通分量（BFS）；面积 < min_area 的噪点丢弃。

    2D 分量而不是按列聚类：#25313D 同时被顶部工具栏按钮使用，按列聚类会把
    同列的工具按钮与 dropdown 单元并成一簇（首轮实测踩过）。
    """
    px = im.load()
    w, h = im.size
    seen = [[False] * w for _ in range(h)]
    out = []
    for sy in range(h):
        for sx in range(w):
            if seen[sy][sx] or px[sx, sy][:3] != DD_BG:
                continue
            # BFS
            stack = [(sx, sy)]
            seen[sy][sx] = True
            x0 = x1 = sx
            y0 = y1 = sy
            n = 0
            while stack:
                x, y = stack.pop()
                n += 1
                if x < x0: x0 = x
                if x > x1: x1 = x
                if y < y0: y0 = y
                if y > y1: y1 = y
                for nx, ny in ((x-1, y), (x+1, y), (x, y-1), (x, y+1)):
                    if 0 <= nx < w and 0 <= ny < h and not seen[ny][nx] \
                            and px[nx, ny][:3] == DD_BG:
                        seen[ny][nx] = True
                        stack.append((nx, ny))
            if n >= min_area:
                out.append((x0, y0, x1, y1, n))
    return out


def analyze_dropdown(im, label):
    print(f"-- dropdown/暗底 #25313D 连通分量（{label}）")
    px = im.load()
    for (x0, y0, x1, y1, n_bg) in dropdown_clusters(im):
        n_edge = 0
        cnt = Counter()
        brightest = None   # (lum, color)
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                c = px[x, y][:3]
                cnt[c] += 1
                if c == DD_EDGE:
                    n_edge += 1
                if c not in (DD_BG, DD_EDGE, WHITE):
                    lm = rel_lum(c)
                    if brightest is None or lm > brightest[0]:
                        brightest = (lm, c)
        area = (x1 - x0 + 1) * (y1 - y0 + 1)
        mode_c = cnt.most_common(1)[0][0]
        text_c = brightest[1] if brightest else None
        cr = contrast(mode_c, text_c) if text_c else float("nan")
        cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
        corners = [px[x0, y0][:3], px[x1, y0][:3], px[x0, y1][:3], px[x1, y1][:3]]
        print(f"   bbox=({x0},{y0})-({x1},{y1}) area={area} fill25313D={n_bg} "
              f"edge4A5763={n_edge} center={px[cx, cy][:3]} corners={corners} "
              f"mode={mode_c} text={text_c} contrast={cr:.2f}:1")


def analyze(path, label):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    total = w * h
    print(f"== {label}: {path} size={w}x{h}")
    for name, c in (("clear", CLEAR), ("panel", PANEL), ("white", WHITE),
                    ("dropdown_bg", DD_BG), ("btn_bg", BTN_BG)):
        n = count_color(im, c)
        print(f"   {name} {c} = {n} px = {100.0 * n / total:.3f}%")
    # 工具栏条：清屏必须为 0（质量轮同口径）
    n_clear_tb = count_color(im, CLEAR, (966, 740, 1274, 766))
    print(f"   toolbar[966..1274]x[740..766] clear={n_clear_tb}")
    analyze_dropdown(im, label)


def diff_images(a_path, b_path):
    ia = Image.open(a_path).convert("RGB")
    ib = Image.open(b_path).convert("RGB")
    if ia.size != ib.size:
        print(f"!! 尺寸不同：{ia.size} vs {ib.size}，无法逐像素 diff")
        return
    pa, pb = ia.load(), ib.load()
    w, h = ia.size
    changed = []
    moved = Counter()   # (before色, after色) -> 次数
    for y in range(h):
        for x in range(w):
            ca, cb = pa[x, y][:3], pb[x, y][:3]
            if ca != cb:
                changed.append((x, y))
                moved[(ca, cb)] += 1
    print(f"== 逐像素 diff: {len(changed)} px changed = {100.0 * len(changed) / (w * h):.4f}%")
    for (ca, cb), n in moved.most_common(12):
        print(f"   {ca} -> {cb}: {n}")
    # 变化像素的 2D 连通分量定位（确认改动落在哪些 UI 元素上）
    cset = set(changed)
    seen = set()
    comps = []
    for p in changed:
        if p in seen:
            continue
        stack = [p]
        seen.add(p)
        x0 = x1 = p[0]
        y0 = y1 = p[1]
        n = 0
        while stack:
            x, y = stack.pop()
            n += 1
            x0, x1 = min(x0, x), max(x1, x)
            y0, y1 = min(y0, y), max(y1, y)
            for q in ((x-1, y), (x+1, y), (x, y-1), (x, y+1)):
                if q in cset and q not in seen:
                    seen.add(q)
                    stack.append(q)
        comps.append((n, x0, y0, x1, y1))
    comps.sort(reverse=True)
    print(f"-- 变化像素连通分量（{len(comps)} 个，按面积降序前 20）：")
    for (n, x0, y0, x1, y1) in comps[:20]:
        print(f"   n={n} bbox=({x0},{y0})-({x1},{y1})")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    before, after = sys.argv[1], sys.argv[2]
    analyze(before, "BEFORE(底衬在)")
    analyze(after, "AFTER(底衬移除)")
    diff_images(before, after)
