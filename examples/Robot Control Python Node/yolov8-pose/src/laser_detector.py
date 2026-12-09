"""红点（激光光点）检测：BGR → LAB a 通道阈值分割 + 形态学开运算 + 连通域质心。

为什么用 LAB a 通道
==================
激光点在彩色图上表现为**唯一的强红色小目标**，中心常常**过曝接近白色**。
RGB/HSV 的红色判据强依赖亮度 Saturation/Value：过曝区 S 掉到接近 0，
红色会被判丢；LAB 的 a 通道是红/绿对立轴（红高、绿低），与明度 L 解耦，
中心过曝仍保持高 a 值 —— 对过曝天然鲁棒，这是选它而非 HSV 的决定性理由。

为什么做形态学开运算
====================
阳光/复杂背景里常有**大面积高红域或零散红噪点**：
* 先腐蚀再膨胀（开运算）能剥离细小的红噪点、断开细红丝，保留成片的紧致光斑；
* 用小核（3x3 / 5x5）即可，保证真光斑几乎不缩、不漏检。

合理性过滤（防大面积高红域误检）
================================
激光点是小目标。开运算只去小噪点，大面积高红域（夕阳、红墙）仍可能整体
留下并被最大连通域选中。因此在连通域层加保守过滤：
* 面积超过 max_area = LASER_MAX_AREA_RATIO * H * W 一律拒绝（大红域几乎必然超限）；
* 宽或高超过 max_span = LASER_MAX_SPAN_RATIO * min(H, W) 一律拒绝（细长红条/红带不是光斑）；
* 填充率 area / (w * h) 低于 LASER_MIN_FILL 一律拒绝（光斑近似圆/方块填充率高；细长红带填充率低）；
* 近似方形（光斑近似圆，宽高比在 [1/LASER_MAX_ASPECT, LASER_MAX_ASPECT] 内）。

面积与跨度上限用占画面比例而非绝对像素，跨分辨率自适应：早期版本用 640x480
下调出的固定上限（面积 400 px、跨度 40 px），在 255x255 小图上含光晕的真光斑
（面积 1295、跨度 44）双双超限被滤掉，只剩墙上的小噪点被误选为光点，导致打偏。
改为相对比例并配合填充率，即可滤掉细长红带而保留含光晕的真光斑。

过滤在选最大之前：若先取最大连通域，背景大红域一定压过真光斑，
大红域被拒就会误判成整帧无目标而漏掉真光斑。过滤之后再取最大，
大红域直接被排除，剩下的都是小光斑候选。参数刻意保守：宁可容下稍大的
真光斑，也不把真目标滤掉；误检兜底交给下游置信度（score = 面积）与现场调参。

本模块只依赖 numpy + cv2，不 import torch / ultralytics，可独立测试。
"""

from __future__ import annotations

import cv2
import numpy as np

__all__ = ["detect_laser"]

#: LAB a 通道红阈值（0..255，128 为中性；典型强红 a > 150）。可调：现场阳光偏红
#: 误检增多就上调（如 165），暗红/弱激光漏检就下调（如 135）。
LASER_A_THRESH: int = 150
#: 开运算核边长（像素，3 或 5；过大可能吃掉小光斑）。
LASER_OPEN_KERNEL: int = 3
#: 连通域最小面积（像素）：低于它视为噪点直接丢弃。
LASER_MIN_AREA: int = 4
#: 连通域最大面积占画面面积比例：超过视为背景红域，跨分辨率自适应。
LASER_MAX_AREA_RATIO: float = 0.03
#: 连通域最大跨度（宽或高）占画面短边比例：细长红带/红边不是光斑，跨分辨率自适应。
LASER_MAX_SPAN_RATIO: float = 0.25
#: 连通域最小填充率 area / (w * h)：光斑近似圆/方块填充率高，细长红带填充率低。
LASER_MIN_FILL: float = 0.45
#: 连通域宽高比上限：光斑近似圆，宽/高落在 [1/LASER_MAX_ASPECT, LASER_MAX_ASPECT]。
LASER_MAX_ASPECT: float = 2.5


def detect_laser(bgr: np.ndarray) -> tuple[float, float, float] | None:
    """检测彩色图中唯一的红色激光点，返回 (u, v, score)；无目标返回 None。

    Parameters
    ----------
    bgr:
        uint8 BGR 三通道 ndarray（HWC，OpenCV 原生顺序）。非 uint8 / 通道数不对
        返回 None（调用方按「未检测到」处理，不抛异常打断帧循环）。

    Returns
    -------
    tuple[float, float, float] | None
        ``(u, v, score)``：u/v 为连通域质心（原图像素坐标，float），score 为
        连通域面积（像素数，供下游置信度/稳定性判断）；未检测到返回 None。

    流程：BGR → cv2.COLOR_BGR2LAB → a 通道 → 阈值 a > LASER_A_THRESH →
    形态学开运算（erode → dilate） → connectedComponentsWithStats →
    对**每个**连通域做面积/跨度/宽高比合理性过滤 → 在合格候选里取面积最大者 →
    质心定位。640x480 全分辨率下 numpy+cv2 耗时约 1~2 ms（无降采样，精度不损失）。
    """
    img = np.asarray(bgr)
    if img.ndim != 3 or img.shape[2] != 3 or img.dtype != np.uint8:
        return None
    if img.shape[0] == 0 or img.shape[1] == 0:
        return None

    img_h, img_w = img.shape[:2]
    max_area = LASER_MAX_AREA_RATIO * img_h * img_w
    max_span = LASER_MAX_SPAN_RATIO * min(img_h, img_w)

    a_channel = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)[:, :, 1]
    mask = (a_channel > LASER_A_THRESH).astype(np.uint8)
    if not mask.any():
        return None

    kernel = np.ones((LASER_OPEN_KERNEL, LASER_OPEN_KERNEL), dtype=np.uint8)
    mask = cv2.dilate(cv2.erode(mask, kernel), kernel)
    if not mask.any():
        return None

    n_labels, _labels, stats, centroids = cv2.connectedComponentsWithStats(mask, connectivity=8)
    if n_labels <= 1:
        return None

    # 跳过 label 0（背景）。★ 先在**全部**连通域里做合理性过滤，再取最大：
    # 背景大面积高红域（夕阳/红墙）一定比真光斑大，若先取最大再过滤就会把
    # 「大红域被拒」误判成「整帧无目标」，漏掉真正的小光斑。过滤后剩下的
    # 都是小且近似圆的光斑候选，取其中面积最大的一个（score = 面积）。
    best_label: int | None = None
    best_area = 0
    for label in range(1, n_labels):
        area = int(stats[label, cv2.CC_STAT_AREA])
        width = int(stats[label, cv2.CC_STAT_WIDTH])
        height = int(stats[label, cv2.CC_STAT_HEIGHT])
        if area < LASER_MIN_AREA or area > max_area:
            continue
        if width > max_span or height > max_span:
            continue
        fill = area / (width * height)
        if fill < LASER_MIN_FILL:
            continue
        if width > height * LASER_MAX_ASPECT or height > width * LASER_MAX_ASPECT:
            continue
        if area > best_area:
            best_label, best_area = label, area
    if best_label is None:
        return None

    u, v = (float(x) for x in centroids[best_label])
    return (u, v, float(best_area))
