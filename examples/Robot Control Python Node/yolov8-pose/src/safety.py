"""保护区作物安全区几何、距离度量与动态允许偏移量 ``allowed_offset``。

本模块只做**几何与算术**，不做任何决策（是否 veto 由 ``src/postprocess.py`` 的第
4/5 步按本模块给出的测量值判定）。这样拆分的理由是让「测量」与「裁定」可分离复核。

★ ``d`` 的语义（T11/D1 修复后，本模块 / ``configs/safety.yaml`` / ``src/postprocess.py``
第 4 步注释三处**逐条一致**）
=============================================================================
``d`` = **所有**保护区作物框里最小的「到原始框的距离」（``min d_box``），
**不是**「某个框（例如 ``d_zone`` 最小那个框）的 ``d_box``」。
``in_zone`` = **任一**框的安全区距离为 0（``min d_zone == 0``）。
两个量各自取全局最小，**允许来自不同的框** —— 修复前用 ``argmin(d_zone)`` 选框却
返回该框的 ``d_box``，会把 ``d`` 系统性高估、把本该 veto 的目标放行（实测
``d=13.8755 → vision_pass=True``，按真实 ``min d_box`` 应 ``d=10.8926 → veto``）。

★ T3 泛化（M2/M3）：最近保护区作物（``nearest_protected``）
==========================================================
框来源从「单芦笋」泛化为「全部保护区作物」（``schema.protected_class_ids()``）；
每个框按**各自作物**的 per-crop ``margin_mm`` / ``ellipse_axis_ratio``
（``configs/safety.yaml::safety_zone.per_crop``，键 = 类别名）算安全区距离。
单作物默认声明下与旧版 ``nearest_asparagus`` 行为逐位一致。

★ 安全区的不变量（T11/D2 修复后，rect 与 ellipse 都必须满足）
==========================================================
**任意落在作物原始框内（含边界）的点，:func:`zone_distance` 返回 0**。
修复前椭圆几何违反它（框宽 > ``2*margin`` 时横向半轴 < 框半宽），实测
250×250 px 框边缘中点被判在区外 1.25 mm、300×180 px 框外 2.50 mm。

责任边界（哲学文档第五节 / C4）
==============================
``margin_mm``（安全边距）、``r_spot_mm``（光斑半径）、``min_tol_mm``（最小允许
偏移量）以及 ``u``（不确定度）的**毫米级标定**归控制/系统安全侧；本模块只提供
「测量值与误差估计」。因此这些值全部来自 ``configs/safety.yaml`` 且在该文件里被
标为控制侧牵头 —— 识别侧不得单方面调松。

为什么必须用几何距离而不是框 IoU（哲学文档第 60/151 行）
========================================================
芦笋苗细长、与杂草框重叠是**常态**：框重叠只说明「在图像上占了同一块区域」，
不代表激光落点离苗有多远。物理上决定是否安全的量是「关键点到保护区作物的**距离**」
与光斑半径的关系。所以：

* 第 1 步 NMS 的 IoU 只用于去重复框，**不参与**任何安全判定；
* 安全区由保护区作物**框本身**（可选外扩 ``margin``）构造，距离按点到几何体的
  **欧氏距离**计算（矩形用轴对齐距离，椭圆用数值最近点）。

``allowed_offset`` 公式（哲学文档第 49-54 行，逐字对应）
=======================================================
::

    allowed_offset = min(max_offset, d - r_spot - margin - u)

===================  ====================================================
符号                 本模块对应
===================  ====================================================
``d``                ``d_mm``：草种关键点到**最近**保护区作物框的几何距离（毫米）
``r_spot``           ``params.r_spot_mm``：激光光斑半径
``margin``           ``params.margin_mm``：安全边距
``u``                ``uncertainty_from_conf()``：由 kp_conf 分段线性映射
``max_offset``       ``params.max_offset_mm``：物理上限
===================  ====================================================

★ 下限**不**截断到 ``min_tol``：若截断，「``allowed_offset < min_tol``」这个判定
就永远为假，哲学文档第 54 行要求的「直接 veto 或标高风险」将无从触发。负值有明确
物理含义 —— 所需偏移已超出可用余量，光斑会压进安全区。若下游需要一个「可用数值」，
可用 :meth:`OffsetResult.allowed_offset_clamped`（= ``max(allowed_offset, min_tol)``）。

本模块的毫米数值依赖占位标定（``mm_per_px``），**不可**用于任何安全结论（C7）。
数据口径：2026-11 打标 90 张（train 90 全量 / val 18 张 seed=42 抽样，val⊂train；
原噪声数据备份于 data_noise/）—— 但**标定仍是占位值**，毫米数值依旧无精度含义。
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Final, Iterable, Sequence

import src.keypoint_schema as schema

__all__ = [
    "SafetyConfigError",
    "load_safety_config",
    "require_section",
    "require_keys",
    "GEOMETRY_RECT",
    "GEOMETRY_ELLIPSE",
    "GEOMETRIES",
    "OFFSET_ACTION_VETO",
    "OFFSET_ACTION_HIGH_RISK",
    "OFFSET_ACTIONS",
    "SafetyParams",
    "OffsetResult",
    "box_xyxy_from_cxcywh",
    "expand_box",
    "asparagus_stem_base",
    "rect_distance",
    "ellipse_distance",
    "zone_distance",
    "NearestProtected",
    "nearest_protected",
    "uncertainty_from_conf",
    "allowed_offset_from_distance",
]

#: 安全区几何：芦笋框外扩 margin 的矩形
GEOMETRY_RECT: Final[str] = "rect"
#: 安全区几何：外扩后的椭圆（贴合细长苗，去掉矩形的对角虚增）
GEOMETRY_ELLIPSE: Final[str] = "ellipse"
GEOMETRIES: Final[tuple[str, ...]] = (GEOMETRY_RECT, GEOMETRY_ELLIPSE)

#: ``allowed_offset < min_tol`` 时识别侧直接 veto
OFFSET_ACTION_VETO: Final[str] = "veto"
#: ``allowed_offset < min_tol`` 时放行但标高风险（priority 强制最低档）
OFFSET_ACTION_HIGH_RISK: Final[str] = "high_risk"
OFFSET_ACTIONS: Final[tuple[str, ...]] = (OFFSET_ACTION_VETO, OFFSET_ACTION_HIGH_RISK)

_EPS: Final[float] = 1e-9


class SafetyConfigError(ValueError):
    """``configs/safety.yaml`` 缺键 / 取值非法。

    **不**在任何地方用内置默认值兜底 —— C5 要求阈值零硬编码：缺键就直接失败，
    而不是悄悄用某个「差不多」的数字继续算安全量。
    """


# ---------------------------------------------------------------------------
# 1. 配置加载与校验
# ---------------------------------------------------------------------------
def load_safety_config(path: str | Path) -> dict[str, Any]:
    """读取 ``configs/safety.yaml``（缺文件即失败，不静默用默认值）。"""
    import yaml

    p = Path(path)
    if not p.is_file():
        raise SafetyConfigError(f"安全配置不存在: {p}（阈值真源，不允许缺省）")
    with p.open("r", encoding="utf-8") as fh:
        cfg = yaml.safe_load(fh) or {}
    if not isinstance(cfg, dict):
        raise SafetyConfigError(f"{p} 顶层必须是映射，实际是 {type(cfg).__name__}")
    return cfg


def require_section(cfg: dict[str, Any], name: str) -> dict[str, Any]:
    """取一个子配置段，缺失或不是映射时抛错。"""
    if name not in cfg:
        raise SafetyConfigError(f"safety.yaml 缺少配置段 {name!r}")
    sec = cfg[name]
    if not isinstance(sec, dict):
        raise SafetyConfigError(f"safety.yaml 的 {name!r} 必须是映射，实际是 {type(sec).__name__}")
    return sec


def require_keys(sec: dict[str, Any], keys: Iterable[str], where: str) -> None:
    """校验一组键都存在（不校验取值范围）。"""
    missing = [k for k in keys if k not in sec]
    if missing:
        raise SafetyConfigError(f"safety.yaml 的 {where} 段缺少键: {missing}")


# ---------------------------------------------------------------------------
# 2. 参数容器
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class SafetyParams:
    """安全区与 ``allowed_offset`` 的全部参数（只从 safety.yaml 构造）。

    单位约定：**对外一律毫米**，内部几何计算用像素；换算只发生在
    :meth:`margin_px` / :meth:`r_spot_px` / ``mm_per_px`` 三处，避免单位漂移。
    """

    #: 像素 -> 毫米（必须来自相机标定；当前是占位值，见 safety.yaml）
    mm_per_px: float
    #: 安全边距（毫米）—— 顶层默认段
    margin_mm: float
    #: 激光光斑半径（毫米）
    r_spot_mm: float
    #: 最小允许偏移（毫米）
    min_tol_mm: float
    #: 最大允许偏移（毫米）
    max_offset_mm: float
    #: 安全区几何
    geometry: str
    #: 椭圆横向半轴 / 纵向半轴 —— 顶层默认段
    ellipse_axis_ratio: float
    #: ``< min_tol`` 时的处置（veto / high_risk）
    below_min_tol_action: str
    #: u 的分段线性锚点（kp_conf 升序）
    u_conf_anchors: tuple[float, ...]
    #: 对应锚点的 u（毫米，非递增）
    u_mm_at_anchors: tuple[float, ...]
    #: per-crop margin 覆盖（键 = 保护区作物**类别名**，来自 safety_zone.per_crop）。
    #: 缺键的作物回落到顶层默认 :attr:`margin_mm`；整段缺省时为空 dict（单作物声明下等价旧版）。
    per_crop_margin_mm: dict[str, float] = field(default_factory=dict)
    #: per-crop 椭圆轴比覆盖（键 = 类别名）。回落规则同上。
    per_crop_axis_ratio: dict[str, float] = field(default_factory=dict)

    # ---- 单位换算 ----
    def margin_mm_for(self, class_name: str) -> float:
        """某保护区作物生效的 margin（毫米）：per_crop 命中用覆盖值，否则顶层默认。

        ★ 键是**类别名**不是 class_id（C6）；作物不在 per_crop 段时回落默认段，
        这是「顶层默认段 + per_crop 覆盖」的语义，不是静默兜底 —— 键存在但取值
        非法在 :meth:`from_config` 已当场拒绝。
        """
        return self.per_crop_margin_mm.get(str(class_name), self.margin_mm)

    def axis_ratio_for(self, class_name: str) -> float:
        """某保护区作物生效的椭圆轴比（per_crop 覆盖优先，否则顶层默认）。"""
        return self.per_crop_axis_ratio.get(str(class_name), self.ellipse_axis_ratio)

    def margin_px_for(self, class_name: str) -> float:
        """某保护区作物生效的 margin（像素，构造安全区用）。"""
        return self.margin_mm_for(class_name) / self.mm_per_px

    @property
    def margin_px(self) -> float:
        """顶层默认 margin（像素）。兼容既有调用点；per-crop 请用 :meth:`margin_px_for`。"""
        return self.margin_mm / self.mm_per_px

    @property
    def r_spot_px(self) -> float:
        """光斑半径换算到像素（仅用于日志核对；公式在毫米域做）。"""
        return self.r_spot_mm / self.mm_per_px

    def to_px(self, mm: float) -> float:
        """毫米 -> 像素。"""
        return float(mm) / self.mm_per_px

    def to_mm(self, px: float) -> float:
        """像素 -> 毫米。"""
        return float(px) * self.mm_per_px

    @classmethod
    def from_config(cls, cfg: dict[str, Any]) -> "SafetyParams":
        """从整份 safety.yaml 构造（缺键/非法值立刻抛 :class:`SafetyConfigError`）。"""
        zone = require_section(cfg, "safety_zone")
        off = require_section(cfg, "offset")
        require_keys(zone, ("geometry", "ellipse_axis_ratio", "margin_mm"), "safety_zone")
        require_keys(
            off,
            ("r_spot_mm", "min_tol_mm", "max_offset_mm", "u_conf_anchors",
             "u_mm_at_anchors", "below_min_tol_action", "mm_per_px"),
            "offset",
        )

        geometry = str(zone["geometry"]).strip().lower()
        if geometry not in GEOMETRIES:
            raise SafetyConfigError(
                f"safety_zone.geometry={zone['geometry']!r} 非法，只允许 {GEOMETRIES}"
            )
        action = str(off["below_min_tol_action"]).strip().lower()
        if action not in OFFSET_ACTIONS:
            raise SafetyConfigError(
                f"offset.below_min_tol_action={off['below_min_tol_action']!r} 非法，只允许 {OFFSET_ACTIONS}"
            )

        axis_ratio = float(zone["ellipse_axis_ratio"])
        if not (0.0 < axis_ratio <= 1.0):
            raise SafetyConfigError(
                f"safety_zone.ellipse_axis_ratio={axis_ratio} 必须在 (0, 1]："
                ">1 会把椭圆横向撑到比框还宽（在框+margin 之外凭空造出安全区），"
                "<=0 会让椭圆退化成一条线"
            )

        mm_per_px = float(off["mm_per_px"])
        if not (mm_per_px > 0.0):
            raise SafetyConfigError(f"offset.mm_per_px={mm_per_px} 必须 > 0")

        margin_mm = float(zone["margin_mm"])
        r_spot = float(off["r_spot_mm"])
        min_tol = float(off["min_tol_mm"])
        max_off = float(off["max_offset_mm"])
        for name, val in (("safety_zone.margin_mm", margin_mm), ("offset.r_spot_mm", r_spot),
                          ("offset.min_tol_mm", min_tol), ("offset.max_offset_mm", max_off)):
            if val < 0.0:
                raise SafetyConfigError(f"{name}={val} 不得为负")
        if not (min_tol <= max_off):
            raise SafetyConfigError(
                f"offset.min_tol_mm={min_tol} > offset.max_offset_mm={max_off}："
                "两个门槛互相矛盾，任何目标都会被判太近"
            )

        anchors_raw: Sequence[Any] = off["u_conf_anchors"]
        us_raw: Sequence[Any] = off["u_mm_at_anchors"]
        anchors = tuple(float(v) for v in anchors_raw)
        us = tuple(float(v) for v in us_raw)
        if len(anchors) != len(us):
            raise SafetyConfigError(
                f"u_conf_anchors 长度 {len(anchors)} != u_mm_at_anchors 长度 {len(us)}"
            )
        if len(anchors) < 2:
            raise SafetyConfigError("u 的映射至少需要 2 个锚点（否则退化成常数，映射就名存实亡）")
        for i in range(1, len(anchors)):
            if not (anchors[i] > anchors[i - 1]):
                raise SafetyConfigError(
                    f"u_conf_anchors 必须严格升序，第 {i} 个 {anchors[i]} <= 前一个 {anchors[i - 1]}"
                )
            if us[i] > us[i - 1] + _EPS:
                raise SafetyConfigError(
                    f"u_mm_at_anchors 必须非递增（置信度越高越不确定越小），"
                    f"第 {i} 个 {us[i]} > 前一个 {us[i - 1]}"
                )
        for i, v in enumerate(us):
            if v <= 0.0:
                raise SafetyConfigError(
                    f"u_mm_at_anchors[{i}]={v} 必须 > 0：u=0 等于宣称关键点没有定位误差（C4）"
                )

        # ---- per_crop 段（C6：顶层默认段保留 + per_crop 只分列 margin_mm/ellipse_axis_ratio）----
        # ★ 缺键/未知键/非法值一律显式报错（SafetyConfigError），不静默兜底。
        #   「缺键」指的是 per_crop 条目内缺 margin_mm 或 ellipse_axis_ratio —— 顶层
        #   默认段缺键仍走上面的 require_keys；per_crop 段**整段缺省**是合法形态
        #   （单作物声明下与旧版逐位等价）。
        per_crop_margin: dict[str, float] = {}
        per_crop_axis: dict[str, float] = {}
        if "per_crop" in zone:
            pc = zone["per_crop"]
            if not isinstance(pc, dict) or not pc:
                raise SafetyConfigError(
                    f"safety_zone.per_crop 必须是非空映射（键=保护区作物名），实际 {pc!r}"
                )
            known = set(schema.PROTECTED_CROPS)
            unknown = sorted(set(pc) - known)
            if unknown:
                raise SafetyConfigError(
                    f"safety_zone.per_crop 含未知作物名 {unknown}：键必须是保护区作物名"
                    f"（当前声明表 = {sorted(known)}；per_crop 键 ⊆ 保护区作物名，C6）"
                )
            for crop_name, sub in pc.items():
                where = f"safety_zone.per_crop.{crop_name}"
                if not isinstance(sub, dict):
                    raise SafetyConfigError(f"{where} 必须是映射，实际 {type(sub).__name__}")
                missing = [k for k in ("margin_mm", "ellipse_axis_ratio") if k not in sub]
                if missing:
                    raise SafetyConfigError(
                        f"{where} 缺少键: {missing}（per_crop 条目必须 margin_mm 与 "
                        "ellipse_axis_ratio 成对出现，C6 显式配置纪律）"
                    )
                extra = sorted(set(sub) - {"margin_mm", "ellipse_axis_ratio"})
                if extra:
                    raise SafetyConfigError(
                        f"{where} 含不允许的键 {extra}（per_crop 只分列 margin_mm/"
                        "ellipse_axis_ratio，其余参数全局共享，C6）"
                    )
                c_margin = float(sub["margin_mm"])
                if c_margin < 0.0:
                    raise SafetyConfigError(f"{where}.margin_mm={c_margin} 不得为负")
                c_ratio = float(sub["ellipse_axis_ratio"])
                if not (0.0 < c_ratio <= 1.0):
                    raise SafetyConfigError(
                        f"{where}.ellipse_axis_ratio={c_ratio} 必须在 (0, 1]（与顶层默认段同一判据）"
                    )
                per_crop_margin[str(crop_name)] = c_margin
                per_crop_axis[str(crop_name)] = c_ratio

        return cls(
            mm_per_px=mm_per_px,
            margin_mm=margin_mm,
            r_spot_mm=r_spot,
            min_tol_mm=min_tol,
            max_offset_mm=max_off,
            geometry=geometry,
            ellipse_axis_ratio=axis_ratio,
            below_min_tol_action=action,
            u_conf_anchors=anchors,
            u_mm_at_anchors=us,
            per_crop_margin_mm=per_crop_margin,
            per_crop_axis_ratio=per_crop_axis,
        )


# ---------------------------------------------------------------------------
# 3. 框几何
# ---------------------------------------------------------------------------
def box_xyxy_from_cxcywh(cx: float, cy: float, w: float, h: float) -> tuple[float, float, float, float]:
    """``cx,cy,w,h`` -> ``x1,y1,x2,y2``（输入单位即输出单位）。"""
    hw, hh = 0.5 * float(w), 0.5 * float(h)
    return (float(cx) - hw, float(cy) - hh, float(cx) + hw, float(cy) + hh)


def expand_box(box: Sequence[float], margin: float) -> tuple[float, float, float, float]:
    """把 ``x1,y1,x2,y2`` 四周各外扩 ``margin``（负值会被夹到 0，不外缩）。"""
    m = max(0.0, float(margin))
    x1, y1, x2, y2 = (float(v) for v in box)
    return (x1 - m, y1 - m, x2 + m, y2 + m)


def asparagus_stem_base(box: Sequence[float]) -> tuple[float, float]:
    """保护区作物的**茎基点估计**：框底边中点。

    保护区作物不回归关键点（C3），所以没有真实主茎点可用。几何上「主茎基部」
    落在框内贴地的一侧，取底边中点是**估计**而非测量 —— 因此它只作为交叉核对量
    （仅进 diagnostics，不进任何记录字段），**不**参与安全判定；安全判定用的是
    到框/安全区的距离（见 :func:`nearest_protected`）。这个区分必须保留，否则
    等于偷偷给保护作物造了一个关键点。
    """
    x1, _, x2, y2 = (float(v) for v in box)
    return (0.5 * (x1 + x2), y2)


# ---------------------------------------------------------------------------
# 4. 点到几何体的距离（像素域）
# ---------------------------------------------------------------------------
def rect_distance(px: float, py: float, box: Sequence[float]) -> float:
    """点到轴对齐矩形的欧氏距离；点在矩形内或边界上返回 0。"""
    x1, y1, x2, y2 = (float(v) for v in box)
    dx = max(x1 - float(px), 0.0, float(px) - x2)
    dy = max(y1 - float(py), 0.0, float(py) - y2)
    return math.hypot(dx, dy)


def ellipse_distance(px: float, py: float, cx: float, cy: float, a: float, b: float) -> float:
    """点到轴对齐椭圆的欧氏距离；点在椭圆内或边界上返回 0。

    ``a``/``b`` 是**半轴**（x 向 / y 向）。椭圆外点的最近距离没有闭式解，这里用
    「角度粗扫 + 三分细化」求参数点到该点的最小距离：

    1. 在 ``[0, 2π)`` 上取 ``_ELLIPSE_SCAN`` 个样本，找出最小值的角度及其两侧邻点；
    2. 在该括号内做三分搜索，迭代 ``_ELLIPSE_REFINE`` 次，精度远高于亚像素。

    为什么不用「沿中心射线到边界的距离」这种更省事的写法：射线距离**大于**真实的
    最近距离（椭圆不是圆），拿它当 ``d`` 会**高估**安全余量 —— 在安全链路里这是
    危险方向的误差，不可接受。

    退化情形（``a`` 或 ``b`` 近似 0）直接按矩形距离处理，避免除零。
    """
    px, py, cx, cy, a, b = float(px), float(py), float(cx), float(cy), float(a), float(b)
    if a <= _EPS or b <= _EPS:
        return rect_distance(px, py, (cx - a, cy - b, cx + a, cy + b))
    # 先判断是否在椭圆内（归一化半径 <= 1）
    nx, ny = (px - cx) / a, (py - cy) / b
    if nx * nx + ny * ny <= 1.0:
        return 0.0

    def sq_dist(theta: float) -> float:
        return (px - cx - a * math.cos(theta)) ** 2 + (py - cy - b * math.sin(theta)) ** 2

    n = _ELLIPSE_SCAN
    step = 2.0 * math.pi / n
    best_i, best_v = 0, sq_dist(0.0)
    for i in range(1, n):
        v = sq_dist(i * step)
        if v < best_v:
            best_i, best_v = i, v
    lo = (best_i - 1) * step
    hi = (best_i + 1) * step
    for _ in range(_ELLIPSE_REFINE):
        m1 = lo + (hi - lo) / 3.0
        m2 = hi - (hi - lo) / 3.0
        if sq_dist(m1) <= sq_dist(m2):
            hi = m2
        else:
            lo = m1
    theta = 0.5 * (lo + hi)
    return math.sqrt(max(0.0, sq_dist(theta)))


#: 椭圆最近点粗扫的角向样本数（1° 分辨率，足以把最小值夹在正确括号内）
_ELLIPSE_SCAN: Final[int] = 360
#: 三分搜索迭代次数（每次把区间缩到 2/3，60 次后区间 < 1e-10 rad）
_ELLIPSE_REFINE: Final[int] = 60


def zone_distance(
    px: float,
    py: float,
    box: Sequence[float],
    margin: float,
    geometry: str,
    axis_ratio: float = 1.0,
) -> float:
    """点到「保护区作物框（可外扩 ``margin``）构成的安全区」的欧氏距离，单位像素。

    * ``geometry="rect"``：把 ``box`` 四边外扩 ``margin`` 后算轴对齐距离；
    * ``geometry="ellipse"``：以框中心为心、半轴取
      ``max(宽/2, (宽/2 + margin) * axis_ratio)``（x 向）与 ``高/2 + margin``（y 向）。

    ★ 不变量（T11/D2 修复后，**两种几何都必须满足**）
    =================================================
    **任意落在作物原始框内（含边界）的点，本函数返回 0**，即 ``in_zone=True``。

    为什么必须钉住这条：安全区是「作物框 + margin」的**外扩**，框本身当然要被覆盖。
    修复前椭圆几何违反了它 —— ``a = (w/2 + margin) * ratio``，当框宽大于
    ``2 * margin``（当前占位 ``margin_mm=10`` → ``margin_px=100``，即框宽 > 200 px）
    时横向半轴会**小于框半宽**，实测 250×250 px 框的边缘中点被判在区外 1.25 mm、
    300×180 px 框边缘外 2.50 mm（复现见 T11 检查点）。这在安全链路里是危险方向的
    误差：作物自己框里的点被判成「离作物很远」。

    落地方式有两层（任一层单独都不够）：
    1. **短路**：先用 :func:`rect_distance` 判「点是否在原始框内」，在框内直接返回 0。
       仅靠「放大半轴」不够：椭圆是内切于外扩矩形的，框的四个角本来就落在椭圆外
       （例如 250×250 框 + 100 px margin，角点归一化半径 1.309 > 1）。
    2. **半轴下限**：椭圆 x 向半轴取 ``max(宽/2, 外扩后 * ratio)``。否则即使框内点
       被短路放行，框外紧邻 1 px 处的距离会从 0 跳到「框半宽 − 半轴」（实测 12.5 px
       = 1.25 mm），形成非单调的空隙。

    ``axis_ratio=1.0`` 时椭圆正好内切于「外扩后的矩形」，此时两者的差别只是
    **矩形在四个对角上多算了面积**（芦笋细长，对角上其实离苗很远）。
    """
    x1, y1, x2, y2 = (float(v) for v in box)
    m = max(0.0, float(margin))
    # ★ 不变量第 1 层：框内点短路（见 docstring）。rect 几何本来也满足，
    #   这里对两种几何统一处理，避免以后改 rect 分支时把不变量弄丢。
    if rect_distance(px, py, box) <= _EPS:
        return 0.0
    if str(geometry).strip().lower() == GEOMETRY_ELLIPSE:
        cx, cy = 0.5 * (x1 + x2), 0.5 * (y1 + y2)
        half_w, half_h = 0.5 * (x2 - x1), 0.5 * (y2 - y1)
        # ★ 不变量第 2 层：半轴不得小于框半轴（y 向 margin >= 0 天然成立）。
        a = max(half_w, (half_w + m) * float(axis_ratio))
        b = half_h + m
        return ellipse_distance(px, py, cx, cy, a, b)
    return rect_distance(px, py, (x1 - m, y1 - m, x2 + m, y2 + m))


# ---------------------------------------------------------------------------
# 5. 最近保护区作物（T3 泛化：nearest_asparagus → nearest_protected）
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class NearestProtected:
    """一个草种关键点相对全部保护区作物目标的测量结果（像素 + 毫米换算系数）。

    ★ 两个下标、两个距离，**允许指向不同的框**（T11/D1 修复的核心）
    =====================================================================
    ``d_zone``（到「框 + margin」安全区的距离）与 ``d_box``（到原始框的距离）
    是两个不同的量，它们的 ``argmin`` 不保证落在同一个框上。实测（随机采样、
    两个保护区框、`margin_mm=10`）：`argmin` 分歧率 rect 6.03% / ellipse 5.05%，
    单次最大高估 ``d`` 达 4.06 mm / 4.89 mm。

    修复前的实现用 ``argmin(d_zone)`` 选框，却返回**那个框**的 ``d_box`` ——
    于是 ``d`` 被系统性高估，``allowed_offset`` 偏大，本该 veto 的目标被放行
    （实测端到端：``d=13.8755 mm → allowed_offset=+2.7755 → vision_pass=True``，
    按真实最小 ``d_box`` 应为 ``d=10.8926 → -0.2074 → veto``）。

    修复后的语义（**每个量各自取所有框上的最小值**，绝不混用）：
    * :attr:`d_box_px` = ``min`` over boxes of ``d_box`` —— **喂 allowed_offset 的 d**；
    * :attr:`d_zone_px` = ``min`` over boxes of ``d_zone`` —— **in_zone 判据**；
    * :attr:`index` = ``argmin(d_box)`` —— ``d`` 来自哪个框；
    * :attr:`zone_index` = ``argmin(d_zone)`` —— 安全区判定来自哪个框。

    ★ T3 泛化：:attr:`class_id` / :attr:`zone_class_id`
    ===================================================
    框来源从「单芦笋」泛化为「全部保护区作物」（``schema.protected_class_ids()``），
    每个框按**各自作物**的 per-crop margin / axis_ratio 算距离。两个 argmin 各自
    携带命中框的保护区类别 id（``None`` = 本帧无保护区框），供 veto 消息与
    ``TargetRecord.protected_class_id`` 记录「是哪个作物踩中的」。
    """

    #: ``argmin(d_box)``：``d``（喂 allowed_offset 的量）来自哪个框；-1 = 本帧无保护区框
    index: int
    #: 到**任一**保护区作物原始框的最小距离；0 = 已落入某个框内（喂公式的 ``d``）
    d_box_px: float | None
    #: 到**任一**安全区（框 + margin）的最小距离；0 = 已落入某个安全区
    d_zone_px: float | None
    #: 到 :attr:`index` 那个框的**茎基点估计**（底边中点）的距离，仅作交叉核对
    d_stem_px: float | None
    #: :attr:`index` 对应的框（x1,y1,x2,y2，像素）
    box: tuple[float, float, float, float] | None
    #: 是否落入安全区（第 4 步的 overlap 判据）= ``min(d_zone) <= eps``
    in_zone: bool
    #: 像素 -> 毫米（来自 safety.yaml 的 offset.mm_per_px）
    mm_per_px: float = 1.0
    #: ``argmin(d_zone)``：安全区判定来自哪个框；-1 = 本帧无保护区框
    zone_index: int = -1
    #: :attr:`zone_index` 对应的框
    zone_box: tuple[float, float, float, float] | None = None
    #: ★ :attr:`index` 命中框的保护区作物 class_id（None = 本帧无保护区框）
    class_id: int | None = None
    #: ★ :attr:`zone_index` 命中框的保护区作物 class_id（None = 本帧无保护区框）
    zone_class_id: int | None = None

    @property
    def index_differs(self) -> bool:
        """``argmin(d_box)`` 与 ``argmin(d_zone)`` 是否指向不同的框。

        为 True 说明「最近的框」与「最先进入安全区的框」不是同一个 —— 这正是
        修复前会把 ``d`` 算错的那类构造，因此单独暴露出来便于诊断与用例断言。
        """
        return self.index != self.zone_index

    @property
    def d_box_mm(self) -> float | None:
        """公式里的 ``d``（到**最近**保护区作物框的距离，毫米）。"""
        return None if self.d_box_px is None else self.d_box_px * self.mm_per_px

    @property
    def d_zone_mm(self) -> float | None:
        """到安全区边缘的距离（毫米）；负值不会出现（0 = 已在区内）。"""
        return None if self.d_zone_px is None else self.d_zone_px * self.mm_per_px

    @property
    def d_stem_mm(self) -> float | None:
        """到茎基点估计的距离（毫米，仅交叉核对）。"""
        return None if self.d_stem_px is None else self.d_stem_px * self.mm_per_px


def nearest_protected(
    kp_xy: Sequence[float],
    protected_boxes: Sequence[Sequence[float]],
    params: SafetyParams,
    *,
    protected_class_ids: Sequence[int] | None = None,
) -> NearestProtected:
    """求草种关键点到全部保护区作物目标的距离（``d`` 取**全局最小** ``d_box``）。

    ★ T3 泛化（M2）：框来源 = 本帧**全部保护区作物**框（不再是单芦笋）。
    ``protected_class_ids`` 与 ``protected_boxes`` **同序**（None 时按全 ``-1``
    填充，仅当你不关心命中类别时才允许省略）；每个框用**各自作物**的
    per-crop margin / axis_ratio 算 ``d_zone``（``d_box`` 不含 margin，与作物无关）。

    返回 ``index=-1`` 且各距离为 ``None`` 表示**本帧没有任何保护区作物框** —— 此时
    不存在距离约束，``allowed_offset`` 取上限 ``max_offset``。这个情形必须能被区分
    出来，不能用「一个很大的距离」冒充（那样以后调参数会把语义搞混）。

    ★ 两个量分别取最小值，**不保证来自同一个框**（T11/D1，详见
    :class:`NearestProtected` 的文档字符串）：

    * ``d_box_px = min(d_box)`` —— 喂 ``allowed_offset`` 公式的 ``d``；
    * ``d_zone_px = min(d_zone)``、``in_zone = (min(d_zone) <= eps)`` —— overlap 判据。

    ★ 关于「``d_box`` 与 ``d_zone`` 只差一个 margin」这一说法
    ======================================================
    修复前此处注释断言「两者只差一个 margin，于是『落入安全区』<=> ``d_box <= margin``，
    两条判据在几何上严格自洽」。**该断言不成立**，实测（T10/T11 采样）：
    ``(d_box - d_zone) == margin`` 的成立比例 **rect 仅 21.38%、ellipse 0.01%**
    （ellipse 在另一组采样下为 0.00%）。原因是外扩后的几何在**对角方向**上最近点
    不是平移关系，ellipse 的两个半轴扩的还不是同一个量。因此这里不再依赖该等式，
    两条判据各算各的。
    """
    px, py = float(kp_xy[0]), float(kp_xy[1])
    if not protected_boxes:
        return NearestProtected(-1, None, None, None, None, False, params.mm_per_px)
    if protected_class_ids is None:
        cid_seq: tuple[int | None, ...] = tuple(None for _ in protected_boxes)
    else:
        if len(protected_class_ids) != len(protected_boxes):
            raise SafetyConfigError(
                f"protected_class_ids 长度 {len(protected_class_ids)} != "
                f"protected_boxes 长度 {len(protected_boxes)}（两序列必须同序同长）"
            )
        cid_seq = tuple(int(c) for c in protected_class_ids)

    best_box_i = -1          # argmin(d_box)：决定 d
    best_box = math.inf      # min(d_box)
    best_box_rect: tuple[float, float, float, float] | None = None
    best_box_cid: int | None = None
    best_stem = math.inf     # 到 best_box_i 那个框的茎基点距离（仅核对）

    best_zone_i = -1         # argmin(d_zone)：决定 in_zone
    best_zone = math.inf     # min(d_zone)
    best_zone_rect: tuple[float, float, float, float] | None = None
    best_zone_cid: int | None = None

    for i, box in enumerate(protected_boxes):
        cid = cid_seq[i]
        crop_name = schema.class_name(cid) if cid is not None else None
        # ★ per-crop 参数（C6）：margin/axis_ratio 按**各自作物**取；
        #   d_box 不含 margin，与作物参数无关，用顶层默认几何即可。
        margin_px_i = params.margin_px_for(crop_name) if crop_name is not None else params.margin_px
        ratio_i = params.axis_ratio_for(crop_name) if crop_name is not None else params.ellipse_axis_ratio
        d_zone = zone_distance(px, py, box, margin_px_i, params.geometry, ratio_i)
        d_box = zone_distance(px, py, box, 0.0, params.geometry, ratio_i)
        # ★ 两个量各自比较、各自记录下标；不许用其中一个的下标去取另一个的值。
        if d_box < best_box:
            best_box, best_box_i = d_box, i
            best_box_rect = tuple(float(v) for v in box)  # type: ignore[assignment]
            best_box_cid = cid
            sx, sy = asparagus_stem_base(box)
            best_stem = math.hypot(px - sx, py - sy)
        if d_zone < best_zone:
            best_zone, best_zone_i = d_zone, i
            best_zone_rect = tuple(float(v) for v in box)  # type: ignore[assignment]
            best_zone_cid = cid
    return NearestProtected(
        index=best_box_i,
        d_box_px=best_box,
        d_zone_px=best_zone,
        d_stem_px=best_stem,
        box=best_box_rect,
        in_zone=best_zone <= _EPS,
        mm_per_px=params.mm_per_px,
        zone_index=best_zone_i,
        zone_box=best_zone_rect,
        class_id=best_box_cid,
        zone_class_id=best_zone_cid,
    )


# ---------------------------------------------------------------------------
# 6. u：关键点置信度 -> 定位不确定性（毫米）
# ---------------------------------------------------------------------------
def uncertainty_from_conf(
    kp_conf: float,
    anchors: Sequence[float],
    u_values: Sequence[float],
) -> float:
    """把关键点置信度（vis，sigmoid 概率）映射成定位不确定性 ``u``（毫米）。

    映射规则（在 ``configs/safety.yaml`` 的 ``offset.u_conf_anchors`` /
    ``u_mm_at_anchors`` 里逐点写死，可调）：

    * 锚点之间做**分段线性插值**；
    * 低于最小锚点 / 高于最大锚点时**夹到端点值**，不做外推 —— 外推在
      ``kp_conf -> 1`` 时会给出负数 u（把公式变成「加余量」），非常危险；
    * 锚点必须升序、u 必须非递增（置信度越高，不确定性越小），由
      :meth:`SafetyParams.from_config` 强制校验。

    ★ ``u`` 最小也不为 0（配置里硬性要求 > 0）：任何单点定位都有误差，
    给 0 等于宣称关键点没有定位误差（C4）。
    """
    if len(anchors) != len(u_values) or len(anchors) < 2:
        raise SafetyConfigError("u 的映射锚点与取值必须等长且至少 2 个")
    conf = float(kp_conf)
    if conf <= anchors[0]:
        return float(u_values[0])
    if conf >= anchors[-1]:
        return float(u_values[-1])
    for i in range(1, len(anchors)):
        if conf <= anchors[i]:
            x0, x1 = float(anchors[i - 1]), float(anchors[i])
            u0, u1 = float(u_values[i - 1]), float(u_values[i])
            span = x1 - x0
            if span <= _EPS:
                return u1
            t = (conf - x0) / span
            return u0 + t * (u1 - u0)
    return float(u_values[-1])


# ---------------------------------------------------------------------------
# 7. allowed_offset
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class OffsetResult:
    """``allowed_offset`` 的计算结果（含每一项中间量，便于逐项复核）。"""

    #: ``d``（毫米）；``None`` = 本帧无任何芦笋框（无距离约束）
    d_mm: float | None
    #: ``r_spot``
    r_spot_mm: float
    #: ``margin``
    margin_mm: float
    #: ``u``（由 kp_conf 映射）
    u_mm: float
    #: ``min(max_offset, d - r_spot - margin - u)``，**下限不截断**
    allowed_offset: float
    #: ``max(allowed_offset, min_tol)``，给需要「可用数值」的下游
    allowed_offset_clamped: float
    #: ``allowed_offset < min_tol``
    below_min_tol: bool
    #: ``< min_tol`` 时的处置（veto / high_risk）
    action: str
    #: 是否因「本帧无芦笋」而取上限
    unbounded: bool


def allowed_offset_from_distance(
    d_mm: float | None,
    kp_conf: float,
    params: SafetyParams,
) -> OffsetResult:
    """按 ``min(max_offset, d - r_spot - margin - u)`` 计算允许偏移量。

    ``d_mm is None``（本帧没有任何芦笋框）时取 ``max_offset``：此时不存在芦笋，
    公式里的距离约束项不成立。**这不等于「安全」** —— 是否真的可以打仍由控制侧
    独立判定（例如芦笋可能在上一帧被看到、或相机视野外还有苗）。
    """
    u_mm = uncertainty_from_conf(kp_conf, params.u_conf_anchors, params.u_mm_at_anchors)
    if d_mm is None:
        raw = params.max_offset_mm
        unbounded = True
    else:
        raw = min(
            params.max_offset_mm,
            float(d_mm) - params.r_spot_mm - params.margin_mm - u_mm,
        )
        unbounded = False
    below = raw < params.min_tol_mm
    return OffsetResult(
        d_mm=None if d_mm is None else float(d_mm),
        r_spot_mm=params.r_spot_mm,
        margin_mm=params.margin_mm,
        u_mm=u_mm,
        allowed_offset=raw,
        allowed_offset_clamped=max(raw, params.min_tol_mm),
        below_min_tol=below,
        action=params.below_min_tol_action,
        unbounded=unbounded,
    )
