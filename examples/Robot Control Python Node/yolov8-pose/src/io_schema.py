"""推理侧结构化输出的**数据契约**（哲学文档第六节的全部条目）。

为什么需要这个模块
==================
控制侧要按固定字段消费识别侧输出（``vision_pass`` / ``allowed_offset`` /
``priority`` / ``veto_reason``），而本项目有 **PyTorch 与 ONNX 两条推理后端**。
两条后端若各自拼一遍字典，字段名/类型/缺省值迟早会分叉，控制侧就成了「猜字段」。
因此**只有这里定义输出形状**：两个后端都必须产出 :class:`FrameDocument`，
序列化后的**结构签名**（键集合 + 类型，见 :func:`structure_signature`）必须完全一致。

责任边界（C4，必读）
====================
哲学文档第 66-88 行把硬门槛分三层。本模块只承载**第一层（识别侧）**的证据：

* 本模块**不产出** ``fire_allowed``，也**不做任何推断**；
* 最终激光触发许可由**控制侧**独立判定：
  ``fire_allowed = vision_pass && control_safety_check && hardware_interlock``；
* 因此 :class:`FrameDocument` 里保留 ``fire_allowed`` 字段但**恒为 None**，
  并随行携带 ``fire_allowed_owner="control_side"`` 与说明文字 —— 目的是让下游
  一眼看到「这个字段不归识别侧」，而不是默默缺席被人误当默认 True/False。

字段清单（哲学文档第 113-124 行）
================================
===============  ==============================================================
字段              说明
===============  ==============================================================
frame_id          帧标识（字符串，来自文件名或序号）
timestamp         采集时刻（秒；序列输入按 ``nominal_fps`` 递推，见 infer.py）
class_id          类别号，真源 ``src/keypoint_schema.py``
class_conf        类别置信度（该 anchor 上本类 sigmoid 概率）
bbox              框 ``[x1, y1, x2, y2]``，**原图像素**坐标系
kp                主茎基部 ``[x, y]`` 原图像素；**非目标类别恒为 None**
kp_conf           gather 到的本类 vis（sigmoid 概率）
kp_uncertainty    定位不确定性 ``u``（毫米），由 kp_conf 按配置映射
d_to_protected    关键点到**最近保护区作物框**的距离（毫米）；喂 allowed_offset 的 ``d``
allowed_offset    动态允许偏移量（毫米），公式见 ``src/safety.py``
priority          风险分级（整数，越小越危险；负值是 veto / 非目标）
vision_pass       识别侧第一层门控是否放行（**不是**放火许可）
veto_reason       六类之一或 None（枚举见下）
===============  ==============================================================

veto_reason 枚举（哲学文档第 124 行，**六类封闭**，不得增删；T3 改名升版：
``overlap_asparagus`` → ``overlap_protected``，语义泛化为任一保护区作物安全区）
===========================================================
================================  ==========================================
值                                何时产生
================================  ==========================================
``class_ambiguous``               类别置信度低 / 与次优类别差距小（第 2 步）
``kp_out_of_box``                 关键点不在对应检测框内（第 3 步）
``low_kp_conf``                   **草种本 slot** 的 vis 低于阈值（第 3 步）
``overlap_protected``             关键点落入保护区作物安全区（第 4 步）
``too_close``                     allowed_offset < min_tol（第 5 步）
``temporal_unstable``             时序不连续（第 6 步）
================================  ==========================================

★ 契约版本（T3 升版，C5：改名一步到位，不留旧键双写）
====================================================
:data:`CONTRACT_VERSION` = ``"2.0"``，随每帧输出落盘
（``FrameDocument.contract_version``），下游见版本不符应整体拒绝。
相对 v1.0 的破坏性变更（旧键一律**不存在**于 ``to_dict`` 输出）：

* ``d_to_asparagus`` → ``d_to_protected``
* ``nearest_asparagus_index`` → ``nearest_protected_index``
* ``nearest_asparagus_zone_index`` → ``nearest_protected_zone_index``
* 新增 ``nearest_protected_class_id``（argmin(d_box) 命中框的保护区类别 id）
* veto 值 ``overlap_asparagus`` → ``overlap_protected``（枚举仍六类封闭）
* 配置键 ``output.include_asparagus_records`` → ``output.include_protected_records``

数据口径：2026-11 打标 90 张（train 90 全量 / val 18 张 seed=42 抽样，val⊂train，
指标仅作趋势参考；原噪声数据备份于 data_noise/）。
本模块产出的任何数值都不代表模型性能或安全结论（C7）。
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import Any, Final

import src.keypoint_schema as schema

__all__ = [
    # ---- veto 枚举 ----
    "VETO_CLASS_AMBIGUOUS",
    "VETO_KP_OUT_OF_BOX",
    "VETO_LOW_KP_CONF",
    "VETO_OVERLAP_PROTECTED",
    "VETO_TOO_CLOSE",
    "VETO_TEMPORAL_UNSTABLE",
    "VETO_REASONS",
    "VETO_STEP",
    "check_veto_reason",
    # ---- 责任边界 ----
    "CONTROL_SIDE_OWNED_FIELDS",
    "FIRE_ALLOWED_OWNER",
    "FIRE_ALLOWED_NOTE",
    "DATA_NOTE",
    # ---- 契约版本 ----
    "CONTRACT_VERSION",
    # ---- 风险标记 ----
    "RISK_FLAG_BELOW_MIN_TOL",
    # ---- 数据类 ----
    "SchemaError",
    "TargetRecord",
    "FrameDocument",
    "RawModelOutput",
    # ---- 序列化与结构一致性 ----
    "to_dict",
    "from_dict",
    "structure_signature",
    "compare_structure",
]

# ---------------------------------------------------------------------------
# 1. veto_reason 枚举 —— 六类封闭
# ---------------------------------------------------------------------------

#: 类别混淆 / 类别置信度不足（后处理第 2 步：类别条件 gather 时判定）
VETO_CLASS_AMBIGUOUS: Final[str] = "class_ambiguous"
#: 关键点不在对应检测框内（第 3 步）
VETO_KP_OUT_OF_BOX: Final[str] = "kp_out_of_box"
#: 关键点置信度低于阈值（第 3 步；**只对草种本 slot 生效**）
VETO_LOW_KP_CONF: Final[str] = "low_kp_conf"
#: 关键点落入**任一**保护区作物安全区（第 4 步；T3 改名：原 ``overlap_asparagus``）
VETO_OVERLAP_PROTECTED: Final[str] = "overlap_protected"
#: 允许偏移量小于最小容忍值（第 5 步）
VETO_TOO_CLOSE: Final[str] = "too_close"
#: 时序不稳定（第 6 步）
VETO_TEMPORAL_UNSTABLE: Final[str] = "temporal_unstable"

#: 六类合法 veto_reason（顺序 = 管线中出现顺序，用于 veto_reason 主因排序）
VETO_REASONS: Final[tuple[str, ...]] = (
    VETO_CLASS_AMBIGUOUS,
    VETO_KP_OUT_OF_BOX,
    VETO_LOW_KP_CONF,
    VETO_OVERLAP_PROTECTED,
    VETO_TOO_CLOSE,
    VETO_TEMPORAL_UNSTABLE,
)

#: veto_reason -> 管线步骤编号（1..7）。用于把多条 veto 排序成「因果最早的一条」作主因。
VETO_STEP: Final[dict[str, int]] = {
    VETO_CLASS_AMBIGUOUS: 2,
    VETO_KP_OUT_OF_BOX: 3,
    VETO_LOW_KP_CONF: 3,
    VETO_OVERLAP_PROTECTED: 4,
    VETO_TOO_CLOSE: 5,
    VETO_TEMPORAL_UNSTABLE: 6,
}


def check_veto_reason(reason: str | None) -> str | None:
    """校验 veto_reason 属于六类枚举（或 None），返回原值便于链式调用。"""
    if reason is None:
        return None
    if reason not in VETO_REASONS:
        raise SchemaError(f"veto_reason={reason!r} 不在六类枚举内: {VETO_REASONS}")
    return reason


# ---------------------------------------------------------------------------
# 2. 责任边界常量（C4）
# ---------------------------------------------------------------------------

#: 归控制侧所有、**本模块不产出也不推断**的字段。
CONTROL_SIDE_OWNED_FIELDS: Final[tuple[str, ...]] = (
    "fire_allowed",
    "control_safety_check",
    "hardware_interlock",
)

#: ``fire_allowed`` 的责任方标识（写进每一帧的输出里，可被文本检索）。
FIRE_ALLOWED_OWNER: Final[str] = "control_side"

#: ``fire_allowed`` 随行说明。**不得**改成「识别侧已保证安全」这类表述（C4）。
FIRE_ALLOWED_NOTE: Final[str] = (
    "fire_allowed 属控制侧：本模块不产出、不推断；恒为 null。"
    "最终触发许可 = vision_pass && control_safety_check && hardware_interlock，"
    "由控制侧独立判定。识别侧只提供可被独立否决的证据（哲学文档第 66-88 行）。"
)

#: 数据口径声明（C7）：随每帧输出落盘，防止把数值当成性能结论。
#: 字段名 ``DATA_NOTE``（以及 diagnostics 里的 ``noise_data_note``）保留 —— 下游可能读；
#: 只随 2026-11 数据替换更新**值文案**，判据/结构一律不动。
DATA_NOTE: Final[str] = (
    "当前数据口径：2026-11 打标数据 90 张（train 90 全量 / val 18 张 seed=42 抽样，"
    "val⊂train，指标仅作趋势参考）；原噪声数据已整体备份至 data_noise/。"
    "任何数值都不代表模型性能、危险假阳性率或安全结论（C7，哲学文档第 26/33 行）。"
)

#: 识别侧所属门槛层次（哲学文档第 66 行）。
VISION_LAYER_NOTE: Final[str] = "识别侧第一层门控（候选生成），不是最终安全门槛"

#: 结构化输出契约版本（T3 升版 ``1.0`` → ``2.0``，见模块文档字符串的破坏性变更清单）。
#: 随每帧 ``FrameDocument.to_dict()`` 落盘；下游发现版本不符应整体拒绝该批输出。
CONTRACT_VERSION: Final[str] = "2.0"

#: ``allowed_offset < min_tol`` 走「标高风险」而非 veto 时的风险标记。
RISK_FLAG_BELOW_MIN_TOL: Final[str] = "high_risk_below_min_tol"


class SchemaError(ValueError):
    """结构化输出违反本模块定义的数据契约。"""


# ---------------------------------------------------------------------------
# 3. PyTorch / ONNX 两后端的**唯一**交接格式
# ---------------------------------------------------------------------------
@dataclass
class RawModelOutput:
    """后端前向的原始输出 + 预处理元信息（两个后端都必须产出这一份）。

    ONNX 与 PyTorch 的前向图**同构**（T7 实测：单输出 ``(1, 17, 8400)``，
    rows = 4 box + 4 cls + 9 kpt），因此后端差异到这一层就结束：
    下游 :func:`src.postprocess.run_postprocess` 只看这个对象，不关心是谁算的。

    Attributes
    ----------
    pred:
        ``(rows, anchors)`` float32，**已去掉 batch 维**。行布局：
        ``0:4`` = box ``cx, cy, w, h``（letterbox 像素）、
        ``4:4+nc`` = 各类 sigmoid 概率、``4+nc:`` = kpt 共 ``nk`` 行，
        每 ``KEYPOINT_DIM`` 行一组 ``(x, y, vis)``。
        **不参与序列化**（体积大且无复用价值）。
    backend:
        ``"torch"`` / ``"onnx"``，仅用于日志与追溯，**不参与任何计算分支**。
    nc, nk:
        类别数与关键点通道数（= ``NUM_KEYPOINTS * KEYPOINT_DIM``）。
    kpt_offset:
        kpt 段起始行 = ``4 + nc``。
    imgsz:
        网络输入边长（本项目 640）。
    orig_hw:
        原图 ``(h, w)``，用于把 letterbox 坐标反算回原图像素。
    ratio, pad:
        letterbox 缩放比例与左上补边 ``(dw, dh)``（像素）。
    """

    pred: Any
    backend: str
    nc: int
    nk: int
    kpt_offset: int
    imgsz: int
    orig_hw: tuple[int, int]
    ratio: float
    pad: tuple[float, float]

    @property
    def rows(self) -> int:
        """合并张量的行数（4 box + nc cls + nk kpt）。"""
        return 4 + self.nc + self.nk

    @property
    def num_anchors(self) -> int:
        """锚点数（8400 = 80²+40²+20²）。"""
        shape = getattr(self.pred, "shape", None)
        if shape is None or len(shape) != 2:
            raise SchemaError(f"pred 必须是 (rows, anchors) 二维，实际 shape={shape}")
        return int(shape[1])

    def check(self) -> "RawModelOutput":
        """静态自检：行数/通道数必须与 schema 一致，否则调用方立刻失败。"""
        want_nk = schema.NUM_KEYPOINTS * schema.KEYPOINT_DIM
        if int(self.nk) != want_nk:
            raise SchemaError(f"nk={self.nk} != schema 定义的 {want_nk}（关键点通道被裁剪？）")
        if int(self.nc) != schema.NUM_CLASSES:
            raise SchemaError(
                f"nc={self.nc} != schema 定义的 {schema.NUM_CLASSES}（类别表与模型不一致）"
            )
        if int(self.kpt_offset) != 4 + int(self.nc):
            raise SchemaError(f"kpt_offset={self.kpt_offset} != 4+nc={4 + int(self.nc)}")
        shape = getattr(self.pred, "shape", None)
        if shape is None or len(shape) != 2 or int(shape[0]) != int(self.rows):
            raise SchemaError(f"pred shape={shape} 与 rows={self.rows} 不符")
        return self


# ---------------------------------------------------------------------------
# 4. 单目标记录
# ---------------------------------------------------------------------------
@dataclass
class TargetRecord:
    """一个候选目标（或一个芦笋证据记录）的结构化输出。

    字段顺序与哲学文档第六节一致；前 13 个是文档要求的，后面是**可追溯性扩展**
    （让质量轮/控制侧能复核每一步的判定依据，而不必信任一句 vision_pass）。

    关键不变量（:meth:`__post_init__` 强制，违反直接抛异常）
    ------------------------------------------------------
    1. ``veto_reason`` 必须是六类之一或 None；
    2. **``kp is None`` 当且仅当该类别无关键点**（芦笋）—— 这是「芦笋零关键点」
       硬门控在数据契约层的落点：任何给芦笋塞关键点的代码路径都会在这里炸；
    3. ``vision_pass`` 只可能为 True 时 ``veto_reasons`` 为空且 ``is_target`` 为 True。
    """

    # ---- 哲学文档第六节：必需字段 ----
    frame_id: str
    timestamp: float
    class_id: int
    class_conf: float
    bbox: list[float]
    kp: list[float] | None
    kp_conf: float | None
    kp_uncertainty: float | None
    #: 关键点到**最近保护区作物框**的距离（毫米，喂 ``allowed_offset`` 的 ``d``）；
    #: ``None`` = 本帧无保护区作物框。T3 改名（原 ``d_to_asparagus``）。
    d_to_protected: float | None
    allowed_offset: float | None
    priority: int
    vision_pass: bool
    veto_reason: str | None

    # ---- 可追溯性扩展（不替代上面任何一个字段）----
    #: 全部触发的 veto（按管线顺序）；``veto_reason`` 是其中最早的一条。
    veto_reasons: list[str] = field(default_factory=list)
    #: 类别名（来自 schema，方便人工核对；不得反向用作类别真源）。
    class_name: str = ""
    #: 该类别占用的关键点 slot；芦笋为 None（**按 class 的硬门控依据**）。
    kp_slot: int | None = None
    #: 该 anchor 上本类的 sigmoid 概率与次优类别的差值（类别混淆依据）。
    class_margin: float = 0.0
    class_runner_up_conf: float = 0.0
    #: 关键点是否落在自己的检测框内（框滤结果，None = 无关键点）。
    kp_in_box: bool | None = None
    #: 关键点是否落在**其他目标框**（别的草种候选）内（降权依据，None = 无关键点）。
    kp_in_other_box: bool | None = None
    #: 关键点是否落在**保护区作物**（芦笋等 ``is_target=False`` 的框）内。
    #:
    #: ★ 与 :attr:`kp_in_other_box` **分开记录**（T11/D3）：前者是「跨到另一株草」，
    #: 后者是「落到不能打的目标上」，语义严重程度不同，混在一个布尔里会让控制侧
    #: 无法区分。修复前这一步跳过所有 ``not other.is_target`` 的框，于是关键点
    #: 落在保护区作物框里时本字段恒为 False（实测），该独立信号形同虚设。
    kp_in_protected_box: bool | None = None
    #: 本记录是否候选目标（芦笋证据记录为 False）。
    is_target: bool = True
    #: 风险标记（``allowed_offset < min_tol`` 走「标高风险」模式时置位）。
    risk_flag: str | None = None
    #: 第 4 步使用的安全区几何（rect / ellipse；无关键点时为 None）。
    safety_geometry: str | None = None
    #: 时序：本条观测在连续帧里被看到的总帧数。
    temporal_frames_seen: int = 0
    #: 时序门控的显式豁免项（如单帧输入时的 ``temporal_single_frame_exempt``）。
    temporal_exemptions: list[str] = field(default_factory=list)
    #: ``argmin(d_box)``：喂 ``allowed_offset`` 的 ``d`` 来自哪个保护区作物框（-1 = 没有）。
    #: T3 改名（原 ``nearest_asparagus_index``）。
    nearest_protected_index: int = -1
    #: ``argmin(d_zone)``：``in_zone``（安全区 overlap 判据）来自哪个框（-1 = 没有）。
    #:
    #: ★ 与 :attr:`nearest_protected_index` **允许不同**（T11/D1）：``d`` 取的是
    #: 「所有框里最小的 ``d_box``」，而 ``in_zone`` 取的是「所有框里最小的 ``d_zone``」，
    #: 两个 ``argmin`` 不保证落在同一个框上（实测分歧率 rect 6.03% / ellipse 5.05%）。
    #: T3 改名（原 ``nearest_asparagus_zone_index``）。
    nearest_protected_zone_index: int = -1
    #: ★ :attr:`nearest_protected_index` 命中框的保护区作物 class_id
    #: （``None`` = 本帧无保护区作物框）。第 4 步填充；veto 消息据此写明
    #: 「踩中的是哪个作物」（多保护作物下 ``overlap_protected`` 不再隐含芦笋）。
    nearest_protected_class_id: int | None = None
    #: 原始 anchor 下标（便于回到 pred 张量逐值复核）。
    raw_index: int = -1

    def __post_init__(self) -> None:
        self.class_id = schema.check_class_id(int(self.class_id))
        if not self.class_name:
            self.class_name = schema.class_name(self.class_id)
        self.kp_slot = schema.keypoint_slot(self.class_id)
        check_veto_reason(self.veto_reason)
        for r in self.veto_reasons:
            check_veto_reason(r)
        if self.is_target and not schema.has_keypoints(self.class_id):
            raise SchemaError(
                f"类别 {self.class_id}（{self.class_name}）不回归关键点，不能作为候选目标"
            )
        # ★ 不变量 2：芦笋（无关键点类别）**必须** kp/kp_conf/kp_uncertainty 全 None。
        if schema.has_keypoints(self.class_id):
            if self.kp is None:
                raise SchemaError(
                    f"类别 {self.class_id}（{self.class_name}）有关键点，kp 不应为 None；"
                    "低置信度要 veto 而不是丢点（保留证据）"
                )
        else:
            if self.kp is not None or self.kp_conf is not None or self.kp_uncertainty is not None:
                raise SchemaError(
                    f"类别 {self.class_id}（{self.class_name}）不回归关键点，"
                    f"kp/kp_conf/kp_uncertainty 必须全 None，收到 "
                    f"kp={self.kp!r} kp_conf={self.kp_conf!r} u={self.kp_uncertainty!r}"
                )
        if self.vision_pass and (self.veto_reasons or not self.is_target):
            raise SchemaError(
                f"vision_pass=True 与 veto_reasons={self.veto_reasons} / is_target={self.is_target} 冲突"
            )
        if len(self.bbox) != 4:
            raise SchemaError(f"bbox 必须是 4 个元素，收到 {self.bbox!r}")
        if self.kp is not None and len(self.kp) != 2:
            raise SchemaError(f"kp 必须是 2 个元素（x, y），收到 {self.kp!r}")

    # -- 序列化 ------------------------------------------------------------
    def to_dict(self) -> dict[str, Any]:
        """转成可 JSON 序列化的 dict（浮点一律转 Python float，杜绝 np.float32）。"""
        return {
            "frame_id": str(self.frame_id),
            "timestamp": _f(self.timestamp),
            "class_id": int(self.class_id),
            "class_name": str(self.class_name),
            "class_conf": _f(self.class_conf),
            "class_margin": _f(self.class_margin),
            "class_runner_up_conf": _f(self.class_runner_up_conf),
            "bbox": [_f(v) for v in self.bbox],
            "kp": None if self.kp is None else [_f(v) for v in self.kp],
            "kp_conf": _f(self.kp_conf),
            "kp_uncertainty": _f(self.kp_uncertainty),
            "kp_slot": None if self.kp_slot is None else int(self.kp_slot),
            "kp_in_box": _b(self.kp_in_box),
            "kp_in_other_box": _b(self.kp_in_other_box),
            "kp_in_protected_box": _b(self.kp_in_protected_box),
            "d_to_protected": _f(self.d_to_protected),
            "nearest_protected_index": int(self.nearest_protected_index),
            "nearest_protected_zone_index": int(self.nearest_protected_zone_index),
            "nearest_protected_class_id": (
                None if self.nearest_protected_class_id is None else int(self.nearest_protected_class_id)
            ),
            "allowed_offset": _f(self.allowed_offset),
            "priority": int(self.priority),
            "is_target": bool(self.is_target),
            "vision_pass": bool(self.vision_pass),
            "veto_reason": self.veto_reason,
            "veto_reasons": [str(r) for r in self.veto_reasons],
            "risk_flag": self.risk_flag,
            "safety_geometry": self.safety_geometry,
            "temporal_frames_seen": int(self.temporal_frames_seen),
            "temporal_exemptions": [str(e) for e in self.temporal_exemptions],
            "raw_index": int(self.raw_index),
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "TargetRecord":
        """从 :meth:`to_dict` 的结果还原（未知键报错，不静默吞掉）。"""
        known = set(cls.__dataclass_fields__)  # type: ignore[attr-defined]
        unknown = set(data) - known
        if unknown:
            raise SchemaError(f"TargetRecord 不认识的键: {sorted(unknown)}")
        kwargs: dict[str, Any] = {}
        for key in known:
            if key not in data:
                continue
            val = data[key]
            if key in ("class_id", "priority", "nearest_protected_index",
                       "nearest_protected_zone_index", "raw_index",
                       "temporal_frames_seen"):
                kwargs[key] = int(val)
            elif key in ("vision_pass", "is_target"):
                kwargs[key] = bool(val)
            elif key == "kp_slot":
                kwargs[key] = None if val is None else int(val)
            elif key == "nearest_protected_class_id":
                kwargs[key] = None if val is None else int(val)
            elif key in ("kp_in_box", "kp_in_other_box", "kp_in_protected_box"):
                kwargs[key] = None if val is None else bool(val)
            elif key in ("kp", "bbox"):
                kwargs[key] = None if val is None else [float(v) for v in val]
            elif key in ("veto_reasons", "temporal_exemptions"):
                kwargs[key] = [str(v) for v in val]
            else:
                kwargs[key] = val
        return cls(**kwargs)


def _f(v: Any) -> float | None:
    """``None`` 透传，其余转 Python float（并拒绝 NaN/Inf，避免写出非法 JSON）。"""
    if v is None:
        return None
    out = float(v)
    if not math.isfinite(out):
        raise SchemaError(f"输出字段必须是有限浮点数，收到 {v!r}")
    return out


def _b(v: Any) -> bool | None:
    return None if v is None else bool(v)


# ---------------------------------------------------------------------------
# 5. 单帧文档（JSONL 的一行）
# ---------------------------------------------------------------------------
@dataclass
class FrameDocument:
    """一帧的完整输出：元信息 + 记录列表 + 责任边界声明。

    为什么把 ``fire_allowed`` 显式写成 None 而不是省略
    -------------------------------------------------
    省略会让下游 ``doc.get("fire_allowed", True)`` 之类的写法悄悄真值化；
    写成 None 并配 :data:`FIRE_ALLOWED_NOTE`，语义只有一种解释：
    **识别侧没有判定过这件事**（C4）。
    """

    frame_id: str
    timestamp: float
    frame_index: int
    source: str
    backend: str
    weights: str
    image_hw: list[int]
    imgsz: int
    preprocess: dict[str, Any]
    config: dict[str, Any]
    records: list[TargetRecord] = field(default_factory=list)
    diagnostics: dict[str, Any] = field(default_factory=dict)
    #: 结构化输出契约版本（:data:`CONTRACT_VERSION`；T3 起随帧落盘，见模块文档字符串）。
    contract_version: str = CONTRACT_VERSION
    # ---- 责任边界：这三个字段永不产出真值 ----
    fire_allowed: None = None
    fire_allowed_owner: str = FIRE_ALLOWED_OWNER
    fire_allowed_note: str = FIRE_ALLOWED_NOTE
    control_safety_check: None = None
    hardware_interlock: None = None
    vision_layer: str = VISION_LAYER_NOTE
    data_note: str = DATA_NOTE

    def __post_init__(self) -> None:
        for name in CONTROL_SIDE_OWNED_FIELDS:
            if getattr(self, name) is not None:
                raise SchemaError(
                    f"{name} 属控制侧（C4），识别侧不得赋值，收到 {getattr(self, name)!r}"
                )
        if self.fire_allowed_owner != FIRE_ALLOWED_OWNER:
            raise SchemaError(f"fire_allowed_owner 必须是 {FIRE_ALLOWED_OWNER!r}")

    # -- 便捷统计 ----------------------------------------------------------
    @property
    def passed_records(self) -> list[TargetRecord]:
        """``vision_pass=True`` 的记录（**不是**可开火集合，见 C4）。"""
        return [r for r in self.records if r.vision_pass]

    def to_dict(self) -> dict[str, Any]:
        return {
            "frame_id": str(self.frame_id),
            "timestamp": _f(self.timestamp),
            "frame_index": int(self.frame_index),
            "source": str(self.source),
            "backend": str(self.backend),
            "weights": str(self.weights),
            "image_hw": [int(v) for v in self.image_hw],
            "imgsz": int(self.imgsz),
            "preprocess": dict(self.preprocess),
            "config": dict(self.config),
            "n_records": len(self.records),
            "n_targets": sum(1 for r in self.records if r.is_target),
            "n_vision_pass": sum(1 for r in self.records if r.vision_pass),
            "records": [r.to_dict() for r in self.records],
            "diagnostics": dict(self.diagnostics),
            "contract_version": str(self.contract_version),
            "fire_allowed": None,
            "fire_allowed_owner": self.fire_allowed_owner,
            "fire_allowed_note": self.fire_allowed_note,
            "control_safety_check": None,
            "hardware_interlock": None,
            "vision_layer": self.vision_layer,
            "data_note": self.data_note,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "FrameDocument":
        known = set(cls.__dataclass_fields__)  # type: ignore[attr-defined]
        ignored = {"n_records", "n_targets", "n_vision_pass"}
        unknown = set(data) - known - ignored
        if unknown:
            raise SchemaError(f"FrameDocument 不认识的键: {sorted(unknown)}")
        kwargs: dict[str, Any] = {}
        for key in known:
            if key not in data:
                continue
            val = data[key]
            if key == "records":
                kwargs[key] = [TargetRecord.from_dict(r) for r in val]
            elif key == "contract_version":
                kwargs[key] = str(val)
            elif key in ("frame_index", "imgsz"):
                kwargs[key] = int(val)
            elif key == "image_hw":
                kwargs[key] = [int(v) for v in val]
            elif key in CONTROL_SIDE_OWNED_FIELDS:
                kwargs[key] = None  # 恒 None，不还原外部写入的值（C4）
            else:
                kwargs[key] = val
        return cls(**kwargs)


# ---------------------------------------------------------------------------
# 6. 统一序列化入口 + 结构一致性证明工具
# ---------------------------------------------------------------------------
def to_dict(obj: TargetRecord | FrameDocument | dict[str, Any]) -> dict[str, Any]:
    """把记录/帧文档转成 dict（已是 dict 则原样浅拷贝）。"""
    if isinstance(obj, (TargetRecord, FrameDocument)):
        return obj.to_dict()
    if isinstance(obj, dict):
        return dict(obj)
    raise SchemaError(f"无法序列化类型 {type(obj).__name__}")


def from_dict(container: str, data: dict[str, Any]) -> TargetRecord | FrameDocument:
    """按容器名还原（``"record"`` / ``"frame"``）。"""
    if container == "record":
        return TargetRecord.from_dict(data)
    if container == "frame":
        return FrameDocument.from_dict(data)
    raise SchemaError(f"未知容器名 {container!r}（只支持 'record' / 'frame'）")


def structure_signature(obj: Any) -> Any:
    """递归提取「结构签名」：键集合 + 叶子类型名，**忽略具体数值**。

    这是「PyTorch 与 ONNX 两后端产出同一份格式」的判定工具：
    两个后端各自的输出 ``to_dict()`` 后，签名必须**完全相等**（数值允许在容差内不同）。
    列表只取第一个元素签名（同质列表），空列表记作 ``["list", "empty"]``。
    """
    if obj is None:
        return "null"
    if isinstance(obj, bool):
        return "bool"
    if isinstance(obj, int):
        return "int"
    if isinstance(obj, float):
        return "float"
    if isinstance(obj, str):
        return "str"
    if isinstance(obj, dict):
        return {str(k): structure_signature(v) for k, v in sorted(obj.items())}
    if isinstance(obj, (list, tuple)):
        if not obj:
            return ["list", "empty"]
        return ["list", structure_signature(obj[0])]
    raise SchemaError(f"结构签名遇到未知类型 {type(obj).__name__}")


def compare_structure(a: Any, b: Any, path: str = "$") -> list[str]:
    """比较两份结构签名，返回差异描述列表（空 = 结构完全一致）。"""
    diffs: list[str] = []
    sig_a, sig_b = structure_signature(a), structure_signature(b)
    _walk_diff(sig_a, sig_b, path, diffs)
    return diffs


def _walk_diff(a: Any, b: Any, path: str, diffs: list[str]) -> None:
    if type(a) is not type(b):
        diffs.append(f"{path}: 类型不同 {type(a).__name__} vs {type(b).__name__}")
        return
    if isinstance(a, dict):
        only_a, only_b = set(a) - set(b), set(b) - set(a)
        for k in sorted(only_a):
            diffs.append(f"{path}.{k}: 仅左侧存在")
        for k in sorted(only_b):
            diffs.append(f"{path}.{k}: 仅右侧存在")
        for k in sorted(set(a) & set(b)):
            _walk_diff(a[k], b[k], f"{path}.{k}", diffs)
        return
    if isinstance(a, list):
        if a == ["list", "empty"] or b == ["list", "empty"]:
            if a != b:
                diffs.append(f"{path}: 空/非空列表不同 {a} vs {b}")
            return
        _walk_diff(a[1], b[1], f"{path}[]", diffs)
        return
    if a != b:
        diffs.append(f"{path}: {a} vs {b}")


if __name__ == "__main__":  # 人类可读自述
    print(f"veto_reason 六类枚举: {VETO_REASONS}")
    print(f"各类别 kp 是否可为非空: " + ", ".join(
        f"{schema.class_name(c)}={schema.has_keypoints(c)}" for c in schema.CLASS_IDS
    ))
    print(f"控制侧字段（本模块恒 None）: {CONTROL_SIDE_OWNED_FIELDS}")
    demo = TargetRecord(
        frame_id="demo", timestamp=0.0, class_id=schema.CLASS_GRASS_A, class_conf=0.9,
        bbox=[10.0, 10.0, 50.0, 60.0], kp=[30.0, 55.0], kp_conf=0.95, kp_uncertainty=0.5,
        d_to_protected=12.0, allowed_offset=8.0, priority=2, vision_pass=True, veto_reason=None,
    )
    print("示例记录:", demo.to_dict())
    print("结构签名与自身比:", compare_structure(demo.to_dict(), demo.to_dict()) or "一致")
