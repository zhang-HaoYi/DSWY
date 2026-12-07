"""深度三维基础设施：针孔内参、深度上下文（空洞填充/框区 3D 盒）与显示灰度映射。

本模块只做**几何与数值变换**，不做任何安全决策（门控的裁定在
``src/postprocess.py`` 第 4 步，本模块只提供可独立复核的测量值）。
把深度相关纯函数从 ``realtime.py`` 拆出来的理由：realtime.py 是单文件实机入口，
采集/模型/循环/显示职责已经很重；深度的「显示映射」与「三维坐标」是可独立复核的
纯数学，拆出后可以不 import torch/ultralytics 就快速跑测试（本模块仅依赖 numpy）。

为什么显示映射必须做百分位拉伸（Bug：深度窗口全蓝）
====================================================
RealSense z16 原始值 × depth_scale 得到的是**米**（典型 0.5~4.0）。旧实现把它直接
clip 到 [0,255] 转 uint8，整屏灰度只有 0~4，``cv2.applyColorMap(COLORMAP_JET)``
把 0 映射成深蓝 —— 于是「深度图像全蓝」。正确做法是：先换算到毫米，再对**有效
像素**取 p2/p98 做线性拉伸到 [1,255]；无效像素（raw==0，深度空洞）恒为 0，
由上色方涂黑（0 在 JET 里是深蓝，不涂黑会把「无数据」显示成「很近」）。
绝对界 [100,10000] mm 防止个别离群值把拉伸区间撑爆（近处 10cm、远处 10m 之外
一律夹取，仍按 1..255 输出）。

为什么需要 ``DepthContext``
==========================
相机坐标系三维坐标 (X,Y,Z) 是「三维打击门控」与传输的数据基础：关键点像素
(u,v) + 该处深度 z 通过针孔模型唯一确定空间点。深度图天然有 0 值空洞（吸光/
反光），直接采样会拿到 0 —— :meth:`DepthContext.z_mm_at` 用逐级扩窗取有效像素
中值填充，全空才返回 None（宁缺毋滥，不伪造深度）。

口径（本模块自述：SDK 惯例换算）
===========================================
``Z_mm = raw × depth_scale × 1000``（SDK 惯例 raw×scale=米，实测 scale≈0.001）；
``depth_scale`` 为 None 时按「raw 即毫米」处理（目录模式 / 未经采集层填充）。
raw == 0 恒为无效（z16 空洞），**不**参与任何统计。

r2 起本模块同时是**三维打击门控**的几何底座：``run_postprocess`` 接受可选
``depth_ctx``（:class:`DepthContext`）后，在相机坐标系毫米域量「关键点到保护区
作物 3D 盒」的距离（:func:`nearest_protected_3d`）；无深度（目录模式）或调用方
不传 ``depth_ctx``（infer.py 与全部既有调用）时回退原 2D 像素域路径、行为不变。
模型前向输入仍只有可见光帧，深度不进 ``preprocess_ndarray`` ——
C8 深度出路三条：3D 门控 / 显示 / 关键点与保护区盒 XYZ（控制台与传输通道条目）。
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any, Sequence

import numpy as np

__all__ = [
    "CameraIntrinsics",
    "Box3D",
    "DepthContext",
    "Nearest3D",
    "nearest_protected_3d",
    "build_depth_context",
    "depth_display_gray",
]

#: 框区 3D 盒的最少有效深度像素数（低于它判深度不可信 → None，宁缺毋滥）
MIN_CROP_VALID_PX: int = 30
#: 显示拉伸的绝对下/上界（mm）：近于 10cm / 远于 10m 一律夹取
DISPLAY_MM_ABS_MIN: float = 100.0
DISPLAY_MM_ABS_MAX: float = 10000.0
#: 空洞填充的窗口边长序列（逐级扩窗，全部无效才放弃）
_HOLE_FILL_WINDOWS: tuple[int, ...] = (3, 5, 7, 9)
#: crop_box3d 统计量（median/p10/p90）子采样的目标样本数上限（见该方法 docstring）
_CROP_STATS_MAX_SAMPLES: int = 50000
#: in_zone 判据的零距容差（与 src/safety.py 的 _EPS 同值同语义）
_ZONE_EPS: float = 1e-9


@dataclass(frozen=True)
class CameraIntrinsics:
    """对齐后彩色流的针孔内参（fx/fy 主点 cx/cy，单位：像素）。

    为什么 ``valid`` 要检查「全部有限且 fx/fy > 0」
    ------------------------------------------------
    NaN/inf 内参会静默污染所有三维坐标（NaN 一路传播，下游看不出来源）；
    fx/fy ≤ 0 在物理上不可能（焦距为负/零），出现即说明内参取错流。
    显式暴露 ``valid`` 让调用方在入口处拒绝，而不是在深处产出垃圾值。
    """

    fx: float
    fy: float
    cx: float
    cy: float

    @property
    def valid(self) -> bool:
        """内参可用于三维换算：四个分量全部有限且 fx/fy > 0。"""
        return (
            math.isfinite(self.fx) and math.isfinite(self.fy)
            and math.isfinite(self.cx) and math.isfinite(self.cy)
            and self.fx > 0.0 and self.fy > 0.0
        )

    def to_xyz(self, u: float, v: float, z_mm: float) -> tuple[float, float, float]:
        """像素 (u,v) + 深度 z(mm) → 相机系三维坐标 (X,Y,Z)，单位 mm。

        针孔模型逆变换：``X=(u-cx)*z/fx``、``Y=(v-cy)*z/fy``、``Z=z``。
        不检查 ``valid``（调用方应在构造 DepthContext 时已保证），
        也不夹 u/v —— 越界像素的三维坐标照样有定义（可能在视野外）。
        """
        return (
            (u - self.cx) * z_mm / self.fx,
            (v - self.cy) * z_mm / self.fy,
            z_mm,
        )


@dataclass(frozen=True)
class Box3D:
    """相机坐标系下轴对齐的三维盒（单位 mm）：横向 [x1,x2]×[y1,y2]、纵深 [z_lo,z_hi]。

    为什么用「盒」而不是单点
    ------------------------
    一个检测框覆盖的是**一片区域**：框内深度有近有远（作物有高度），单点深度
    会把框的真实纵深压成一个值。轴对齐盒把横向范围按框四角在中值深度处的
    针孔投影展开、纵深取框内有效深度的 p10..p90 稳健区间 —— 既不被离群深度
    拉爆，又能表达「这块空间大致在哪」，供后续三维门控做点到盒的距离。
    """

    x1: float
    y1: float
    x2: float
    y2: float
    z_lo: float
    z_hi: float

    def distance_to(self, xyz: tuple[float, float, float]) -> float:
        """点到本盒的欧氏距离（mm）；点在盒内/面上为 0。

        逐分量取「超出边界的量」（盒内为 0），再合成三维距离 ——
        即点到轴对齐盒的最近点距离，等价于到盒表面/内部的最短路径。
        """
        x, y, z = xyz
        dx = max(self.x1 - x, 0.0, x - self.x2)
        dy = max(self.y1 - y, 0.0, y - self.y2)
        dz = max(self.z_lo - z, 0.0, z - self.z_hi)
        return math.hypot(math.hypot(dx, dy), dz)

    def expanded(self, margin_mm: float) -> "Box3D":
        """四向（x/y）与纵深（z）各外扩 margin_mm；负 margin 夹 0（不收缩）。

        负 margin 语义定为「夹 0」而不是允许收缩：调用方传参失误（符号反了）
        时保持原盒比静默收缩更安全，收缩应由调用方显式构造新盒表达。
        """
        m = max(0.0, float(margin_mm))
        return Box3D(
            x1=self.x1 - m, y1=self.y1 - m, x2=self.x2 + m, y2=self.y2 + m,
            z_lo=self.z_lo - m, z_hi=self.z_hi + m,
        )


# ---------------------------------------------------------------------------
# 三维最近保护区（第 4 步三维打击门控的几何助手；postprocess 与 realtime 共用）
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class Nearest3D:
    """一个草种关键点相对全部保护区作物 3D 盒的测量结果（相机系毫米）。

    ★ 语义逐条对齐 :class:`src.safety.NearestProtected`（T11/D1：两个 argmin 独立）
    =====================================================================
    * :attr:`d_box_mm` = ``min`` over boxes of ``d_box`` —— **喂 allowed_offset 的 d**
      （到原始盒的距离，不含 margin）；
    * :attr:`d_zone_mm` = ``min`` over boxes of ``d_zone`` —— in_zone 判据
      （到「盒 + margin」安全区的距离，margin 用**毫米** per-crop 口径）；
    * :attr:`index` = ``argmin(d_box)``、:attr:`zone_index` = ``argmin(d_zone)``
      —— 两个下标各自独立，**允许指向不同的盒**；
    * :attr:`in_zone` = ``d_zone_mm <= 1e-9``（踩进任一安全区 → overlap veto）。

    与 2D 版的差别只在度量域：这里是相机坐标系三维欧氏距离（mm，含纵深 dz），
    2D 是像素域平面距离再乘 ``mm_per_px`` 占位值。
    """

    #: ``argmin(d_box)``：``d`` 来自哪个盒
    index: int
    #: ``argmin(d_zone)``：安全区判定来自哪个盒（可与 :attr:`index` 不同）
    zone_index: int
    #: 到**任一**保护区原始盒的最小距离（毫米）；0 = 已落入某个盒内
    d_box_mm: float
    #: 到**任一**安全区（盒 + margin）的最小距离（毫米）；0 = 已落入某个安全区
    d_zone_mm: float
    #: 是否落入安全区（第 4 步 overlap 判据）= ``d_zone_mm <= 1e-9``
    in_zone: bool


def nearest_protected_3d(
    kp_xyz: Sequence[float],
    volumes: Sequence[Box3D],
    margins_mm: Sequence[float],
) -> Nearest3D | None:
    """点到全部保护区作物 3D 盒的距离（``d_box`` 取全局最小，两个 argmin 独立）。

    Parameters
    ----------
    kp_xyz:
        关键点相机系坐标 ``(X, Y, Z)``（毫米，来自 :meth:`DepthContext.point3d`）。
    volumes:
        各保护区作物框的 3D 盒（:meth:`DepthContext.crop_box3d` 产物，与
        ``margins_mm`` **同序同长**）。
    margins_mm:
        各盒的安全边距（毫米，per-crop 口径 ``SafetyParams.margin_mm_for``；
        **直接用毫米，不经 mm_per_px 占位值**）。

    Returns
    -------
    Nearest3D | None
        ``volumes`` 为空 → None（本帧无保护区盒，不存在距离约束，调用方按
        「无约束」处理）；长度不匹配 → ``ValueError``（显式报错，不静默补齐）。

    ★ 回退由调用方负责：本函数只做测量，「深度空洞 / 框深度不足」等回退规则
    在 :func:`src.postprocess.run_postprocess` 的第 4 步（帧级 / 记录级）判定。
    """
    if not volumes:
        return None
    if len(margins_mm) != len(volumes):
        raise ValueError(
            f"margins_mm 长度 {len(margins_mm)} != volumes 长度 {len(volumes)}"
            "（两序列必须同序同长，margins_mm[i] 对应 volumes[i]）"
        )
    xyz = (float(kp_xyz[0]), float(kp_xyz[1]), float(kp_xyz[2]))
    best_i, best_box = 0, math.inf      # argmin(d_box)：决定喂公式的 d
    best_zone_i, best_zone = 0, math.inf  # argmin(d_zone)：决定 in_zone
    for i, vol in enumerate(volumes):
        d_box = vol.distance_to(xyz)
        d_zone = vol.expanded(float(margins_mm[i])).distance_to(xyz)
        # ★ 两个量各自比较、各自记录下标（T11/D1）；严格 < 保证并列时取先出现的盒。
        if d_box < best_box:
            best_box, best_i = d_box, i
        if d_zone < best_zone:
            best_zone, best_zone_i = d_zone, i
    return Nearest3D(
        index=best_i,
        zone_index=best_zone_i,
        d_box_mm=best_box,
        d_zone_mm=best_zone,
        in_zone=best_zone <= _ZONE_EPS,
    )


class DepthContext:
    """一帧深度 + 内参的三维采样上下文（预计算毫米数组，供逐点/逐框查询）。

    预计算 ``mm`` 而不是每次查询再换算：帧循环里每条杂草记录都要采一次关键点
    深度，逐点再乘 scale 是重复劳动；预计算一次（float32）后查询只是切片取值。
    """

    def __init__(self, intrinsics: CameraIntrinsics, depth: np.ndarray,
                 depth_scale: float | None) -> None:
        """``depth`` 为 uint16 原始 z16 值（raw==0 无效），``depth_scale`` 见模块 docstring。"""
        raw = np.asarray(depth)
        if raw.ndim != 2:
            raise ValueError(f"DepthContext 需要二维深度图，收到 shape={raw.shape}")
        self.intrinsics = intrinsics
        self.depth = raw
        self.depth_scale = depth_scale
        factor = 1.0 if depth_scale is None else float(depth_scale) * 1000.0
        self.mm = raw.astype(np.float32) * np.float32(factor)  # 毫米口径
        self.valid = raw > 0  # z16 的 0 = 空洞/超量程，恒无效

    @property
    def height(self) -> int:
        return int(self.depth.shape[0])

    @property
    def width(self) -> int:
        return int(self.depth.shape[1])

    def z_mm_at(self, u: float, v: float) -> float | None:
        """像素 (u,v) 处的深度（mm）；无效时逐级扩窗取有效像素中值填充，全空 → None。

        为什么用「中值填充」而不是最近邻 / 直接放弃
        --------------------------------------------
        空洞往往是一小片（吸光、反光），最近邻会把洞边缘的噪声深度原样带进来；
        中值对洞内的离群值稳健，且窗口逐级扩大（3×3→9×9）保证在洞不太大时
        总能拿到邻域信息。全部窗口都无有效像素（整块全 0）才返回 None ——
        此时没有任何可观测深度，返回具体数值就是伪造。
        """
        h, w = self.height, self.width
        u0 = int(round(float(u)))
        v0 = int(round(float(v)))
        if not (0 <= u0 < w and 0 <= v0 < h):
            return None  # 像素越界：没有对应观测
        if self.valid[v0, u0]:
            return float(self.mm[v0, u0])
        for size in _HOLE_FILL_WINDOWS:
            half = size // 2
            lo_u, hi_u = max(0, u0 - half), min(w - 1, u0 + half)
            lo_v, hi_v = max(0, v0 - half), min(h - 1, v0 + half)
            win_valid = self.valid[lo_v:hi_v + 1, lo_u:hi_u + 1]
            if not win_valid.any():
                continue
            vals = self.mm[lo_v:hi_v + 1, lo_u:hi_u + 1][win_valid]
            return float(np.median(vals))
        return None

    def point3d(self, u: float, v: float) -> tuple[float, float, float] | None:
        """像素 (u,v) 的相机系三维坐标 (X,Y,Z)（mm）；深度不可用 → None。"""
        z = self.z_mm_at(u, v)
        if z is None:
            return None
        return self.intrinsics.to_xyz(float(u), float(v), z)

    def crop_box3d(self, box_xyxy: Sequence[float]) -> "Box3D | None":
        """检测框（原图像素 xyxy）→ 相机系三维盒；有效深度不足/框出界 → None。

        构造口径
        --------
        * 框先裁剪到图像范围再取像素（出界部分没有观测，不参与统计）；
        * 有效像素（raw>0）≥ 30 才可信，否则 None（z16 无效剔除后的最少有效像素门槛，宁缺毋滥）；
        * 纵深 = 框内有效 mm 的 p10..p90（稳健区间，抗离群）；
        * 横向边界 = 裁剪后框四角在**中值深度 z_c** 处的针孔投影
          （同一深度平面上的框角最能代表该框的横向占位）；
        * 统计量用 2D stride 子采样（样本数 ≤ 50000，见下方注释），有效像素
          **计数**仍用全量 —— median/p10/p90 是稳健统计量，稀疏采样不改语义。
        """
        if not self.intrinsics.valid:
            return None
        x1, y1, x2, y2 = (float(v) for v in box_xyxy)
        h, w = self.height, self.width
        # 像素索引（含端点：floor/ceil 后夹取到图像范围）
        u1, u2 = max(0, int(math.floor(x1))), min(w - 1, int(math.ceil(x2)))
        v1, v2 = max(0, int(math.floor(y1))), min(h - 1, int(math.ceil(y2)))
        if u2 < u1 or v2 < v1:
            return None  # 框完全出界
        patch = self.mm[v1:v2 + 1, u1:u2 + 1]
        patch_valid = self.valid[v1:v2 + 1, u1:u2 + 1]
        n_valid = int(patch_valid.sum())
        if n_valid < MIN_CROP_VALID_PX:
            return None  # 有效深度不足（含「框在图内但整片空洞」）
        # ★ stride 子采样（性能）：实机保护框可达 1860×1940 ≈ 360 万像素，对全量
        #   有效值做 median/p10/p90 会拖垮帧率。三个量都是**稳健统计量**，子采样
        #   只是把样本变稀、不改变其语义；n_valid 门槛仍按全量计（不受采样影响）。
        #   step 自适应使采样后样本数 ≤ 50000：step = ceil(sqrt(n_valid / 50000))。
        step = max(1, int(math.ceil(math.sqrt(n_valid / _CROP_STATS_MAX_SAMPLES))))
        if step > 1:
            vals = patch[::step, ::step][patch_valid[::step, ::step]]
            if vals.size == 0:
                vals = patch[patch_valid]  # 有效像素全落在未采样行列：退回全量兜底
        else:
            vals = patch[patch_valid]
        z_c = float(np.median(vals))
        z_lo = float(np.percentile(vals, 10))
        z_hi = float(np.percentile(vals, 90))
        # 投影角点用裁剪到图像像素中心范围的框（越界部分无观测，不外推）
        px1 = min(max(x1, 0.0), float(w - 1))
        px2 = min(max(x2, 0.0), float(w - 1))
        py1 = min(max(y1, 0.0), float(h - 1))
        py2 = min(max(y2, 0.0), float(h - 1))
        intr = self.intrinsics
        X1, Y1, _ = intr.to_xyz(px1, py1, z_c)
        X2, Y2, _ = intr.to_xyz(px2, py2, z_c)
        return Box3D(x1=X1, y1=Y1, x2=X2, y2=Y2, z_lo=z_lo, z_hi=z_hi)


def build_depth_context(frame: Any) -> DepthContext | None:
    """采集帧 → :class:`DepthContext`；无深度或内参不完整 → None（目录模式常态）。

    只认 ``frame.depth`` / ``frame.depth_fx/fy/cx/cy`` / ``frame.depth_scale``
    这些 Frame 字段（鸭子类型，不 import realtime —— 保持本模块可独立测试）。
    """
    depth = getattr(frame, "depth", None)
    if depth is None:
        return None
    fx = getattr(frame, "depth_fx", None)
    fy = getattr(frame, "depth_fy", None)
    cx = getattr(frame, "depth_cx", None)
    cy = getattr(frame, "depth_cy", None)
    if fx is None or fy is None or cx is None or cy is None:
        return None  # 内参不完整（目录模式 / 老采集填充）
    intr = CameraIntrinsics(fx=float(fx), fy=float(fy), cx=float(cx), cy=float(cy))
    if not intr.valid:
        return None
    return DepthContext(intr, depth, getattr(frame, "depth_scale", None))


def depth_display_gray(depth_u16: np.ndarray, depth_scale: float | None
                       ) -> tuple[np.ndarray, np.ndarray]:
    """深度原始值 → (0..255 灰度, 有效掩码)，供 ``cv2.applyColorMap`` 上色。

    Bug 修复的核心断言：有效像素必须映射到 **[1,255]** 的**有跨度**灰度 ——
    旧实现 ``raw*depth_scale``（≈米）clip 到 0..255 后整屏 0~4，JET 上色全蓝。
    现在按毫米做 p2..p98 百分位拉伸（stride=4 子采样省时间，见模块 docstring），
    0 恒表示「无数据」与有效值 [1,255] 不重叠 —— 上色后调用方按掩码涂黑。
    """
    raw = np.asarray(depth_u16)
    valid = raw > 0
    gray = np.zeros(raw.shape, dtype=np.uint8)
    if not valid.any():
        return gray, valid  # 全空洞：无数据可映射
    factor = 1.0 if depth_scale is None else float(depth_scale) * 1000.0
    mm = raw.astype(np.float32) * np.float32(factor)
    # stride=4 子采样取分位数：显示拉伸不需要全图统计，1/16 采样足够稳
    sample = mm[::4, ::4][valid[::4, ::4]]
    if sample.size == 0:  # 有效像素全落在未采样行/列（极小图兜底）
        sample = mm[valid]
    lo = float(np.clip(np.percentile(sample, 2),
                       DISPLAY_MM_ABS_MIN, DISPLAY_MM_ABS_MAX))
    hi = float(np.clip(np.percentile(sample, 98),
                       DISPLAY_MM_ABS_MIN, DISPLAY_MM_ABS_MAX))
    if hi <= lo:
        hi = lo + 1.0  # 极窄深度分布：保底 1mm 跨度，避免除零
    scaled = 1.0 + np.round((mm - lo) / (hi - lo) * 254.0)
    mapped = np.clip(scaled, 1.0, 255.0).astype(np.uint8)
    gray[valid] = mapped[valid]
    return gray, valid
