#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""vis_box_pixel_check.py — 逐像素检查 val 可视化 PNG 的 GT 框（绿）与预测框（红）

替代肉眼判读，只做颜色掩膜/像素统计，不呈现画面内容。两大检查：

  A. 逐样本 PNG（val_epoch_N_s<idx>.png）
     - 提取绿色（GT）与红色（pred）笔画像素 → 8 连通域 → 长行程过滤（剔除 "cls=" 文字）
       → 边界框；
     - 对每个 GT 框计算与所有 pred 框的像素 IoU、最佳者中心偏差（px + 归一化）；
     - 输出每样本明细表。

  B. 拼图 PNG（val_epoch_N.png）
     - compose_grid 几何：N 张 → cols=ceil(sqrt(N)), rows=ceil(N/cols),
       cell_w=W//cols, cell_h=H//rows；
     - 每张样本图 resize 到 cell 后与拼图对应区域做像素比对（MAE + 大偏差占比）；
     - 样本→cell 的对应关系用「全矩阵 MAE 最小匹配」自动求解，不依赖拼图顺序
       （val_idx 每 epoch shuffle，文件名是 dataset idx，与格位无固定对应）。
     - 阈值内 → 拼图 PASS（钉住 offset/scale 正确）。

用法（默认参数对应本仓探针产物）：
  python tests/ai/neural_network/vis_box_pixel_check.py \
      --dir build/_multivis_probe --prefix val_epoch_150

