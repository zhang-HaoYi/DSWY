"""后处理安全链路 —— **单一入口** :func:`run_postprocess`，七步顺序固定不可调换（C9）。

哲学文档第三节（第 44-59 行）规定的顺序，代码里按编号分段、肉眼可查：

::

    第 1 步  NMS            过滤低分废框                     ph doc:44
    第 2 步  类别条件 gather 按检测类别取对应关键点通道         ph doc:46 / C3
    第 3 步  框滤关键点      不在框内/落在其他框内 → 过滤/降权   ph doc:45
    第 4 步  保护区作物安全区 关键点落入安全区 → 高风险         ph doc:47
    第 5 步  allowed_offset min(max_offset, d-r_spot-margin-u) ph doc:49-54
    第 6 步  时序一致性      连续多帧稳定才进候选（src/temporal.py）ph doc:55
    第 7 步  风险分级        priority + vision_pass + veto_reason  ph doc:56-59

**为什么顺序不可换**（任一步提前或后移都会改变语义）：

* NMS 必须在 gather 之前：不然后处理要为几万个低分 anchor 都去取关键点。
* gather 必须在框滤之前：不先按类别定位到**本类那一个 slot**，框滤会把别的草种的
  点当成本类的点来判「在不在框内」，结论毫无意义（C3）。
* 框滤必须在安全区之前：一个不在自己框里的点没有任何几何可信度，先算安全距离
  只会得到看似精确的垃圾。
* 安全区必须在 allowed_offset 之前：``allowed_offset`` 的 ``d`` 就是安全区几何
  给出的距离，反过来算没有来源。
* allowed_offset 必须在时序之前：时序只负责「这个点在时间上稳不稳」，
  不该因为它稳定就复活一个已经被几何否掉的目标。
* 风险分级必须最后：它要汇总前面六步的全部结论（veto 集合 + allowed_offset）。

★★ 芦笋硬门控（本模块最关键的 6 行代码，第 2 步内）
==================================================
芦笋（``schema.has_keypoints(class_id) == False``）在 gather 之后**无条件**把
``kp / kp_conf / kp_uncertainty`` 置为 ``None``。这是**按 class 的结构性置零**，
不受本模块任何阈值影响，也不经过任何 ``if conf > thr`` 分支。

**禁止改成 vis 阈值方案**（T7 质量轮实测，70 个芦笋预测框 IoU>0.5 / conf>0.25）：

=========================================  =====================================
芦笋 slot0 vis                              median 0.5579 / mean 0.5419 / max 0.8308
芦笋三 slot 池化 n=210                      median 0.326573 / max 0.830841
芦笋 per-box max-over-slots                 min 0.4479 / p05 0.4872 / median 0.5687
草种 193 框 本 slot                         min 0.6493 / p05 0.7096 / median 0.9048
草种 193 框 非本 slot                       median 0.0359 / max 0.1883
通过率 thr=0.5                             芦笋仍 85.7% 通过
通过率 thr=0.6                             芦笋 32.9% 通过
通过率 thr=0.7                             芦笋 5.7% 通过，而草种已跌到 95.9%
=========================================  =====================================

→ **不存在只靠 vis 阈值干净分开芦笋与草种的区间**。阈值挡芦笋要么放走大量芦笋
（危险假阳性），要么误杀大量草种（漏打）。所以必须是结构性置零。
``keypoint_gate.min_kp_conf``（``low_kp_conf`` veto）**只作用于草种且本 slot**，
绝不能用来「顺手挡掉芦笋」。

数据口径：2026-11 打标 90 张（train 90 全量 / val 18 张 seed=42 抽样 val⊂train，
指标仅作趋势参考；原噪声数据备份于 data_noise/）。本模块产出的 priority /
allowed_offset 等数值不代表模型性能或安全结论（C7）。
``fire_allowed`` 归控制侧，本模块不产出、不推断（C4）。
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Final, Sequence

import numpy as np

import src.keypoint_schema as schema
from src import depth3d, io_schema, safety, temporal

__all__ = [
    "PostprocessConfigError",
    "PIPELINE_STEPS",
    "PostprocessParams",
    "FrameInput",
    "Detection",
    "run_postprocess",
    "nms_per_class",
    "box_iou_xyxy",
]

#: 管线七步的名字（顺序即执行顺序；质量轮可据此逐段核对）
PIPELINE_STEPS: Final[tuple[str, ...]] = (
    "nms",
    "class_conditioned_gather",
    "keypoint_in_box_filter",
    "protected_safety_zone",
    "allowed_offset",
    "temporal_consistency",
    "risk_grading",
)


class PostprocessConfigError(ValueError):
    """``configs/safety.yaml`` 的取值非法（缺键由 src/safety.py 负责报错）。"""


# ---------------------------------------------------------------------------
# 0. 参数：一次性从 safety.yaml 构造，逐帧复用
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class PostprocessParams:
    """后处理全部阈值（严格来自 ``configs/safety.yaml``，代码里无任何数字兜底，C5）。"""

    safety: safety.SafetyParams
    temporal: temporal.TemporalParams
    # 第 1 步
    nms_conf: float
    nms_iou: float
    nms_max_det: int
    nms_class_agnostic: bool
    # 第 2 步
    min_class_conf: float
    min_margin: float
    keep_class_evidence: bool
    # 第 3 步
    box_tolerance_px: float
    min_kp_conf: float
    penalize_in_other_box: bool
    # 第 7 步
    offset_tiers_mm: tuple[float, ...]
    in_other_box_penalty: int
    priority_min: int
    priority_max: int
    # 输出
    include_protected_records: bool
    #: 是否还额外写一份 summary.json（JSONL 是接口契约、必写；摘要只是人眼副产品）
    write_summary: bool

    @classmethod
    def from_config(cls, cfg: dict[str, Any]) -> "PostprocessParams":
        """从整份 safety.yaml 构造；缺键/越界立刻抛错（不静默兜底，C5）。"""
        nms = safety.require_section(cfg, "nms")
        safety.require_keys(
            nms, ("conf_threshold", "iou_threshold", "max_det", "class_agnostic"), "nms"
        )
        gate = safety.require_section(cfg, "class_gate")
        safety.require_keys(gate, ("min_class_conf", "min_margin", "keep_as_evidence"), "class_gate")
        kpg = safety.require_section(cfg, "keypoint_gate")
        safety.require_keys(
            kpg, ("box_tolerance_px", "min_kp_conf", "penalize_in_other_box"), "keypoint_gate"
        )
        pri = safety.require_section(cfg, "priority")
        safety.require_keys(
            pri, ("offset_tiers_mm", "in_other_box_penalty", "min_priority", "max_priority"),
            "priority",
        )
        out = safety.require_section(cfg, "output")
        safety.require_keys(out, ("include_protected_records", "write_summary"), "output")

        conf = float(nms["conf_threshold"])
        iou = float(nms["iou_threshold"])
        if not (0.0 <= conf <= 1.0):
            raise PostprocessConfigError(f"nms.conf_threshold={conf} 必须在 [0,1]")
        if not (0.0 <= iou <= 1.0):
            raise PostprocessConfigError(f"nms.iou_threshold={iou} 必须在 [0,1]")
        max_det = int(nms["max_det"])
        if max_det < 0:
            raise PostprocessConfigError(f"nms.max_det={max_det} 不得为负")
        min_class_conf = float(gate["min_class_conf"])
        min_margin = float(gate["min_margin"])
        if not (0.0 <= min_class_conf <= 1.0):
            raise PostprocessConfigError(f"class_gate.min_class_conf={min_class_conf} 必须在 [0,1]")
        if not (0.0 <= min_margin <= 1.0):
            raise PostprocessConfigError(f"class_gate.min_margin={min_margin} 必须在 [0,1]")
        tol = float(kpg["box_tolerance_px"])
        if tol < 0.0:
            raise PostprocessConfigError(f"keypoint_gate.box_tolerance_px={tol} 不得为负")
        min_kp = float(kpg["min_kp_conf"])
        if not (0.0 <= min_kp <= 1.0):
            raise PostprocessConfigError(f"keypoint_gate.min_kp_conf={min_kp} 必须在 [0,1]")
        tiers = tuple(float(v) for v in pri["offset_tiers_mm"])
        if not tiers:
            raise PostprocessConfigError("priority.offset_tiers_mm 不得为空")
        for i in range(1, len(tiers)):
            if not tiers[i] > tiers[i - 1]:
                raise PostprocessConfigError(
                    f"priority.offset_tiers_mm 必须严格升序，第 {i} 个 {tiers[i]} <= 前一个 {tiers[i - 1]}"
                )
        pen = int(pri["in_other_box_penalty"])
        pmin, pmax = int(pri["min_priority"]), int(pri["max_priority"])
        if not (pmin <= pmax):
            raise PostprocessConfigError(f"priority.min_priority={pmin} > max_priority={pmax}")

        return cls(
            safety=safety.SafetyParams.from_config(cfg),
            temporal=temporal.TemporalParams.from_config(cfg),
            nms_conf=conf,
            nms_iou=iou,
            nms_max_det=max_det,
            nms_class_agnostic=bool(nms["class_agnostic"]),
            min_class_conf=min_class_conf,
            min_margin=min_margin,
            keep_class_evidence=bool(gate["keep_as_evidence"]),
            box_tolerance_px=tol,
            min_kp_conf=min_kp,
            penalize_in_other_box=bool(kpg["penalize_in_other_box"]),
            offset_tiers_mm=tiers,
            in_other_box_penalty=pen,
            priority_min=pmin,
            priority_max=pmax,
            include_protected_records=bool(out["include_protected_records"]),
            write_summary=bool(out["write_summary"]),
        )


@dataclass(frozen=True)
class FrameInput:
    """一帧的元信息（与模型输出无关，由 infer.py 填）。"""

    frame_id: str
    timestamp: float
    frame_index: int
    source: str
    weights: str
    config_summary: dict[str, Any] = field(default_factory=dict)


# ---------------------------------------------------------------------------
# 第 1 步用到的小工具
# ---------------------------------------------------------------------------
@dataclass
class Detection:
    """第 1 步 NMS 之后的一个检测框（坐标已换回**原图像素**）。"""

    index: int
    class_id: int
    class_conf: float
    #: ``x1, y1, x2, y2`` 原图像素
    box: tuple[float, float, float, float]
    #: 该 anchor 上全部类别的 sigmoid 概率（类别混淆判定用）
    class_scores: np.ndarray

    @property
    def class_name(self) -> str:
        return schema.class_name(self.class_id)


def box_iou_xyxy(a: Sequence[float], b: Sequence[float]) -> float:
    """两个 ``x1,y1,x2,y2`` 框的 IoU（仅用于去重复框，**不是**安全距离）。"""
    ax1, ay1, ax2, ay2 = (float(v) for v in a)
    bx1, by1, bx2, by2 = (float(v) for v in b)
    iw = min(ax2, bx2) - max(ax1, bx1)
    ih = min(ay2, by2) - max(ay1, by1)
    if iw <= 0.0 or ih <= 0.0:
        return 0.0
    inter = iw * ih
    area_a = max(0.0, ax2 - ax1) * max(0.0, ay2 - ay1)
    area_b = max(0.0, bx2 - bx1) * max(0.0, by2 - by1)
    union = area_a + area_b - inter
    return 0.0 if union <= 0.0 else inter / union


def _nms_single(cands: list[tuple[int, float, tuple[float, float, float, float]]],
                iou_thr: float, max_det: int) -> list[int]:
    """贪心 NMS：按分数降序保留，抑制与已保留框 IoU > 阈值的候选。

    ``cands`` 元素为 ``(anchor_index, score, box_xyxy)``。返回保留下来的 anchor 下标。
    """
    order = sorted(range(len(cands)), key=lambda i: cands[i][1], reverse=True)
    kept: list[int] = []
    while order and (max_det <= 0 or len(kept) < max_det):
        best = order.pop(0)
        kept.append(int(cands[best][0]))
        best_box = cands[best][2]
        order = [i for i in order if box_iou_xyxy(best_box, cands[i][2]) <= iou_thr]
    return kept


def nms_per_class(
    pred: np.ndarray,
    *,
    nc: int,
    kpt_offset: int,
    conf_thr: float,
    iou_thr: float,
    max_det: int,
    class_agnostic: bool,
) -> list[tuple[int, int, float]]:
    """按类别做 NMS，返回 ``(class_id, anchor_index, class_conf)`` 列表。

    语义与 ultralytics 的 ``ops.non_max_suppression`` 一致：对每个类别通道单独取
    ``conf > conf_thr`` 的 anchor，再按类独立 NMS（``class_agnostic=True`` 时把所有
    类别的候选混在一起做）。**同一个 anchor 可能同时以不同类别存活** —— 这不是
    bug，第 2 步的类别边距判定会把这种框判成 ``class_ambiguous``。

    坐标用 letterbox 像素（NMS 只比较相对形状，与坐标域无关）。
    """
    if pred.ndim != 2:
        raise PostprocessConfigError(f"pred 必须是 (rows, anchors) 二维，实际 {pred.shape}")
    boxes = pred[0:4]  # cx, cy, w, h（像素）
    scores = pred[4:4 + nc]  # 各类 sigmoid 概率
    x1 = boxes[0] - boxes[2] * 0.5
    y1 = boxes[1] - boxes[3] * 0.5
    x2 = boxes[0] + boxes[2] * 0.5
    y2 = boxes[1] + boxes[3] * 0.5
    xyxy = np.stack([x1, y1, x2, y2], axis=1)  # (anchors, 4)

    out: list[tuple[int, int, float]] = []
    if class_agnostic:
        best_cls = scores.argmax(axis=0)
        best_score = scores.max(axis=0)
        idx = np.where(best_score > conf_thr)[0]
        cands = [(int(i), float(best_score[i]), tuple(float(v) for v in xyxy[i])) for i in idx]
        for i in _nms_single(cands, iou_thr, max_det):
            cls = int(best_cls[i])
            out.append((cls, i, float(scores[cls, i])))
        return out

    for cls in range(nc):
        s = scores[cls]
        idx = np.where(s > conf_thr)[0]
        if idx.size == 0:
            continue
        cands = [(int(i), float(s[i]), tuple(float(v) for v in xyxy[i])) for i in idx]
        for i in _nms_single(cands, iou_thr, max_det):
            out.append((cls, i, float(s[i])))
    return out


# ---------------------------------------------------------------------------
# ★ 主入口：七步固定顺序
# ---------------------------------------------------------------------------
def run_postprocess(
    raw: io_schema.RawModelOutput,
    params: PostprocessParams,
    frame: FrameInput,
    tracker: temporal.TemporalTracker | None = None,
    *,
    depth_ctx: depth3d.DepthContext | None = None,
) -> io_schema.FrameDocument:
    """执行完整的七步后处理，产出一帧的 :class:`io_schema.FrameDocument`。

    这是**唯一**的后处理入口：PyTorch 与 ONNX 两条后端都调用它，参数只有
    ``raw``（后端无关的原始张量契约）不同（C3 / 「两后端同一管线」验收项）。

    Parameters
    ----------
    raw:
        后端前向输出 + 预处理元信息；:meth:`io_schema.RawModelOutput.check` 会被调用。
    params:
        从 ``configs/safety.yaml`` 构造的阈值集合。
    frame:
        帧元信息（frame_id / timestamp / source / weights 等）。
    tracker:
        序列模式传入 :class:`temporal.TemporalTracker`（调用方负责先
        ``begin_sequence(n)``）；``None`` 时本函数内部按**单帧序列**处理，
        即 ``begin_sequence(1)`` + ``single_frame_policy`` 语义。
    depth_ctx:
        可选的三维深度上下文（:class:`src.depth3d.DepthContext`，realtime.py 用
        ``build_depth_context`` 构造）。提供且**本帧全部**保护区作物框都能构造出
        3D 盒时，第 4 步的打击门控在**相机坐标系（毫米）**里量距离
        （``safety_geometry="box3d"``，不经 ``mm_per_px`` 占位值）；任一框深度
        不足/出界 → **整帧**回退 2D 像素域分支，某条记录关键点深度空洞 →
        **该记录**回退 2D（见第 4 步注释）。``None``（infer.py 与全部既有调用）
        → 恒走原 2D 分支，行为逐位不变。

    Returns
    -------
    io_schema.FrameDocument
        含 ``records``（草种候选 + 芦笋证据记录）与 ``diagnostics``（每步计数）。
        ``fire_allowed`` 恒为 None（属控制侧，C4）。
    """
    raw.check()
    pred = np.asarray(raw.pred, dtype=np.float32)
    if pred.ndim != 2:
        raise PostprocessConfigError(f"pred 必须是二维 (rows, anchors)，实际 {pred.shape}")
    nc = int(raw.nc)
    kpt_offset = int(raw.kpt_offset)
    nk = int(raw.nk)
    diagnostics: dict[str, Any] = {
        "pipeline_steps": list(PIPELINE_STEPS),
        "backend": raw.backend,
        "n_anchors": int(pred.shape[1]),
        "nc": nc,
        "nk": nk,
        "kpt_offset": kpt_offset,
    }

    # =====================================================================
    # 第 1 步：NMS —— 过滤低分废框（哲学文档第 44 行）
    # =====================================================================
    survivors = nms_per_class(
        pred,
        nc=nc,
        kpt_offset=kpt_offset,
        conf_thr=params.nms_conf,
        iou_thr=params.nms_iou,
        max_det=params.nms_max_det,
        class_agnostic=params.nms_class_agnostic,
    )
    diagnostics["step1_nms"] = {
        "n_survivors": len(survivors),
        "conf_threshold": params.nms_conf,
        "iou_threshold": params.nms_iou,
        "class_agnostic": params.nms_class_agnostic,
        "max_det": params.nms_max_det,
    }

    ratio = float(raw.ratio)
    pad_x, pad_y = float(raw.pad[0]), float(raw.pad[1])
    orig_h, orig_w = int(raw.orig_hw[0]), int(raw.orig_hw[1])

    def to_orig_xy(x: float, y: float) -> tuple[float, float]:
        """letterbox 像素 -> 原图像素（并夹到图像范围内）。"""
        ox = (float(x) - pad_x) / ratio
        oy = (float(y) - pad_y) / ratio
        return (min(max(ox, 0.0), float(orig_w)), min(max(oy, 0.0), float(orig_h)))

    def to_orig_box(box4: Sequence[float]) -> tuple[float, float, float, float]:
        """letterbox 框 ``x1,y1,x2,y2`` -> 原图框（夹到图像范围内）。"""
        x1, y1 = to_orig_xy(float(box4[0]), float(box4[1]))
        x2, y2 = to_orig_xy(float(box4[2]), float(box4[3]))
        return (min(x1, x2), min(y1, y2), max(x1, x2), max(y1, y2))

    detections: list[Detection] = []
    for cls, anchor, conf in survivors:
        cx, cy, bw, bh = (float(v) for v in pred[0:4, anchor])
        lb_box = (cx - bw * 0.5, cy - bh * 0.5, cx + bw * 0.5, cy + bh * 0.5)
        detections.append(Detection(
            index=int(anchor),
            class_id=int(cls),
            class_conf=float(conf),
            box=to_orig_box(lb_box),
            class_scores=pred[4:4 + nc, anchor].copy(),
        ))

    # =====================================================================
    # 第 2 步：类别条件 gather —— 按检测类别取**本类那一个**关键点 slot（C3）
    # =====================================================================
    records: list[io_schema.TargetRecord] = []
    grass_observations: list[temporal.Observation] = []
    obs_refs: list[int] = []  # 与 grass_observations 同序，指向 records 下标
    n_class_ambiguous = 0
    n_asparagus = 0
    n_grass = 0

    for det in detections:
        cid = det.class_id
        has_kp = schema.has_keypoints(cid)
        slot = schema.keypoint_slot(cid)  # 芦笋 -> None

        # --- 类别混淆：本类置信度低，或与次优类别几乎打平 ---
        others = [float(v) for i, v in enumerate(det.class_scores) if i != cid]
        runner_up = max(others) if others else 0.0
        class_margin = float(det.class_conf) - runner_up
        class_veto: str | None = None
        if det.class_conf < params.min_class_conf or class_margin < params.min_margin:
            class_veto = io_schema.VETO_CLASS_AMBIGUOUS
            n_class_ambiguous += 1
            if not params.keep_class_evidence:
                continue  # 配置要求直接丢弃（不产证据记录）

        # ---------------------------------------------------------------
        # ★★★ 芦笋硬门控：按 class 的结构性置零 ★★★
        # 只看 schema.has_keypoints(cid)，不看任何 vis / 阈值 / 置信度数值。
        # 理由见模块文档字符串（T7 实测：芦笋 vis 中位数 0.5579，阈值挡不住）。
        # ---------------------------------------------------------------
        if not has_kp:
            kp = None
            kp_conf = None
            kp_uncertainty = None
            n_asparagus += 1
        else:
            assert slot is not None, "schema 保证：有关键点的类别必有 slot"
            base = kpt_offset + int(slot) * schema.KEYPOINT_DIM
            # 只取**本类**那一组 (x, y, vis)：非本类通道一律不参与输出（C3）
            kx, ky, vis = (float(v) for v in pred[base:base + schema.KEYPOINT_DIM, det.index])
            kp = list(to_orig_xy(kx, ky))
            kp_conf = vis
            kp_uncertainty = safety.uncertainty_from_conf(
                kp_conf, params.safety.u_conf_anchors, params.safety.u_mm_at_anchors
            )
            n_grass += 1

        vetos: list[str] = []
        if class_veto is not None:
            vetos.append(class_veto)

        records.append(io_schema.TargetRecord(
            frame_id=frame.frame_id,
            timestamp=frame.timestamp,
            class_id=cid,
            class_conf=det.class_conf,
            bbox=[float(v) for v in det.box],
            kp=kp,
            kp_conf=kp_conf,
            kp_uncertainty=kp_uncertainty,
            d_to_protected=None,      # 第 4 步填
            allowed_offset=None,      # 第 5 步填
            priority=0,               # 第 7 步填
            vision_pass=False,        # 第 7 步填
            veto_reason=None,         # 第 7 步填
            veto_reasons=vetos,
            class_margin=class_margin,
            class_runner_up_conf=runner_up,
            is_target=has_kp,
            kp_slot=slot,
            raw_index=det.index,
        ))
        if has_kp:
            grass_observations.append(temporal.Observation(
                class_id=cid,
                bbox=tuple(float(v) for v in det.box),
                kp=None if kp is None else (float(kp[0]), float(kp[1])),
                raw_index=det.index,
            ))
            obs_refs.append(len(records) - 1)

    diagnostics["step2_class_conditioned_gather"] = {
        "n_detections": len(detections),
        # T3 改名：n_asparagus_records → n_protected_records（保护区作物证据记录）
        "n_protected_records": n_asparagus,
        "n_grass_records": n_grass,
        "n_class_ambiguous": n_class_ambiguous,
        "min_class_conf": params.min_class_conf,
        "min_margin": params.min_margin,
        # ★ 硬门控生效的旁证：保护区作物记录的 kp 全部为 None（与 vis 数值无关）
        "protected_kp_all_none": all(r.kp is None for r in records if not r.is_target),
        "protected_slots_all_none": all(r.kp_slot is None for r in records if not r.is_target),
    }

    # =====================================================================
    # 第 3 步：框滤关键点 —— 不在框内/落在其他框内（哲学文档第 45、69-70 行）
    # =====================================================================
    n_out_of_box = 0
    n_low_kp_conf = 0
    n_in_protected_box = 0
    tol = params.box_tolerance_px
    for rec in records:
        if rec.kp is None:
            continue  # 芦笋：没有任何关键点可滤（结构性）
        kx, ky = float(rec.kp[0]), float(rec.kp[1])
        x1, y1, x2, y2 = rec.bbox
        in_own = (x1 - tol) <= kx <= (x2 + tol) and (y1 - tol) <= ky <= (y2 + tol)
        rec.kp_in_box = bool(in_own)
        # 关键点是否落在**其他目标框内**（降权依据，不单独 veto）
        in_other = False
        # ★ 是否落在**保护区作物**框内（T11/D3）：与「跨到另一株草」分开记录。
        # 修复前这里写 `if other is rec or not other.is_target: continue`，把
        # is_target=False 的保护区作物框整个跳过 —— 于是「关键点落在作物框里」
        # 这个信号恒为 False（实测复现）。现在两个信号各扫各的：
        #   kp_in_other_box     = 落在另一个 is_target 框里（跨框，降权）
        #   kp_in_protected_box = 落在 is_target=False 的框里（落到不能打的目标上）
        in_protected = False
        for other in records:
            if other is rec:
                continue
            ox1, oy1, ox2, oy2 = other.bbox
            if not (ox1 <= kx <= ox2 and oy1 <= ky <= oy2):
                continue
            if other.is_target:
                in_other = True
            else:
                in_protected = True
        rec.kp_in_other_box = bool(in_other)
        rec.kp_in_protected_box = bool(in_protected)
        if not in_own:
            rec.veto_reasons.append(io_schema.VETO_KP_OUT_OF_BOX)
            n_out_of_box += 1
        # ★ low_kp_conf 只作用于**草种且本 slot**（rec.kp 非 None 即已保证是草种本 slot）
        if rec.kp_conf is not None and float(rec.kp_conf) < params.min_kp_conf:
            rec.veto_reasons.append(io_schema.VETO_LOW_KP_CONF)
            n_low_kp_conf += 1
        if in_protected:
            n_in_protected_box += 1

    diagnostics["step3_keypoint_in_box_filter"] = {
        "n_out_of_box": n_out_of_box,
        "n_low_kp_conf": n_low_kp_conf,
        "box_tolerance_px": tol,
        "min_kp_conf": params.min_kp_conf,
        "n_in_other_box": sum(1 for r in records if r.kp_in_other_box),
        # ★ 保护区作物框内的关键点数（独立信号，T11/D3）；>0 说明有关键点落到了
        #   不能打的目标上，第 4 步的 overlap 判据本应同时把它拦下。
        "n_in_protected_box": n_in_protected_box,
        # 芦笋记录必须一个关键点都没被滤（因为它们本来就没有）
        "protected_records_with_kp": sum(1 for r in records if not r.is_target and r.kp is not None),
    }

    # =====================================================================
    # 第 4 步：保护区作物安全区（哲学文档第 47 行；T3 泛化：单芦笋 → 全部保护区作物）
    # =====================================================================
    # 安全区来源（★ T3 泛化点）：**第 1 步 NMS 后所有 cid in schema.protected_class_ids()
    # 的框**，不看它们后续是否被判 class_ambiguous —— 安全区宁可多算（保守方向），不能
    # 因为「这个作物框拿不准」就把它的保护面积去掉。
    #
    # ★ d 的语义（T11/D1 修复后，三处一致：本注释 / safety.py 文档字符串 / safety.yaml）：
    #   d = **所有**保护区作物框里最小的「到原始框的距离」(min d_box)，
    #   不是「某个框（例如 d_zone 最小那个框）的 d_box」。
    #   in_zone = **任一**框的安全区距离为 0 (min d_zone == 0)。
    #   两个量各自取最小值，允许来自不同的框；index 与 zone_index 分别记录。
    # ★ per-crop 参数（C6）：各框按**各自作物**的 margin/axis_ratio 算 zone_distance
    #   （margin_mm / ellipse_axis_ratio 经 safety.yaml 的 safety_zone.per_crop 分列）。
    #
    # ★★ 三维打击门控（r2，可选分支）：depth_ctx 提供时，在**相机坐标系毫米域**量
    #   上述两个距离（盒体积横向 = 框角在 z_c 处的针孔投影、纵深 = 框内有效深度
    #   p10..p90；margin 直接用毫米 per-crop 值，**不经 mm_per_px 占位值**）。
    #   语义与 2D 分支逐条对齐：d 不含 margin、zone 含 margin、两个 argmin 独立。
    #   回退规则（保守方向：宁可回退，不许高估安全距离）：
    #     · 帧级 —— 本帧任一保护区框构造 3D 盒失败（有效深度<30、出界等）→ **整帧**
    #       回退 2D（不许只用算得出来的框的子集，那会漏掉真实作物、高估 d）；
    #       本帧无保护区框 → 与 2D 同路径（d=None → allowed_offset 取 max_offset）。
    #     · 记录级 —— 3D 模式下某条关键点的 point3d 为 None（深度整片空洞）→
    #       **该记录**回退 2D（与现状同值），不伪造深度。
    #   3D 分支忽略 geometry=ellipse / axis_ratio：盒体积横向即完整投影矩形，
    #   矩形 ⊇ 内切椭圆、纵深另加 dz 维度 —— 比任何椭圆几何都保守（方向安全）。
    #   3D 分支写 rec.safety_geometry="box3d"；2D 分支仍写 params.safety.geometry。
    protected_ids = schema.protected_class_ids()
    protected_boxes: list[tuple[float, float, float, float]] = []
    protected_cids: list[int] = []
    for det in detections:
        if det.class_id in protected_ids:
            protected_boxes.append(tuple(float(v) for v in det.box))
            protected_cids.append(int(det.class_id))

    # ---- 帧级 3D 门槛：有 depth_ctx 且**每个**保护区框都构造出盒才进 3D 模式 ----
    volumes_3d: list[depth3d.Box3D] = []
    margins_3d: list[float] = []
    use_3d = False
    if depth_ctx is not None and protected_boxes:
        maybe_boxes = [depth_ctx.crop_box3d(b) for b in protected_boxes]
        if all(v is not None for v in maybe_boxes):
            volumes_3d = [v for v in maybe_boxes if v is not None]
            margins_3d = [params.safety.margin_mm_for(schema.class_name(c))
                          for c in protected_cids]
            use_3d = True

    n_overlap = 0
    n_index_differs = 0
    n_fallback_2d = 0  # 3D 模式下因关键点深度空洞回退 2D 的记录数
    for rec in records:
        if rec.kp is None:
            continue
        near3d: depth3d.Nearest3D | None = None
        if use_3d:
            assert depth_ctx is not None, "use_3d 仅在 depth_ctx 可用时为真"
            kp_xyz = depth_ctx.point3d(float(rec.kp[0]), float(rec.kp[1]))
            if kp_xyz is not None:
                near3d = depth3d.nearest_protected_3d(kp_xyz, volumes_3d, margins_3d)
            else:
                n_fallback_2d += 1  # 记录级回退：深度整片空洞 → 走下方 2D 分支
        if near3d is not None:
            # ---- 3D 分支：相机系毫米（T11/D1 语义与 2D 逐条对齐）----
            rec.nearest_protected_index = int(near3d.index)
            rec.nearest_protected_zone_index = int(near3d.zone_index)
            rec.nearest_protected_class_id = int(protected_cids[near3d.index])
            rec.d_to_protected = float(near3d.d_box_mm)  # 不含 margin，喂 allowed_offset
            rec.safety_geometry = "box3d"  # 3D 分支专用值；2D 分支写 params.safety.geometry
            if near3d.index != near3d.zone_index:
                n_index_differs += 1
            if near3d.in_zone:  # = min(d_zone) <= eps，任一盒落入即算
                rec.veto_reasons.append(io_schema.VETO_OVERLAP_PROTECTED)
                n_overlap += 1
            continue
        # ---- 2D 分支（原逻辑逐位保留）：depth_ctx=None / 帧级回退 / 记录级回退 ----
        near = safety.nearest_protected(rec.kp, protected_boxes, params.safety,
                                        protected_class_ids=protected_cids)
        # ★ 两个下标分别记录（T11/D1）：d 来自 argmin(d_box)，in_zone 来自 argmin(d_zone)，
        #   两者允许指向不同的框。修复前只存一个下标、且用 argmin(d_zone) 的下标去取
        #   那个框的 d_box，导致 d 被高估、本该 veto 的目标被放行。
        rec.nearest_protected_index = int(near.index)
        rec.nearest_protected_zone_index = int(near.zone_index)
        rec.nearest_protected_class_id = (
            None if near.class_id is None else int(near.class_id)
        )
        if near.index_differs:
            n_index_differs += 1
        # 送给公式的 d = **所有保护区框里最小的 d_box**（毫米），不是「某个框的 d_box」
        rec.d_to_protected = near.d_box_mm
        rec.safety_geometry = params.safety.geometry
        # 交叉核对量（到茎基点估计的距离）不进记录字段，只放 diagnostics 汇总
        if near.in_zone:  # = min(d_zone) == 0，任一框落入即算
            rec.veto_reasons.append(io_schema.VETO_OVERLAP_PROTECTED)
            n_overlap += 1

    diagnostics["step4_protected_safety_zone"] = {
        "n_protected_boxes": len(protected_boxes),
        # 保护区来源集合（T3 泛化后 = schema.protected_class_ids()，不再写死单芦笋）
        "protected_class_ids": list(protected_ids),
        "protected_class_names": [schema.class_name(c) for c in protected_ids],
        "per_crop_margin_mm": dict(sorted(params.safety.per_crop_margin_mm.items())),
        "per_crop_axis_ratio": dict(sorted(params.safety.per_crop_axis_ratio.items())),
        "geometry": params.safety.geometry,
        "margin_mm": params.safety.margin_mm,
        "margin_px": round(params.safety.margin_px, 4),
        "ellipse_axis_ratio": params.safety.ellipse_axis_ratio,
        "n_overlap": n_overlap,
        # ★ d 的语义（T11/D1）：到**所有**保护区作物框的最小距离
        "d_semantics": "min over boxes of d_box（到最近保护区作物框的距离，毫米）",
        # in_zone 的语义：任一框的 d_zone 为 0
        "in_zone_semantics": "min over boxes of d_zone == 0（任一保护区安全区被踩中）",
        # argmin(d_box) 与 argmin(d_zone) 指向不同框的记录数（>0 属正常，不是错误）
        "n_index_differs": n_index_differs,
        # 本帧门控域：3d = 相机系毫米（r2），2d = 像素域 × mm_per_px（原路径）
        "gating_mode": "3d" if use_3d else "2d",
        # 3D 模式下因关键点深度空洞回退 2D 的记录数（帧级回退时恒 0）
        "n_fallback_2d_records": n_fallback_2d,
    }

    # =====================================================================
    # 第 5 步：allowed_offset = min(max_offset, d - r_spot - margin - u)（第 49-54 行）
    # =====================================================================
    n_too_close = 0
    n_high_risk = 0
    for rec in records:
        if rec.kp is None or rec.kp_conf is None:
            continue
        offset = safety.allowed_offset_from_distance(
            rec.d_to_protected, float(rec.kp_conf), params.safety
        )
        rec.kp_uncertainty = float(offset.u_mm)  # 用同一份 u（保证公式与字段自洽）
        rec.allowed_offset = float(offset.allowed_offset)
        if offset.below_min_tol:
            if offset.action == safety.OFFSET_ACTION_VETO:
                rec.veto_reasons.append(io_schema.VETO_TOO_CLOSE)
                n_too_close += 1
            else:
                rec.risk_flag = io_schema.RISK_FLAG_BELOW_MIN_TOL
                n_high_risk += 1

    diagnostics["step5_allowed_offset"] = {
        "formula": "min(max_offset_mm, d_mm - r_spot_mm - margin_mm - u_mm)",
        "r_spot_mm": params.safety.r_spot_mm,
        "margin_mm": params.safety.margin_mm,
        "min_tol_mm": params.safety.min_tol_mm,
        "max_offset_mm": params.safety.max_offset_mm,
        "below_min_tol_action": params.safety.below_min_tol_action,
        "n_too_close_veto": n_too_close,
        "n_high_risk_flagged": n_high_risk,
        "u_conf_anchors": list(params.safety.u_conf_anchors),
        "u_mm_at_anchors": list(params.safety.u_mm_at_anchors),
    }

    # =====================================================================
    # 第 6 步：时序一致性（哲学文档第 55 行，委托 src/temporal.py）
    # =====================================================================
    own_tracker = tracker is None
    if tracker is None:
        tracker = temporal.TemporalTracker(params.temporal)
        tracker.begin_sequence(1)  # 单帧：显式走 single_frame_policy
    verdicts = tracker.update(grass_observations)
    n_unstable = 0
    for ref, verdict in zip(obs_refs, verdicts):
        rec = records[ref]
        rec.temporal_frames_seen = int(verdict.frames_seen)
        if verdict.exemption:
            rec.temporal_exemptions = [verdict.exemption]
        if not verdict.passed:
            if verdict.veto_reason is not None:
                rec.veto_reasons.append(verdict.veto_reason)
                n_unstable += 1
        # 单帧豁免的 priority 下限在第 7 步应用（必须晚于 allowed_offset 定档）

    diagnostics["step6_temporal_consistency"] = {
        "window_frames": params.temporal.window_frames,
        "single_frame_mode": bool(tracker.single_frame_mode),
        "single_frame_policy": params.temporal.single_frame_policy,
        "single_frame_priority_floor": params.temporal.single_frame_priority_floor,
        "assoc_tol_px_min": params.temporal.assoc_tol_px_min,
        "assoc_tol_ratio": params.temporal.assoc_tol_ratio,
        "assoc_iou_min": params.temporal.assoc_iou_min,
        "n_temporal_unstable": n_unstable,
        "n_exempted_single_frame": sum(1 for r in records
                                       if temporal.TEMPORAL_EXEMPTION_SINGLE_FRAME
                                       in r.temporal_exemptions),
        "tracker_is_internal": own_tracker,
    }

    # =====================================================================
    # 第 7 步：风险分级 —— priority / vision_pass / veto_reason（第 56-59 行）
    # =====================================================================
    for rec in records:
        # veto_reason 取「管线中最早触发」的那一条作为主因，全部原因留在 veto_reasons
        if rec.veto_reasons:
            rec.veto_reason = min(rec.veto_reasons, key=lambda r: (io_schema.VETO_STEP[r], r))
        else:
            rec.veto_reason = None
        rec.vision_pass = bool(rec.is_target and not rec.veto_reasons)
        rec.priority = _grade_priority(rec, params)

    diagnostics["step7_risk_grading"] = {
        "offset_tiers_mm": list(params.offset_tiers_mm),
        "n_vision_pass": sum(1 for r in records if r.vision_pass),
        "n_vetoed": sum(1 for r in records if not r.vision_pass),
        "n_non_target": sum(1 for r in records if not r.is_target),
        "veto_reason_counts": _count_veto_reasons(records),
        "priority_counts": _count_priorities(records),
    }

    # ---- 输出过滤：是否保留保护区作物证据记录（T3 改名：include_asparagus_records → protected）----
    out_records = records
    if not params.include_protected_records:
        out_records = [r for r in records if r.is_target]

    diagnostics["safety_note"] = (
        "识别侧只做第一层门控（候选生成）。vision_pass=True 不是放火许可；"
        "allowed_offset/priority 是给控制侧的输入，最终 fire_allowed 由控制侧独立判定（C4）。"
    )
    # 字段名 noise_data_note 保留（契约/下游可能读）；值取 DATA_NOTE = 2026-11 真实数据口径，
    # 与同一帧的 data_note 同源同值，不再出现「噪声」现行断言。
    diagnostics["noise_data_note"] = io_schema.DATA_NOTE

    return io_schema.FrameDocument(
        frame_id=frame.frame_id,
        timestamp=frame.timestamp,
        frame_index=frame.frame_index,
        source=frame.source,
        backend=str(raw.backend),
        weights=frame.weights,
        image_hw=[orig_h, orig_w],
        imgsz=int(raw.imgsz),
        preprocess={
            "letterbox_ratio": ratio,
            "letterbox_pad": [pad_x, pad_y],
            "coordinate_space": "bbox/kp 均已换回原图像素（x1,y1,x2,y2）",
        },
        config=dict(frame.config_summary),
        records=out_records,
        diagnostics=diagnostics,
    )


# ---------------------------------------------------------------------------
# 第 7 步的定档规则（单独成函数，便于用例逐档断言）
# ---------------------------------------------------------------------------
def _grade_priority(rec: io_schema.TargetRecord, params: PostprocessParams) -> int:
    """按哲学文档第 56-59 行定 :attr:`TargetRecord.priority`（**越小越危险**）。

    规则（按序判定，命中即定档，之后只做降级调整）：

    ======  ================================================================
    值      条件
    ======  ================================================================
    -1      芦笋证据记录（``is_target=False``，恒零关键点，仅供控制侧了解安全区）
    -2      任何 veto（``vision_pass=False`` 且有关键点）
     0      ``allowed_offset < min_tol`` 且 ``below_min_tol_action="high_risk"``
    1~3     ``allowed_offset < offset_tiers_mm[i]`` 的第 i 档
     4      其余（``allowed_offset >= 最后一个 tier``，或为 None）
    ======  ================================================================

    然后依次施加：跨框降级（``+= in_other_box_penalty``）、单帧豁免下限
    （``= max(p, single_frame_priority_floor)``，把单帧结论压出 0/1 档）、
    以及配置的 ``min_priority`` / ``max_priority`` 钳制。
    """
    if not rec.is_target:
        priority = -1
    elif rec.veto_reasons:
        priority = -2
    elif rec.risk_flag == io_schema.RISK_FLAG_BELOW_MIN_TOL:
        priority = 0
    else:
        offset = rec.allowed_offset
        if offset is None:
            priority = len(params.offset_tiers_mm) + 1
        else:
            priority = len(params.offset_tiers_mm) + 1
            for i, tier in enumerate(params.offset_tiers_mm):
                if float(offset) < float(tier):
                    priority = i + 1
                    break
        if params.penalize_in_other_box and rec.kp_in_other_box:
            priority += params.in_other_box_penalty

    # 单帧豁免：把 priority 的**数值下限**抬到 floor（数值越小越危险，所以这是
    # 「最优先档的上限」）。单帧结论永远进不了 0/1 两档 —— 那两档隐含「已过时序确认」。
    if temporal.TEMPORAL_EXEMPTION_SINGLE_FRAME in rec.temporal_exemptions:
        floor = params.temporal.single_frame_priority_floor
        if priority > -1:  # 芦笋 -1 / veto -2 不受影响（它们本来就不是候选）
            priority = max(priority, floor)

    return int(min(max(priority, params.priority_min), params.priority_max))


def _count_veto_reasons(records: Sequence[io_schema.TargetRecord]) -> dict[str, int]:
    """统计每类 veto_reason 触发的**记录数**（同一记录的多条原因各计一次）。"""
    counts: dict[str, int] = {r: 0 for r in io_schema.VETO_REASONS}
    for rec in records:
        for reason in set(rec.veto_reasons):
            counts[reason] = counts.get(reason, 0) + 1
    return counts


def _count_priorities(records: Sequence[io_schema.TargetRecord]) -> dict[str, int]:
    """统计 priority 分布（键是字符串，便于直接进 JSON）。"""
    out: dict[str, int] = {}
    for rec in records:
        key = str(int(rec.priority))
        out[key] = out.get(key, 0) + 1
    return out
