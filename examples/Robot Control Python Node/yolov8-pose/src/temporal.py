"""时序一致性：同一关键点连续多帧稳定才进候选，单帧「闪光关键点」丢弃。

哲学文档第 55 行
================
「时序一致性：同一关键点连续多帧稳定才进入候选；单帧『闪光关键点』丢弃。」

为什么需要它（第 51 行、第 150 行）
==================================
第 51 行给的是识别侧第 5 条门控「时序不稳定 → veto」，第 150 行进一步说明
「框滤关键点不充分……必须靠安全区几何约束、**时序锁定**和控制硬门槛兜底」。
也就是说：单帧的高置信度误检 + 框内关键点，靠单帧信息**无法**被识别侧否掉；
只有「这个点在时间上根本不稳定」才是一个独立于单帧证据的否决理由。

算法
====
:class:`TemporalTracker` 维护一份「上一帧的目标表」，每帧按下面的顺序关联：

1. **类别必须相同**（跨类关联等于承认「类别错」，那属于 ``class_ambiguous``）；
2. **检测框 IoU >= ``assoc_iou_min``**（防止两株相邻的草因关键点靠近被当成同一个）；
3. **关键点距离 <= max(``assoc_tol_px_min``, ``assoc_tol_ratio`` × 框短边)**
   （自适应门限：框大时容忍更大的帧间跳动，框极小时仍保留绝对下限，否则门限
   退化到 0 会永远匹配不上）。

命中则 ``frames_seen += 1``；否则以 ``frames_seen=1`` 开启一条新轨迹。
``frames_seen >= window_frames`` 才通过时序门控，否则 ``veto_reason=temporal_unstable``。

单帧输入如何表现（**必须明确定义，不能崩**）
==========================================
哲学文档第 55 行假定有序列，没说单图怎么处理。本项目单图调试是开发期主用法，
若直接 veto，``infer.py`` 在单图上永远产出 0 个候选、链路无法调试。所以：

* ``single_frame_policy="exempt"``（默认）：显式豁免，记录里写
  ``temporal_exemptions=["temporal_single_frame_exempt"]``，并且
  **priority 被强制不超过 ``single_frame_priority_cap``**（默认 2，即进不了
  最危险的 0/1 档）。语义是「单帧结论是被降级接受的，不是被时序验证过的」。
* ``single_frame_policy="veto"``：全部按 ``temporal_unstable`` 处理（最严格）。
* ``single_frame_policy="error"``：直接抛 :class:`TemporalConfigError`（拒绝在不
  能满足时序要求时给出任何候选）。

判定「单帧输入」的口径：**:class:`TemporalTracker` 收到 ``sequence_length <
window_frames`` 时进入单帧模式**；同时 :meth:`TemporalTracker.begin_sequence`
在序列开始时被调用一次，把真实的序列长度告诉它。这样短序列（例如只有 1 帧的目录）
也会走同一条明确定义的路径，而不是「碰巧第 1 帧永远 frames_seen=1」这种隐式行为。

★ 注意：单帧模式下**不做**任何跨帧推断，也不缓存历史 —— 每次
``begin_sequence`` 都清空状态，避免把两次独立调用的同名文件当成同一序列。

数据口径：2026-11 打标 90 张（train 90 全量 / val 18 张 seed=42 抽样，val⊂train；
原噪声数据备份于 data_noise/）。本模块产出的时序统计不代表任何模型性能（C7）。
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any, Final, Sequence

from src import io_schema

__all__ = [
    "TemporalConfigError",
    "SINGLE_FRAME_EXEMPT",
    "SINGLE_FRAME_VETO",
    "SINGLE_FRAME_ERROR",
    "SINGLE_FRAME_POLICIES",
    "TEMPORAL_EXEMPTION_SINGLE_FRAME",
    "TemporalParams",
    "Observation",
    "TemporalVerdict",
    "TemporalTracker",
    "box_iou",
    "assoc_tolerance_px",
]

#: 单帧输入时显式豁免时序门控
SINGLE_FRAME_EXEMPT: Final[str] = "exempt"
#: 单帧输入时全部按 temporal_unstable 处理
SINGLE_FRAME_VETO: Final[str] = "veto"
#: 单帧输入时直接失败
SINGLE_FRAME_ERROR: Final[str] = "error"
SINGLE_FRAME_POLICIES: Final[tuple[str, ...]] = (SINGLE_FRAME_EXEMPT, SINGLE_FRAME_VETO,
                                                SINGLE_FRAME_ERROR)

#: 写进 ``TargetRecord.temporal_exemptions`` 的标记（质量轮可据此断言「单帧被显式豁免」）
TEMPORAL_EXEMPTION_SINGLE_FRAME: Final[str] = "temporal_single_frame_exempt"


class TemporalConfigError(ValueError):
    """时序配置非法 / 单帧策略要求直接失败。"""


@dataclass(frozen=True)
class TemporalParams:
    """时序参数（全部来自 ``configs/safety.yaml`` 的 ``temporal`` 段）。"""

    #: 连续多少帧稳定才进候选
    window_frames: int
    #: 关键点关联的绝对距离下限（像素）
    assoc_tol_px_min: float
    #: 关键点关联的相对系数（× 框短边）
    assoc_tol_ratio: float
    #: 框 IoU 关联下限
    assoc_iou_min: float
    #: 单帧策略
    single_frame_policy: str
    #: 单帧豁免时 priority 的数值下限（priority 越小越危险 → 这是「不能更危险」）
    single_frame_priority_floor: int

    @classmethod
    def from_config(cls, cfg: dict[str, Any]) -> "TemporalParams":
        """从整份 safety.yaml 构造（缺键立刻抛错，不静默兜底）。"""
        if "temporal" not in cfg or not isinstance(cfg["temporal"], dict):
            raise TemporalConfigError("safety.yaml 缺少 temporal 配置段")
        sec: dict[str, Any] = cfg["temporal"]
        need = ("window_frames", "assoc_tol_px_min", "assoc_tol_ratio", "assoc_iou_min",
                "single_frame_policy", "single_frame_priority_floor")
        missing = [k for k in need if k not in sec]
        if missing:
            raise TemporalConfigError(f"safety.yaml 的 temporal 段缺少键: {missing}")

        window = int(sec["window_frames"])
        if window < 1:
            raise TemporalConfigError(
                f"temporal.window_frames={window} 必须 >= 1（1 = 不做时序门控，"
                "但要显式写在配置里而不是靠缺省）"
            )
        policy = str(sec["single_frame_policy"]).strip().lower()
        if policy not in SINGLE_FRAME_POLICIES:
            raise TemporalConfigError(
                f"temporal.single_frame_policy={sec['single_frame_policy']!r} 非法，"
                f"只允许 {SINGLE_FRAME_POLICIES}"
            )
        tol_min = float(sec["assoc_tol_px_min"])
        ratio = float(sec["assoc_tol_ratio"])
        iou_min = float(sec["assoc_iou_min"])
        if tol_min < 0.0 or ratio < 0.0:
            raise TemporalConfigError("temporal 的关联容差不得为负")
        if not (0.0 <= iou_min <= 1.0):
            raise TemporalConfigError(f"temporal.assoc_iou_min={iou_min} 必须在 [0, 1]")
        floor = int(sec["single_frame_priority_floor"])
        return cls(
            window_frames=window,
            assoc_tol_px_min=tol_min,
            assoc_tol_ratio=ratio,
            assoc_iou_min=iou_min,
            single_frame_policy=policy,
            single_frame_priority_floor=floor,
        )


# ---------------------------------------------------------------------------
# 几何小工具
# ---------------------------------------------------------------------------
def box_iou(a: Sequence[float], b: Sequence[float]) -> float:
    """两个 ``x1,y1,x2,y2`` 框的 IoU。

    ``IoU`` 在本模块只用于**关联同一个目标**（是不是同一株草），
    **绝不**用于安全判定（哲学文档第 60/151 行：框重叠不是物理安全距离）。
    """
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


def assoc_tolerance_px(box: Sequence[float], params: TemporalParams) -> float:
    """关键点关联的距离门限：``max(绝对下限, 相对系数 × 框短边)``。"""
    x1, y1, x2, y2 = (float(v) for v in box)
    short = min(max(0.0, x2 - x1), max(0.0, y2 - y1))
    return max(params.assoc_tol_px_min, params.assoc_tol_ratio * short)


# ---------------------------------------------------------------------------
# 观测与判定
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class Observation:
    """送入时序门控的一条观测（来自后处理第 1-3 步之后的草种记录）。

    ``kp`` 可以为 None：第 3 步已把「关键点不合法」的记录标了 veto，但它们仍
    进入时序统计 —— 这样「同一位置连续出现的非法点」不会被当成新轨迹反复计数。
    """

    class_id: int
    bbox: tuple[float, float, float, float]
    kp: tuple[float, float] | None
    raw_index: int = -1

    def __post_init__(self) -> None:
        import src.keypoint_schema as schema

        schema.check_class_id(int(self.class_id))


@dataclass(frozen=True)
class TemporalVerdict:
    """时序门控对一条观测的判定结果。"""

    #: 该观测所在轨迹被连续看到的帧数
    frames_seen: int
    #: 是否通过时序门控
    passed: bool
    #: 未通过时的 veto_reason（``temporal_unstable`` 或 None）
    veto_reason: str | None
    #: 显式豁免标记（``temporal_single_frame_exempt`` / ``None``）
    exemption: str | None
    #: 轨迹 id（调试用）
    track_id: int
    #: 是否处于「单帧模式」（序列长度 < window_frames）
    single_frame_mode: bool
    #: priority 的数值下限（None = 不施加）。单帧豁免时来自
    #: ``temporal.single_frame_priority_floor``；priority 越小越危险，所以这是
    #: 「不能比这更危险」的下限。
    priority_floor: int | None


class TemporalTracker:
    """跨帧维护「同一关键点连续出现多少次」。

    用法（``infer.py`` / ``run_postprocess`` 的序列模式）::

        tracker = TemporalTracker(params)
        tracker.begin_sequence(n_frames)          # 序列开始，清空状态
        for frame in frames:
            verdicts = tracker.update(observations)  # 每帧一次

    单帧调用也必须先 ``begin_sequence(1)``：否则 tracker 无法区分「序列的第一帧」
    与「独立的一次单图推理」。
    """

    def __init__(self, params: TemporalParams) -> None:
        self.params = params
        self._tracks: list[dict[str, Any]] = []
        self._next_track_id = 0
        self._sequence_length: int | None = None
        self._frame_index = -1

    # ---- 序列生命周期 ----
    def begin_sequence(self, sequence_length: int) -> None:
        """开始一个新序列，清空既有轨迹。

        ``sequence_length < window_frames`` 时进入**单帧模式**（见模块文档）。
        策略为 ``error`` 时在此直接抛错 —— 宁可在开始就失败，也不要在产出半个
        序列的结果之后再报错。
        """
        n = int(sequence_length)
        if n < 0:
            raise TemporalConfigError(f"序列长度不得为负: {n}")
        self._sequence_length = n
        self._frame_index = -1
        self._tracks = []
        self._next_track_id = 0
        if self.single_frame_mode and self.params.single_frame_policy == SINGLE_FRAME_ERROR:
            raise TemporalConfigError(
                f"序列只有 {n} 帧 < temporal.window_frames={self.params.window_frames}，"
                '而 single_frame_policy="error"：拒绝在无法满足时序要求时给出候选'
            )

    @property
    def single_frame_mode(self) -> bool:
        """当前序列是否无法满足时序窗口（逐字「单帧/短序列」模式）。"""
        if self._sequence_length is None:
            return True
        return self._sequence_length < self.params.window_frames

    @property
    def frame_index(self) -> int:
        """已处理到第几帧（0 起；-1 = 还没处理）。必须先调 ``begin_sequence``。"""
        return self._frame_index

    # ---- 每帧更新 ----
    def update(self, observations: Sequence[Observation]) -> list[TemporalVerdict]:
        """用本帧观测更新轨迹，返回与 ``observations`` 等长、同序的判定列表。"""
        if self._sequence_length is None:
            raise TemporalConfigError(
                "TemporalTracker.update() 之前必须先调用 begin_sequence(n_frames)"
                "（否则无法区分『序列第一帧』与『独立单图推理』）"
            )
        self._frame_index += 1
        single = self.single_frame_mode
        policy = self.params.single_frame_policy

        verdicts: list[TemporalVerdict] = []
        used: set[int] = set()
        for obs in observations:
            match = self._find_match(obs, used)
            if match is None:
                track_id = self._next_track_id
                self._next_track_id += 1
                track = {"id": track_id, "obs": obs, "frames_seen": 1}
                self._tracks.append(track)
                frames_seen = 1
            else:
                track = match
                used.add(int(track["id"]))
                track["obs"] = obs
                track["frames_seen"] = int(track["frames_seen"]) + 1
                frames_seen = int(track["frames_seen"])
                track_id = int(track["id"])

            if single and policy == SINGLE_FRAME_EXEMPT:
                # ★ 单帧显式豁免：不算通过时序验证，但也不 veto；
                #   priority 由 postprocess 按 single_frame_priority_floor 抬高。
                verdicts.append(TemporalVerdict(
                    frames_seen=frames_seen, passed=True, veto_reason=None,
                    exemption=TEMPORAL_EXEMPTION_SINGLE_FRAME, track_id=track_id,
                    single_frame_mode=True,
                    priority_floor=self.params.single_frame_priority_floor,
                ))
                continue

            passed = frames_seen >= self.params.window_frames
            verdicts.append(TemporalVerdict(
                frames_seen=frames_seen,
                passed=passed,
                veto_reason=None if passed else io_schema.VETO_TEMPORAL_UNSTABLE,
                exemption=None,
                track_id=track_id,
                single_frame_mode=single,
                priority_floor=None,
            ))
        return verdicts

    def _find_match(self, obs: Observation, used: set[int]) -> dict[str, Any] | None:
        """按「同类 + IoU + 关键点距离」找最匹配的历史轨迹（同帧不重复使用）。"""
        best: dict[str, Any] | None = None
        best_dist = math.inf
        for track in self._tracks:
            if int(track["id"]) in used:
                continue
            prev: Observation = track["obs"]
            # 1) 类别必须相同
            if int(prev.class_id) != int(obs.class_id):
                continue
            # 2) 框 IoU 门槛
            if box_iou(prev.bbox, obs.bbox) < self.params.assoc_iou_min:
                continue
            # 3) 关键点距离门槛（两边都有点时才检查；任一侧无点则只靠 IoU）
            if prev.kp is not None and obs.kp is not None:
                dist = math.hypot(obs.kp[0] - prev.kp[0], obs.kp[1] - prev.kp[1])
                if dist > assoc_tolerance_px(obs.bbox, self.params):
                    continue
            else:
                dist = 0.0
            if dist < best_dist:
                best_dist, best = dist, track
        return best

    def reset(self) -> None:
        """清空全部状态（等价于下一次 ``begin_sequence`` 前的状态）。"""
        self._tracks = []
        self._next_track_id = 0
        self._sequence_length = None
        self._frame_index = -1

    def snapshot(self) -> dict[str, Any]:
        """当前状态快照（写进 diagnostics，便于复核「为什么这条被判不稳定」）。"""
        return {
            "sequence_length": self._sequence_length,
            "frames_processed": self._frame_index + 1,
            "single_frame_mode": self.single_frame_mode,
            "single_frame_policy": self.params.single_frame_policy,
            "window_frames": self.params.window_frames,
            "n_tracks": len(self._tracks),
            "tracks": [
                {"track_id": int(t["id"]), "class_id": int(t["obs"].class_id),
                 "frames_seen": int(t["frames_seen"])}
                for t in self._tracks
            ],
        }