退出码：0 = 结构与拼图检查全过；1 = 任一失败（IoU 过低默认仅告警，
可用 --min-iou 提升为失败）。
"""

import argparse
import glob
import math
import os
import sys
from collections import deque

import numpy as np
from PIL import Image

# ── 颜色掩膜（cv::rectangle 无抗锯齿 → 纯 0,0,255 / 0,255,0）──

def mask_pure_red(arr: np.ndarray) -> np.ndarray:
    r, g, b = arr[..., 0], arr[..., 1], arr[..., 2]
    return (r >= 200) & (g <= 60) & (b <= 60)


def mask_pure_green(arr: np.ndarray) -> np.ndarray:
    r, g, b = arr[..., 0], arr[..., 1], arr[..., 2]
    return (g >= 200) & (r <= 60) & (b <= 60)


# ── 长行程过滤：保留水平或垂直连续同色 ≥ min_run 的像素（框边通过，文字笔画剔除）──

def long_run_filter(mask: np.ndarray, min_run: int) -> np.ndarray:
    h, w = mask.shape
    keep = np.zeros_like(mask)
    # 水平行
    for y in range(h):
        row = mask[y]
        x = 0
        while x < w:
            if row[x]:
                x0 = x
                while x < w and row[x]:
                    x += 1
                if x - x0 >= min_run:
                    keep[y, x0:x] = True
            else:
                x += 1
    # 垂直列
    for x in range(w):
        col = mask[:, x]
        y = 0
        while y < h:
            if col[y]:
                y0 = y
                while y < h and col[y]:
                    y += 1
                if y - y0 >= min_run:
                    keep[y0:y, x] = True
            else:
                y += 1
    return keep & mask


# ── 8 连通域 BFS（只在掩膜像素上走，1024² 规模足够快）──

def connected_boxes(mask: np.ndarray, min_area: int) -> list:
    """返回 [(x1, y1, x2, y2, area), ...]，bbox 含端点像素。"""
    h, w = mask.shape
    visited = np.zeros_like(mask, dtype=bool)
    boxes = []
    ys, xs = np.nonzero(mask)
    for sy, sx in zip(ys, xs):
        if visited[sy, sx]:
            continue
        q = deque([(sy, sx)])
        visited[sy, sx] = True
        min_y = max_y = sy
        min_x = max_x = sx
        area = 0
        while q:
            y, x = q.popleft()
            area += 1
            if y < min_y: min_y = y
            if y > max_y: max_y = y
            if x < min_x: min_x = x
            if x > max_x: max_x = x
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    if dy == 0 and dx == 0:
                        continue
                    ny, nx = y + dy, x + dx
                    if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not visited[ny, nx]:
                        visited[ny, nx] = True
                        q.append((ny, nx))
        if area >= min_area:
            boxes.append((int(min_x), int(min_y), int(max_x), int(max_y), int(area)))
    return boxes


def bbox_iou(a, b) -> float:
    x1 = max(a[0], b[0]); y1 = max(a[1], b[1])
    x2 = min(a[2], b[2]); y2 = min(a[3], b[3])
    if x2 <= x1 or y2 <= y1:
        return 0.0
    inter = (x2 - x1 + 1) * (y2 - y1 + 1)
    area_a = (a[2] - a[0] + 1) * (a[3] - a[1] + 1)
    area_b = (b[2] - b[0] + 1) * (b[3] - b[1] + 1)
    return inter / float(area_a + area_b - inter)


# ── 检查 A：逐样本 GT/pred 像素框 ──
#
# 两段式 GT 提取：
#   段1（常规）：纯绿长行程 → 连通域 → GT 框。pred 与 GT 不重合时绿笔画完整，走此段。
#   段2（回退）：draw 顺序为 GT 先、pred 后 —— 当最佳红框与 GT 重合（IoU 很高）时
#       红笔画会覆盖绿笔画，绿框只剩残迹。此时若「绿色像素存在但滤波后无框」，
#       用绿字（cls 标签，画在 GT 左上角 x1, y1-5）做锚点推断：锚点 = (文字左, 文字下+5)
#       即 GT 左上角；再找锚点附近的红框 → 标注「重合旁证」，不算失败
#       （此情形的数值真值以训练日志 [VAL-VIS] 为准）。

def _text_anchor(raw_green: np.ndarray, min_area: int = 30):
    """从原始绿像素（含文字）推断 GT 左上角锚点。返回 (x1, y1) 或 None。
    文字特征：高度 ≤ 30px 的小连通块（单字形面积小，min_area 取 30）；
    取全部文字块的并集 bbox。GT 残边（高 2px 的长条）也会混入，
    但其位置本就贴着 GT 左上角，锚点偏差 ≤ 框边冗余，不影响 ±30px 邻近匹配。"""
    comps = connected_boxes(raw_green, min_area)
    text_boxes = [c for c in comps if (c[3] - c[1]) <= 30]
    if not text_boxes:
        return None
    x1 = min(c[0] for c in text_boxes)
    y_bot = max(c[3] for c in text_boxes)
    return int(x1), int(y_bot) + 5   # putText 基线在 y1-5 附近


def _border_red_coverage(gt_box, red_mask: np.ndarray, band: int = 3) -> float:
    """GT 框边界带（±band px）内纯红像素占比 —— 红框贴合度（0~1）。"""
    h, w = red_mask.shape
    x1, y1, x2, y2 = gt_box[:4]
    hit = total = 0
    for t in range(max(0, y1 - band), min(h, y2 + band + 1)):
        for x in range(max(0, x1 - band), min(w, x2 + band + 1)):
            on_border = (abs(t - y1) <= band or abs(t - y2) <= band or
                         abs(x - x1) <= band or abs(x - x2) <= band)
            if on_border:
                total += 1
                if red_mask[t, x]:
                    hit += 1
    return hit / float(total) if total else 0.0


def check_samples(paths, min_run, min_area, min_iou) -> bool:
    ok = True
    for p in paths:
        img = np.asarray(Image.open(p).convert("RGB"))
        h, w = img.shape[:2]
        raw_green = mask_pure_green(img)
        gt_mask = long_run_filter(raw_green, min_run)
        pr_mask = long_run_filter(mask_pure_red(img), min_run)
        gts = connected_boxes(gt_mask, min_area)
        preds = connected_boxes(pr_mask, min_area)

        name = os.path.basename(p)
        print(f"\n[样本] {name}  ({w}x{h})  GT框={len(gts)}  pred框={len(preds)}")
        if not gts:
            # 段2 回退：绿字在 → 疑被重合红框覆盖
            if raw_green.sum() == 0:
                print("  !! 未见任何绿色像素（GT 未画？）")
                ok = False
                continue
            anchor = _text_anchor(raw_green)
            if anchor is None:
                print(f"  !! 有绿色像素({int(raw_green.sum())}px)但推不出文字锚点")
                ok = False
                continue
            ax, ay = anchor
            # 匹配判据用「bbox 包含锚点」而非「顶点邻近」：多个 pred 框描边相接时
            # CCL 会合并成一个大连通域，其顶点可能远离 GT 左上角，但锚点必落在其中。
            near = [pr for pr in preds
                    if pr[0] - 10 <= ax <= pr[2] + 10 and pr[1] - 10 <= ay <= pr[3] + 10]
            if near:
                b = near[0]
                print(f"  GT 绿字锚点=({ax},{ay})，绿框笔画疑被重合红框覆盖；"
                      f"锚点旁红框 px=({b[0]},{b[1]})-({b[2]},{b[3]}) "
                      f"→ 重合旁证（数值真值见 [VAL-VIS]）")
                continue   # 不判失败
            print(f"  !! 绿字在（锚点 ({ax},{ay})）但锚点旁无红框且无完整绿框")
            ok = False
            continue
        for gi, g in enumerate(gts):
            best_iou, best = 0.0, None
            for pr in preds:
                v = bbox_iou(g, pr)
                if v > best_iou:
                    best_iou, best = v, pr
            gcx = (g[0] + g[2]) / 2.0
            gcy = (g[1] + g[3]) / 2.0
            cover = _border_red_coverage(g, mask_pure_red(img))
            if best is None:
                print(f"  GT#{gi} px=({g[0]},{g[1]})-({g[2]},{g[3]})  "
                      f"IoU>0 的 pred=0（共 {len(preds)} 个 pred 无一与 GT 相交）  "
                      f"IoU=0.0000  边界红贴合={cover:.3f}")
                ok = False
                continue
            pcx = (best[0] + best[2]) / 2.0
            pcy = (best[1] + best[3]) / 2.0
            dcx, dcy = pcx - gcx, pcy - gcy
            print(f"  GT#{gi} px=({g[0]},{g[1]})-({g[2]},{g[3]}) "
                  f"norm=({g[0]/w:.4f},{g[1]/h:.4f},{g[2]/w:.4f},{g[3]/h:.4f})")
            print(f"    best pred px=({best[0]},{best[1]})-({best[2]},{best[3]})  "
                  f"IoU={best_iou:.4f}  d_center=({dcx:+.1f},{dcy:+.1f})px "
                  f"({dcx/w:+.4f},{dcy/h:+.4f})  边界红贴合={cover:.3f}")
            if best_iou < min_iou:
                print(f"    !! IoU {best_iou:.4f} < 阈值 {min_iou}")
                ok = False
            elif best_iou < 0.3:
                print("    （告警：IoU<0.3，仅提示，不判失败——模型侧数值以 [VAL-VIS] 日志为准）")
        if gts and len(preds) > len(gts):
            print(f"  提示：pred 框数({len(preds)}) > GT 框数({len(gts)})，含低分假框")
    return ok


# ── 检查 B：拼图 vs 逐样本（顺序无关的全矩阵最小 MAE 匹配）──

def check_stitch(stitch_path, sample_paths, mae_max, big_max) -> bool:
    canvas = np.asarray(Image.open(stitch_path).convert("RGB")).astype(np.float32)
    H, W = canvas.shape[:2]
    n = len(sample_paths)
    cols = math.ceil(math.sqrt(n))
    rows = math.ceil(n / cols)
    cell_w, cell_h = W // cols, H // rows
    print(f"\n[拼图] {os.path.basename(stitch_path)} {W}x{H}  n={n}  "
          f"网格 {rows}x{cols}  cell={cell_w}x{cell_h}")

    samples = []
    for p in sample_paths:
        im = Image.open(p).convert("RGB").resize((cell_w, cell_h), Image.BILINEAR)
        samples.append((os.path.basename(p), np.asarray(im).astype(np.float32)))

    # MAE 矩阵：样本 i × 格 (r,c)
    mae = np.zeros((n, rows, cols))
    for i, (_, s) in enumerate(samples):
        for r in range(rows):
            for c in range(cols):
                x0, y0 = c * cell_w, r * cell_h
                region = canvas[y0:y0 + cell_h, x0:x0 + cell_w]
                if region.shape != s.shape:
                    continue
                mae[i, r, c] = float(np.mean(np.abs(region - s)))

    # 贪心全局最小匹配（n 很小，贪心即可；要求双射）
    assign = {}
    used_cells = set()
    for _ in range(n * rows * cols):
        best = None
        for i in range(n):
            if i in assign:
                continue
            for r in range(rows):
                for c in range(cols):
                    if (r, c) in used_cells:
                        continue
                    v = mae[i, r, c]
                    if best is None or v < best[0]:
                        best = (v, i, r, c)
        if best is None:
            break
        v, i, r, c = best
        assign[i] = (r, c, v)
        used_cells.add((r, c))

    ok = True
    for i, (name, s) in enumerate(samples):
        if i not in assign:
            print(f"  !! {name} 未能匹配到任何格")
            ok = False
            continue
        r, c, v = assign[i]
        x0, y0 = c * cell_w, r * cell_h
        region = canvas[y0:y0 + cell_h, x0:x0 + cell_w]
        diff = np.max(np.abs(region - s), axis=2)
        big = float(np.mean(diff > 40))
        status = "PASS" if (v <= mae_max and big <= big_max) else "FAIL"
        if status == "FAIL":
            ok = False
        print(f"  {name} → 格(r={r},c={c})  MAE={v:.2f}  大偏差占比={big:.4f}  [{status}]")
    if len(used_cells) != n:
        print(f"  !! 样本↔格双射不完整（匹配 {len(used_cells)}/{n}）")
        ok = False
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description="逐像素检查 GT/预测框与拼图一致性")
    ap.add_argument("--dir", default="build/_multivis_probe", help="产物目录")
    ap.add_argument("--prefix", default="val_epoch_150", help="文件前缀（不含扩展名）")
    ap.add_argument("--min-run", type=int, default=20, help="长行程过滤阈值(px)")
    ap.add_argument("--min-area", type=int, default=300, help="连通域最小面积(px²)")
    ap.add_argument("--min-iou", type=float, default=0.0,
                    help="GT-best-IoU 失败阈值（0=仅告警不判失败）")
    ap.add_argument("--mae-max", type=float, default=15.0, help="拼图格 MAE 上限")
    ap.add_argument("--big-max", type=float, default=0.06, help="拼图大偏差像素占比上限")
    args = ap.parse_args()

    stitch = os.path.join(args.dir, args.prefix + ".png")
    samples = sorted(glob.glob(os.path.join(args.dir, args.prefix + "_s*.png")))
    if not os.path.isfile(stitch):
        print(f"!! 找不到拼图: {stitch}")
        return 1
    if not samples:
        print(f"!! 找不到逐样本 PNG: {args.dir}/{args.prefix}_s*.png")
        return 1

    print(f"目录: {args.dir}  前缀: {args.prefix}  样本数: {len(samples)}")
    ok_a = check_samples(samples, args.min_run, args.min_area, args.min_iou)
    ok_b = check_stitch(stitch, samples, args.mae_max, args.big_max)

    print(f"\n== 结论: 检查A(GT/pred像素框)={'PASS' if ok_a else 'FAIL'}  "
          f"检查B(拼图一致性)={'PASS' if ok_b else 'FAIL'} ==")
    return 0 if (ok_a and ok_b) else 1


if __name__ == "__main__":
    sys.exit(main())
