"""推理入口：单图 / 序列两种输入，PyTorch 与 ONNX 两条后端，**同一条后处理管线**。

用法（在项目子目录下）::

    ..\\.venv\\python3.12.7\\Scripts\\python.exe infer.py --input data\\images\\val\\val_0000.jpg
    ..\\.venv\\python3.12.7\\Scripts\\python.exe infer.py --input data\\images\\val --limit 5
    ..\\.venv\\python3.12.7\\Scripts\\python.exe infer.py --input data\\images\\val --backend onnx --limit 5
    ..\\.venv\\python3.12.7\\Scripts\\python.exe infer.py --input data\\images\\val --backend both --limit 3
    # 互不相关的照片（不是视频帧）→ 逐帧独立成 1 帧序列，避免跨图关联造成 temporal_unstable
    ..\\.venv\\python3.12.7\\Scripts\\python.exe infer.py --input 某目录 --per-frame --draw

设计要点
--------
* **第一件事**是 ``import src._bootstrap``，保证 ``import ultralytics`` 走
  ``third_party/ultralytics``（C2）。本脚本**不修改** third_party 任何文件。
* **不需要手改代码**（C6）：全部阈值来自 ``configs/safety.yaml``，命令行可覆盖
  （``--set key=value`` 与 ``--config``），权重/ONNX 路径有默认值。
* 两条后端（``torch`` / ``onnx``）只负责把前向结果整理成
  :class:`src.io_schema.RawModelOutput`，之后**统一调用**
  :func:`src.postprocess.run_postprocess`（同一个函数、同一份配置、同一条七步链路）。
  因此两条后端产出的**结构化输出格式必然一致**（``--verify-structure`` 会把两份输出
  的「结构签名」逐层比对并打印结论）。
* ONNX 图内**没有** NMS 算子（T7 导出时 ``nms=False``），NMS 由后处理第 1 步做，
  两条后端走同一段 NMS 代码 —— 这正是「同一管线」的含义。

★★ 责任边界（C4，必读）
======================
``fire_allowed``（最终激光触发许可）**属控制侧**，本文件**不产出、不推断**：

    fire_allowed = vision_pass && control_safety_check && hardware_interlock

``vision_pass`` 只是**识别侧第一层门控**（候选生成）的结果，**不是**放火许可。
每一帧输出的 JSON 里都带 ``fire_allowed: null`` + ``fire_allowed_owner:
"control_side"`` + 说明文字；stdout 摘要里也会打印这一句，便于人眼与文本检索核对。
本文件不会、也不允许出现「已保证安全 / 绝对安全」这类表述 —— 识别侧只能提供可被
控制侧独立否决的证据（哲学文档第 66-88 行）。

C7 声明
=======
当前 ``data/`` 是 2026-11 打标数据 90 张（train 90 全量 / val 18 张 seed=42 抽样，
val⊂train，指标仅作趋势参考）；原噪声数据已整体备份至 ``data_noise/``。
默认权重 ``runs/t3_fix/weights/best.pt`` 是**噪声数据时代**训练出来的旧权重，
只为验证链路；六轮真实数据模型在 ``runs/ep05..ep30``。
输出里所有数值（confidence / allowed_offset / priority / d_to_protected）都**不代表**
模型性能、危险假阳性率或任何安全结论。每帧 ``data_note`` 字段与 stdout 摘要都会标注。
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Any, Sequence

# ---------------------------------------------------------------------------
# 0. 路径与 vendored ultralytics —— 必须最先执行
# ---------------------------------------------------------------------------
PROJECT_ROOT = Path(__file__).resolve().parent
if str(PROJECT_ROOT) not in sys.path:
    sys.path.insert(0, str(PROJECT_ROOT))

import src._bootstrap as boot  # noqa: E402  —— 导入即把 third_party 放到 sys.path[0]

# 项目内配置目录：规避 C:\Users\...\settings.json 的写权限拒绝噪音（T1 记录）。
# 必须在 import ultralytics 之前调用。
CONFIG_DIR = boot.ensure_ultralytics_config_dir()

import numpy as np  # noqa: E402
import torch  # noqa: E402
import yaml  # noqa: E402

import src.io_schema as io  # noqa: E402
import src.keypoint_schema as schema  # noqa: E402
import src.postprocess as pp  # noqa: E402
import src.safety as safety_mod  # noqa: E402
import src.temporal as temporal  # noqa: E402

DEFAULT_WEIGHTS = PROJECT_ROOT / "runs" / "t3_fix" / "weights" / "best.pt"
DEFAULT_ONNX = PROJECT_ROOT / "runs" / "onnx" / "best.onnx"
DEFAULT_SAFETY_CFG = PROJECT_ROOT / "configs" / "safety.yaml"
#: 默认输出目录（沙箱下 python 进程不能写 %TEMP%，全部落在项目内）
DEFAULT_OUT_DIR = PROJECT_ROOT / "runs" / "infer_check"

IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png", ".bmp", ".webp"}
#: 序列输入未给 ``--fps`` 时使用的标称帧率（仅用于填 timestamp，不参与任何判定）
DEFAULT_NOMINAL_FPS = 30.0

#: 后端选择
BACKEND_TORCH = "torch"
BACKEND_ONNX = "onnx"
BACKEND_BOTH = "both"
BACKENDS = (BACKEND_TORCH, BACKEND_ONNX)

#: 噪声数据时代的 run 目录名（2026-11 数据替换前训练出来的权重）。
_NOISE_ERA_RUN_DIRS: tuple[str, ...] = ("t3_fix", "t3_final")


def noise_data_only(label: str) -> bool:
    """该批输出是否只可能来自**噪声数据时代**的产物（口径字段，C7）。

    2026-11 起 ``data/`` 已是原生魔改 COCO-Pose 数据（train 90 全量 / val 18 张 seed=42 抽样，
    val⊂train），``runs/ep05..ep30`` 的权重与它们各自的 ``export/`` 都不是噪声产物；
    只有 ``runs/t3_fix``、``runs/t3_final`` 以及旧的 ``runs/onnx/best.onnx`` 才标 True。
    字段名 ``noise_data_only`` 保留（下游可能读），仅按实际所用产物改变取值。
    """
    parts = Path(str(label)).parts
    return any(p in _NOISE_ERA_RUN_DIRS for p in parts) or (
        "runs" in parts and "onnx" in parts
    )


class InferError(RuntimeError):
    """推理阶段的可定位错误（不静默通过）。"""


def _force_utf8_stdio() -> None:
    """Windows 下 stdout 被重定向到管道时默认用 GBK，遇到 ``✓`` / 中文会 UnicodeEncodeError。"""
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")  # type: ignore[attr-defined]
        except (AttributeError, OSError, ValueError):
            pass


_force_utf8_stdio()


# ---------------------------------------------------------------------------
# 1. 配置：safety.yaml + 命令行覆盖（C5：阈值零硬编码）
# ---------------------------------------------------------------------------
#: 允许用 ``--set`` 覆盖的键（点分路径）。白名单而非黑名单 —— 防止把
#: ``below_min_tol_action`` 之外的键悄悄改掉，也防止拼错键静默无效。
OVERRIDABLE_KEYS: dict[str, tuple[str, ...]] = {
    "nms.conf_threshold": ("nms", "conf_threshold"),
    "nms.iou_threshold": ("nms", "iou_threshold"),
    "nms.max_det": ("nms", "max_det"),
    "nms.class_agnostic": ("nms", "class_agnostic"),
    "class_gate.min_class_conf": ("class_gate", "min_class_conf"),
    "class_gate.min_margin": ("class_gate", "min_margin"),
    "keypoint_gate.box_tolerance_px": ("keypoint_gate", "box_tolerance_px"),
    "keypoint_gate.min_kp_conf": ("keypoint_gate", "min_kp_conf"),
    "safety_zone.geometry": ("safety_zone", "geometry"),
    "safety_zone.ellipse_axis_ratio": ("safety_zone", "ellipse_axis_ratio"),
    "safety_zone.margin_mm": ("safety_zone", "margin_mm"),
    "offset.r_spot_mm": ("offset", "r_spot_mm"),
    "offset.min_tol_mm": ("offset", "min_tol_mm"),
    "offset.max_offset_mm": ("offset", "max_offset_mm"),
    "offset.mm_per_px": ("offset", "mm_per_px"),
    "offset.below_min_tol_action": ("offset", "below_min_tol_action"),
    "temporal.window_frames": ("temporal", "window_frames"),
    "temporal.single_frame_policy": ("temporal", "single_frame_policy"),
    "temporal.single_frame_priority_floor": ("temporal", "single_frame_priority_floor"),
    "output.include_protected_records": ("output", "include_protected_records"),
    "output.write_summary": ("output", "write_summary"),
}


def _parse_scalar(raw: str) -> Any:
    """把 ``--set`` 的字符串值解析成 bool / int / float / str。"""
    low = raw.strip().lower()
    if low in ("true", "false"):
        return low == "true"
    if low in ("none", "null"):
        return None
    try:
        return int(raw)
    except ValueError:
        pass
    try:
        return float(raw)
    except ValueError:
        return raw


def apply_overrides(cfg: dict[str, Any], overrides: Sequence[str]) -> dict[str, Any]:
    """把 ``["a.b=1", "c=d"]`` 形式的覆盖应用到配置副本上（白名单校验）。"""
    out = json.loads(json.dumps(cfg))  # 深拷贝，避免污染调用方
    for item in overrides:
        if "=" not in item:
            raise InferError(f"--set 需要 key=value 形式，收到 {item!r}")
        key, raw = item.split("=", 1)
        key = key.strip()
        if key not in OVERRIDABLE_KEYS:
            raise InferError(
                f"--set 不支持键 {key!r}；允许的键: {sorted(OVERRIDABLE_KEYS)}"
            )
        section, leaf = OVERRIDABLE_KEYS[key]
        if section not in out or not isinstance(out[section], dict):
            raise InferError(f"safety.yaml 缺少配置段 {section!r}，无法覆盖 {key}")
        out[section][leaf] = _parse_scalar(raw)
    return out


# ---------------------------------------------------------------------------
# 2. 输入枚举：单图 / 目录 / 序列
# ---------------------------------------------------------------------------
def collect_inputs(target: Path, limit: int | None = None) -> list[Path]:
    """把 ``--input`` 展开成按名字排序的图片路径列表。

    * 文件 → 只含它自己（单图模式，序列长度 1）；
    * 目录 → 目录下所有图片，按文件名排序（序列模式；命名如 ``val_0000.jpg`` 时
      字典序即时间序）。
    """
    if not target.exists():
        raise InferError(f"输入路径不存在: {target}")
    if target.is_file():
        if target.suffix.lower() not in IMAGE_SUFFIXES:
            raise InferError(f"输入文件不是支持的图片格式: {target}")
        files = [target]
    else:
        files = sorted(
            (p for p in target.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_SUFFIXES),
            key=lambda p: p.name,
        )
        if not files:
            raise InferError(f"目录下没有支持的图片: {target}")
    if limit is not None and limit > 0:
        files = files[: int(limit)]
    return files


# ---------------------------------------------------------------------------
# 3. 预处理（两条后端共用同一份 letterbox，保证输入逐位相同）
# ---------------------------------------------------------------------------
def preprocess(image_path: Path, imgsz: int) -> tuple[np.ndarray, dict[str, Any]]:
    """按 ultralytics 推理口径做 letterbox + BGR→RGB + /255，返回 NCHW float32。

    必须与 ``scripts/verify_onnx_equivalence.py::load_image_input`` 完全一致，
    否则两条后端的输入就不同，后面的结构比对失去意义。
    """
    import cv2
    from ultralytics.data.augment import LetterBox

    img = cv2.imread(str(image_path))
    if img is None:
        raise InferError(f"无法读取图片: {image_path}")
    orig_h, orig_w = int(img.shape[0]), int(img.shape[1])
    lb = LetterBox((int(imgsz), int(imgsz)), auto=False, stride=32)
    out = lb(image=img)
    new_h, new_w = int(out.shape[0]), int(out.shape[1])
    x = np.ascontiguousarray(out.transpose(2, 0, 1)[::-1], dtype=np.float32) / 255.0
    ratio = min(new_h / orig_h, new_w / orig_w)
    pad_x = (new_w - orig_w * ratio) / 2.0
    pad_y = (new_h - orig_h * ratio) / 2.0
    meta = {
        "orig_hw": (orig_h, orig_w),
        "imgsz": int(imgsz),
        "ratio": float(ratio),
        "pad": (float(pad_x), float(pad_y)),
        "input_shape": list(x.shape),
    }
    return x[None], meta


# ---------------------------------------------------------------------------
# 4. 两条后端：只负责「前向 → RawModelOutput」
# ---------------------------------------------------------------------------
class TorchBackend:
    """PyTorch 后端（``best.pt``）。

    走**未 fuse、``export=False``** 的 predict 路径 —— 这是 ultralytics 的常规推理
    路径，也是 T7 复核脚本第 7 项对照过的路径（``configs/export.yaml`` 的
    ``verify.check_predict_path``）。输出是与 ONNX ``output0`` 同语义的合并张量
    ``(1, rows, anchors)``。
    """

    name = BACKEND_TORCH

    def __init__(self, weights: Path) -> None:
        import copy

        from ultralytics import YOLO

        if not weights.is_file():
            raise InferError(f"权重文件不存在: {weights}")
        self.weights = weights
        yolo = YOLO(str(weights), task="pose")
        self.model = copy.deepcopy(yolo.model).eval().float()
        for p in self.model.parameters():
            p.requires_grad_(False)
        head = self.model.model[-1]
        self.nc = int(head.nc)
        self.nk = int(head.nk)
        self.kpt_shape = tuple(int(v) for v in head.kpt_shape)
        self._check_schema()
        print(f"[infer] torch 后端就绪: {weights}")
        print(f"[infer]   nc={self.nc} nk={self.nk} kpt_shape={self.kpt_shape}")

    def _check_schema(self) -> None:
        want_nk = schema.NUM_KEYPOINTS * schema.KEYPOINT_DIM
        if self.nc != schema.NUM_CLASSES:
            raise InferError(
                f"权重 nc={self.nc} 与 schema 的 {schema.NUM_CLASSES} 不一致，拒绝推理"
            )
        if self.nk != want_nk:
            raise InferError(f"权重 nk={self.nk} != schema 定义的 {want_nk}，拒绝推理")
        if self.kpt_shape != schema.KPT_SHAPE:
            raise InferError(
                f"权重 kpt_shape={self.kpt_shape} != schema.KPT_SHAPE={schema.KPT_SHAPE}"
            )

    def run(self, x: np.ndarray) -> "np.ndarray":
        with torch.no_grad():
            y = self.model(torch.from_numpy(x))
        # export=False 时模型返回 (合并张量, head 原始字典)；ONNX 图里没有那个字典，
        # 所以只取顶层张量，两条后端才可比。
        if isinstance(y, (tuple, list)):
            tensors = [t for t in y if isinstance(t, torch.Tensor)]
            if not tensors:
                raise InferError(f"torch 输出里没有顶层张量: {[type(t).__name__ for t in y]}")
            y = tensors[0]
        if not isinstance(y, torch.Tensor):
            raise InferError(f"未识别的 torch 输出类型: {type(y)}")
        arr = y.detach().cpu().numpy()
        if arr.ndim != 3 or arr.shape[0] != 1:
            raise InferError(f"torch 输出形状异常: {arr.shape}（期望 (1, rows, anchors)）")
        return arr[0]


class OnnxBackend:
    """ONNX 后端（``runs/onnx/best.onnx``，T7 产物）。

    直接构造 ``onnxruntime.InferenceSession``（不走 ultralytics 的 AutoBackend），
    与 T7 复核脚本口径一致。图内**没有 NMS**（导出时 ``nms=False``），
    所以 NMS 必须由后处理第 1 步做 —— 与 torch 后端共用同一段代码。
    """

    name = BACKEND_ONNX

    def __init__(self, onnx_path: Path, nc: int, nk: int) -> None:
        import onnxruntime as ort

        if not onnx_path.is_file():
            raise InferError(f"ONNX 文件不存在: {onnx_path}")
        self.onnx_path = onnx_path
        so = ort.SessionOptions()
        so.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
        # 与 T7 复核脚本同口径：单线程，保证同一输入逐位可复现
        so.intra_op_num_threads = 1
        so.inter_op_num_threads = 1
        self.session = ort.InferenceSession(
            str(onnx_path), sess_options=so, providers=["CPUExecutionProvider"]
        )
        self.nc = int(nc)
        self.nk = int(nk)
        self.input_name = self.session.get_inputs()[0].name
        print(f"[infer] onnx 后端就绪: {onnx_path}")
        print(f"[infer]   providers={self.session.get_providers()} "
              f"input={self.input_name}{self.session.get_inputs()[0].shape}")

    def run(self, x: np.ndarray) -> "np.ndarray":
        outs = self.session.run(None, {self.input_name: np.ascontiguousarray(x, dtype=np.float32)})
        if len(outs) != 1:
            raise InferError(
                f"ONNX 输出张量数 {len(outs)} != 1（T7 产物是单输出合并张量）"
            )
        arr = np.asarray(outs[0])
        if arr.ndim != 3 or arr.shape[0] != 1:
            raise InferError(f"ONNX 输出形状异常: {arr.shape}（期望 (1, rows, anchors)）")
        return arr[0]


def make_raw_output(backend_name: str, pred: np.ndarray, meta: dict[str, Any],
                    nc: int, nk: int) -> io.RawModelOutput:
    """把后端前向结果包成 :class:`io.RawModelOutput`（**两条后端唯一的交接格式**）。"""
    raw = io.RawModelOutput(
        pred=pred,
        backend=backend_name,
        nc=int(nc),
        nk=int(nk),
        kpt_offset=4 + int(nc),
        imgsz=int(meta["imgsz"]),
        orig_hw=(int(meta["orig_hw"][0]), int(meta["orig_hw"][1])),
        ratio=float(meta["ratio"]),
        pad=(float(meta["pad"][0]), float(meta["pad"][1])),
    )
    return raw.check()


# ---------------------------------------------------------------------------
# 5. 主流程
# ---------------------------------------------------------------------------
def run_inference(
    inputs: list[Path],
    backend: "TorchBackend | OnnxBackend",
    params: pp.PostprocessParams,
    cfg: dict[str, Any],
    *,
    weights_label: str,
    nominal_fps: float,
    single_frame_policy_override: str | None = None,
    per_frame: bool = False,
) -> tuple[list[io.FrameDocument], dict[str, Any]]:
    """在给定输入序列上跑完整链路，返回 ``(帧文档列表, 运行摘要)``。

    ★ 时序追踪器的两种口径（T5 新增 ``per_frame``，默认 False = 旧行为）：

    * ``per_frame=False``（默认）：**每条后端每个序列一个**追踪器，且
      ``begin_sequence(len(inputs))`` 在循环前调用一次 —— 目录输入被当作「一段
      视频」，帧间做跨帧关联。这样「单图」与「短序列」都走同一条明确定义的路径
      （见 ``src/temporal.py`` 模块文档）。
    * ``per_frame=True``：**每张图独立成一段长度为 1 的序列**，循环内
      ``TemporalTracker(params.temporal)`` + ``begin_sequence(1)``，于是每帧都
      命中 ``safety.yaml`` 的 ``temporal.single_frame_policy``（默认 ``exempt``：
      显式豁免 + 抬高 priority 下限）。用于「目录里是一堆互不相关的照片，而不是
      视频帧」的交付批次 —— 否则跨图关联必然失败，草记录会被 ``temporal_unstable``
      成批否决（实测 21 条草记录里 20 条仅因此被否）。

    两种模式都**不跨帧复用状态**：``per_frame`` 下每帧一个全新追踪器，``records``
    与 ``grass_observations`` / ``obs_refs`` 的引用关系在
    :func:`src.postprocess.run_postprocess` 内部逐帧重建，不会留下串帧状态。
    """
    #: 序列模式下的共享追踪器；``per_frame`` 时为 None（每帧新建）。
    tracker: temporal.TemporalTracker | None
    if per_frame:
        tracker = None
        print(
            f"[infer] per_frame=True：每张图独立成 1 帧序列 → "
            f"single_frame_policy={params.temporal.single_frame_policy}"
            f"（window_frames={params.temporal.window_frames}，不做跨图关联）"
        )
    else:
        tracker = temporal.TemporalTracker(params.temporal)
        tracker.begin_sequence(len(inputs))
        print(
            f"[infer] per_frame=False：{len(inputs)} 张视为同一序列（跨帧关联，"
            f"window_frames={params.temporal.window_frames}）"
        )
    docs: list[io.FrameDocument] = []
    #: per_frame 模式下逐帧的时序模式与判定计数（写进摘要，便于验收对账）。
    per_frame_temporal: list[dict[str, Any]] = []
    #: 单张失败隔离（T3）：一张图读不出/前向报错只跳过它，不中断整批。
    failed_inputs: list[str] = []
    t0 = time.time()
    for i, path in enumerate(inputs):
        frame_tracker: temporal.TemporalTracker | None = tracker
        try:
            x, meta = preprocess(path, int(cfg.get("imgsz", 640)))
            pred = backend.run(x)
            raw = make_raw_output(backend.name, pred, meta, backend.nc, backend.nk)
            frame = pp.FrameInput(
                frame_id=path.stem,
                timestamp=round(i / float(nominal_fps), 6),
                frame_index=i,
                source=str(path),
                weights=weights_label,
                config_summary=summarize_config(cfg),
            )
            if per_frame:
                # 每帧一段新序列：len=1 必然 < window_frames → 走 single_frame_policy。
                frame_tracker = temporal.TemporalTracker(params.temporal)
                frame_tracker.begin_sequence(1)
            doc = pp.run_postprocess(raw, params, frame, tracker=frame_tracker)
        except Exception as exc:  # noqa: BLE001 —— 错误隔离并记日志，整批继续
            failed_inputs.append(f"{path}: {type(exc).__name__}: {exc}")
            print(
                f"[infer] ⚠ 第 {i + 1}/{len(inputs)} 张失败 {path}: "
                f"{type(exc).__name__}: {exc}（隔离跳过，继续整批）",
                file=sys.stderr, flush=True,
            )
            continue
        docs.append(doc)
        if per_frame and frame_tracker is not None:
            step6 = doc.diagnostics.get("step6_temporal_consistency", {}) or {}
            snap = frame_tracker.snapshot()
            per_frame_temporal.append({
                "frame_id": str(doc.frame_id),
                "sequence_length": 1,
                "frames_processed": int(snap.get("frames_processed", 1)),
                "single_frame_mode": bool(step6.get("single_frame_mode", True)),
                "single_frame_policy": str(params.temporal.single_frame_policy),
                "n_tracks": int(snap.get("n_tracks", 0)),
                "n_temporal_unstable": int(step6.get("n_temporal_unstable", 0)),
                "n_exempted_single_frame": int(step6.get("n_exempted_single_frame", 0)),
            })
            print(
                f"[infer]   per-frame 第 {i + 1}/{len(inputs)} 张 {path.name}："
                f"1 帧序列，single_frame_mode={step6.get('single_frame_mode')}，"
                f"单帧豁免 {step6.get('n_exempted_single_frame', 0)} 条，"
                f"temporal_unstable {step6.get('n_temporal_unstable', 0)} 条"
            )
    elapsed = time.time() - t0
    if per_frame:
        # 每帧一个追踪器，没有「序列级快照」；这里给一份自描述的等价摘要
        # （键名沿用 snapshot 的核心字段，另加 mode/per_frame 与逐帧明细）。
        temporal_view: dict[str, Any] = {
            "mode": "per_frame",
            "per_frame": True,
            "sequence_length": 1,
            "frames_processed": len(per_frame_temporal),
            "n_sequences": len(per_frame_temporal),
            "single_frame_mode": True,
            "single_frame_policy": params.temporal.single_frame_policy,
            "window_frames": params.temporal.window_frames,
            "n_tracks": sum(int(f["n_tracks"]) for f in per_frame_temporal),
            "frames": per_frame_temporal,
        }
    else:
        assert tracker is not None
        # 默认（序列）口径：保持与 T5 之前**逐键一致**，不额外塞 mode/per_frame
        # （per_frame 开关本身只在开启时才作为 run summary 的键显式记录）。
        temporal_view = tracker.snapshot()
    summary = {
        "n_frames": len(docs),
        "seconds": round(elapsed, 3),
        "seconds_per_frame": round(elapsed / max(1, len(docs)), 4),
        "backend": backend.name,
        "weights": weights_label,
        "nominal_fps": float(nominal_fps),
        "temporal": temporal_view,
    }
    if per_frame:
        # ★ 契约（T5 修复轮）：**只有开启 --per-frame 才追加这两个键**。
        # 默认模式（False）的 run summary 键集合必须与旧版逐键一致 —— 旧版恰好
        # 这 7 个键（基准：runs/ep400/export/杂草/summary.json 的
        # backends.torch.run）。旧键取值在两种模式下语义不变。
        summary["per_frame"] = True
        summary["temporal_mode"] = "per_frame"
    if failed_inputs:
        # 只在真有失败时才加键：成功路径不出现 n_failed_inputs/failed_inputs
        # （temporal 在默认模式下仍是 tracker.snapshot() 原样）。
        summary["n_failed_inputs"] = len(failed_inputs)
        summary["failed_inputs"] = failed_inputs
        print(
            f"[infer] ⚠ {len(failed_inputs)}/{len(inputs)} 张输入处理失败"
            f"（已隔离，未中断整批）",
            file=sys.stderr, flush=True,
        )
    return docs, summary


def summarize_config(cfg: dict[str, Any]) -> dict[str, Any]:
    """把参与本次推理的阈值压成一份可追溯摘要（写进每帧的 ``config`` 字段）。"""
    return {
        "source": "configs/safety.yaml（命令行 --set 覆盖后）",
        "nms": {
            "conf_threshold": float(cfg["nms"]["conf_threshold"]),
            "iou_threshold": float(cfg["nms"]["iou_threshold"]),
            "max_det": int(cfg["nms"]["max_det"]),
            "class_agnostic": bool(cfg["nms"]["class_agnostic"]),
        },
        "class_gate": {
            "min_class_conf": float(cfg["class_gate"]["min_class_conf"]),
            "min_margin": float(cfg["class_gate"]["min_margin"]),
        },
        "keypoint_gate": {
            "box_tolerance_px": float(cfg["keypoint_gate"]["box_tolerance_px"]),
            "min_kp_conf": float(cfg["keypoint_gate"]["min_kp_conf"]),
        },
        "safety_zone": {
            "geometry": str(cfg["safety_zone"]["geometry"]),
            "ellipse_axis_ratio": float(cfg["safety_zone"]["ellipse_axis_ratio"]),
            "margin_mm": float(cfg["safety_zone"]["margin_mm"]),
        },
        "offset": {
            "r_spot_mm": float(cfg["offset"]["r_spot_mm"]),
            "min_tol_mm": float(cfg["offset"]["min_tol_mm"]),
            "max_offset_mm": float(cfg["offset"]["max_offset_mm"]),
            "mm_per_px": float(cfg["offset"]["mm_per_px"]),
            "below_min_tol_action": str(cfg["offset"]["below_min_tol_action"]),
        },
        "temporal": {
            "window_frames": int(cfg["temporal"]["window_frames"]),
            "single_frame_policy": str(cfg["temporal"]["single_frame_policy"]),
            "single_frame_priority_floor": int(cfg["temporal"]["single_frame_priority_floor"]),
        },
    }


# ---------------------------------------------------------------------------
# 6. 输出：JSONL + 摘要
# ---------------------------------------------------------------------------
def write_jsonl(docs: Sequence[io.FrameDocument], out_path: Path) -> int:
    """每行一个 ``FrameDocument``（UTF-8 无 BOM），返回写出的行数。"""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    n = 0
    with out_path.open("w", encoding="utf-8", newline="\n") as fh:
        for doc in docs:
            fh.write(json.dumps(doc.to_dict(), ensure_ascii=False))
            fh.write("\n")
            n += 1
    return n


def print_frame_brief(doc: io.FrameDocument) -> None:
    """打印一帧的可读摘要（不打印大段张量）。"""
    d = doc.to_dict()
    print(f"\n[infer] 帧 {d['frame_id']}（index={d['frame_index']}, backend={d['backend']}）")
    print(f"[infer]   记录 {d['n_records']} 条：目标 {d['n_targets']}，"
          f"vision_pass {d['n_vision_pass']}")
    for rec in doc.records:
        kp = "无" if rec.kp is None else f"({rec.kp[0]:.1f},{rec.kp[1]:.1f})"
        kp_conf = "—" if rec.kp_conf is None else f"{rec.kp_conf:.4f}"
        offset = "—" if rec.allowed_offset is None else f"{rec.allowed_offset:.3f}mm"
        print(
            f"[infer]     {rec.class_name:9s} conf={rec.class_conf:.4f} "
            f"kp={kp:>16s} kp_conf={kp_conf:>7s} allowed={offset:>10s} "
            f"priority={rec.priority:>2d} pass={str(rec.vision_pass):5s} "
            f"veto={rec.veto_reason}"
        )
    print(f"[infer]   🔒 fire_allowed = null（{io.FIRE_ALLOWED_OWNER}）：{io.VISION_LAYER_NOTE}")


def aggregate_summary(docs: Sequence[io.FrameDocument], run_summary: dict[str, Any],
                      params: pp.PostprocessParams) -> dict[str, Any]:
    """整批的汇总统计（**不是**性能指标，仅用于核对链路是否走通，C7）。"""
    n_records = sum(len(d.records) for d in docs)
    veto: dict[str, int] = {r: 0 for r in io.VETO_REASONS}
    prio: dict[str, int] = {}
    protected_records = 0
    protected_with_kp = 0
    grass_records = 0
    for doc in docs:
        for rec in doc.records:
            for reason in set(rec.veto_reasons):
                veto[reason] = veto.get(reason, 0) + 1
            key = str(int(rec.priority))
            prio[key] = prio.get(key, 0) + 1
            if rec.is_target:
                grass_records += 1
            else:
                protected_records += 1
                if rec.kp is not None:
                    protected_with_kp += 1
    return {
        "backend": run_summary["backend"],
        "n_frames": run_summary["n_frames"],
        "n_records": n_records,
        "n_grass_records": grass_records,
        # ★ T3 改名：n_asparagus_records → n_protected_records（来源已泛化为全部保护区作物）
        "n_protected_records": protected_records,
        # ★ 硬门控的可观测断言：必须为 0
        "n_protected_records_with_kp": protected_with_kp,
        "n_vision_pass": sum(1 for d in docs for r in d.records if r.vision_pass),
        "veto_reason_counts": veto,
        "priority_counts": prio,
        "seconds": run_summary["seconds"],
        "temporal": run_summary["temporal"],
        "fire_allowed": None,
        "fire_allowed_owner": io.FIRE_ALLOWED_OWNER,
        "fire_allowed_note": io.FIRE_ALLOWED_NOTE,
        "vision_layer": io.VISION_LAYER_NOTE,
        "data_note": io.DATA_NOTE,
        "noise_data_only": noise_data_only(run_summary["weights"]),
    }


def verify_structure_consistency(
    docs_torch: Sequence[io.FrameDocument], docs_onnx: Sequence[io.FrameDocument]
) -> dict[str, Any]:
    """证明「两条后端产出同一份结构化输出格式」。

    做法：把两份输出各自 ``to_dict()``，再用 :func:`io_schema.compare_structure`
    逐层比较**结构签名**（键集合 + 叶子类型名），**忽略具体数值**。
    数值允许在容差内不同（T7 实测 max|Δ| ≈ 2.7e-4），结构必须完全相同。

    若记录条数不同（两条后端的 NMS 结果可能因数值差异而相差一两个框），
    仍可比较「逐记录」的结构：只要任意一对记录结构一致，且帧级结构一致即可。
    """
    diffs: list[str] = []
    if len(docs_torch) != len(docs_onnx):
        diffs.append(f"帧数不同: torch={len(docs_torch)} onnx={len(docs_onnx)}")
    for dt, dn in zip(docs_torch, docs_onnx):
        a, b = dt.to_dict(), dn.to_dict()
        # 帧级：忽略与「条数/数值」相关的键，只比结构
        diffs.extend(io.compare_structure(a, b, path=f"$.{dt.frame_id}"))
        if dt.records and dn.records:
            diffs.extend(io.compare_structure(
                dt.records[0].to_dict(), dn.records[0].to_dict(),
                path=f"$.{dt.frame_id}.records[0]",
            ))
        # 芦笋记录（若有）也单独比一次：它的 kp 必须两边都是 null
        for rec_t, rec_n in zip(dt.records, dn.records):
            if not rec_t.is_target:
                diffs.extend(io.compare_structure(
                    rec_t.to_dict(), rec_n.to_dict(),
                    path=f"$.{dt.frame_id}.records[{rec_t.class_name}]",
                ))
    sig = {
        "torch_frame": io.structure_signature(docs_torch[0].to_dict()) if docs_torch else None,
        "onnx_frame": io.structure_signature(docs_onnx[0].to_dict()) if docs_onnx else None,
    }
    return {
        "identical": not diffs,
        "diffs": diffs,
        "checked_frames": min(len(docs_torch), len(docs_onnx)),
        "signature_equal": sig["torch_frame"] == sig["onnx_frame"],
        "method": (
            "对两后端输出的 to_dict() 递归比较结构签名（键集合 + 叶子类型名），忽略数值；"
            "数值差异由 T7 的数值等价报告负责（容差内允许不同）"
        ),
        "signature": sig,
    }


# ---------------------------------------------------------------------------
# 7. CLI
# ---------------------------------------------------------------------------
def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description=(
            "除草机 框选+类别条件关键点 推理入口（识别侧第一层门控；"
            "最终 fire_allowed 由控制侧判定；数据=2026-11 打标 90 训/18 验 val⊂train）"
        ),
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    p.add_argument("--input", type=Path, required=True,
                   help="单张图片，或包含图片的目录（目录 = 序列输入，按文件名排序）")
    p.add_argument("--backend", choices=(BACKEND_TORCH, BACKEND_ONNX, BACKEND_BOTH),
                   default=BACKEND_TORCH,
                   help="推理后端；both = 两条后端各跑一遍并比对结构一致性")
    p.add_argument("--weights", type=Path, default=DEFAULT_WEIGHTS, help="PyTorch 权重 .pt")
    p.add_argument("--onnx", type=Path, default=DEFAULT_ONNX, help="ONNX 模型（T7 产物）")
    p.add_argument("--config", type=Path, default=DEFAULT_SAFETY_CFG,
                   help="阈值配置 yaml（真源，C5）")
    p.add_argument("--set", dest="overrides", action="append", default=[],
                   metavar="KEY=VALUE",
                   help="覆盖配置项（如 --set offset.min_tol_mm=2.0）；可重复")
    p.add_argument("--imgsz", type=int, default=None, help="网络输入边长（默认取 export.yaml）")
    p.add_argument("--limit", type=int, default=0, help="最多处理前 N 张（0 = 全部）")
    p.add_argument("--fps", type=float, default=DEFAULT_NOMINAL_FPS,
                   help="序列输入的标称帧率，仅用于填 timestamp")
    p.add_argument("--out", type=Path, default=None,
                   help=f"输出目录（默认 {DEFAULT_OUT_DIR}）；JSONL 与其摘要写在这里")
    p.add_argument("--tag", default="", help="输出文件名后缀标签（便于区分 runs）")
    p.add_argument("--no-write", action="store_true", help="不落盘，只打印")
    p.add_argument("--no-records", action="store_true", help="只打印统计，不逐帧打印记录")
    p.add_argument("--json", action="store_true", help="把运行摘要以 JSON 打印到 stdout 末尾")
    p.add_argument("--draw", action="store_true",
                   help="绘制可视化标注图（框 + 中文类别名 + 草类关键点；asparagus 只框不出点）"
                        "。不给本开关时输出与旧行为完全一致")
    p.add_argument("--draw-out", type=Path, default=None,
                   help="标注图输出目录（默认 <out>/annotated）；与 --out 同目录即图与 JSONL 同处")
    p.add_argument("--per-frame", action="store_true",
                   help="目录/多图输入时**每张图独立成一段长度 1 的序列**（逐帧走 safety.yaml 的 "
                        "temporal.single_frame_policy，默认 exempt），避免把互不相关的照片串成"
                        "视频后成批触发 temporal_unstable。默认关闭（目录 = 一段序列，旧行为）")
    return p.parse_args(argv)


def _resolve(path: Path) -> Path:
    return path if path.is_absolute() else (PROJECT_ROOT / path).resolve()


def _load_export_imgsz() -> int:
    """``--imgsz`` 未给时取 ``configs/export.yaml`` 的 imgsz（与训练/导出保持一致）。"""
    p = PROJECT_ROOT / "configs" / "export.yaml"
    if not p.is_file():
        raise InferError(f"缺少 {p}，无法确定 imgsz；请用 --imgsz 显式指定")
    with p.open("r", encoding="utf-8") as fh:
        cfg = yaml.safe_load(fh) or {}
    if "imgsz" not in cfg:
        raise InferError(f"{p} 缺少 imgsz 键；请用 --imgsz 显式指定")
    return int(cfg["imgsz"])


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    imgsz = int(args.imgsz) if args.imgsz is not None else _load_export_imgsz()
    out_dir = _resolve(args.out) if args.out is not None else DEFAULT_OUT_DIR
    weights = _resolve(args.weights)
    onnx_path = _resolve(args.onnx)
    cfg_path = _resolve(args.config)

    print("=" * 78)
    print("除草机 推理入口（识别侧第一层门控）")
    print("数据口径：2026-11 打标 90 张（train 90 全量 / val 18 张 seed=42 抽样，val⊂train，指标仅作趋势参考）")
    print("原噪声数据备份于 data_noise/；任何数值不代表模型性能或安全结论（C7）")
    print(f"🔒 最终 fire_allowed 由控制侧判定，本程序不产出、不推断（{io.FIRE_ALLOWED_OWNER}）")
    print("=" * 78)
    print(f"[infer] python    = {sys.executable}")
    print(f"[infer] project   = {PROJECT_ROOT}")
    print(f"[infer] config dir= {CONFIG_DIR}")
    print(f"[infer] torch     = {torch.__version__}")
    print(f"[infer] 阈值配置  = {cfg_path}")

    # ---- 配置（C5：全部阈值来自 safety.yaml，命令行只做白名单覆盖）----
    try:
        cfg = safety_mod.load_safety_config(cfg_path)
        cfg = apply_overrides(cfg, args.overrides)
    except Exception as exc:  # noqa: BLE001
        print(f"[infer] ❌ 配置加载失败：{type(exc).__name__}: {exc}", file=sys.stderr)
        return 2
    cfg["imgsz"] = imgsz  # 写进 config 摘要（不覆盖 safety.yaml 的任何键）
    if args.overrides:
        print(f"[infer] 配置覆盖 = {args.overrides}")

    try:
        params = pp.PostprocessParams.from_config(cfg)
    except Exception as exc:  # noqa: BLE001
        print(f"[infer] ❌ 后处理参数非法：{type(exc).__name__}: {exc}", file=sys.stderr)
        return 2
    print(f"[infer] 七步管线 = {' → '.join(pp.PIPELINE_STEPS)}")

    # ---- 输入 ----
    try:
        inputs = collect_inputs(_resolve(args.input), args.limit)
    except InferError as exc:
        print(f"[infer] ❌ {exc}", file=sys.stderr)
        return 2
    mode = "单图" if len(inputs) == 1 else f"序列（{len(inputs)} 帧）"
    if args.per_frame and len(inputs) > 1:
        mode = f"逐帧独立（{len(inputs)} 张 × 1 帧）"
    print(f"[infer] 输入      = {mode}，来自 {_resolve(args.input)}")
    print(f"[infer] per_frame = {args.per_frame}（"
          + ("每张图独立成 1 帧序列，不做跨图关联；单帧策略 "
             f"{params.temporal.single_frame_policy}"
             if args.per_frame else "目录 = 一段序列，跨帧关联")
          + "）")
    if len(inputs) < params.temporal.window_frames and not args.per_frame:
        print(
            f"[infer] ⚠ 帧数 {len(inputs)} < temporal.window_frames="
            f"{params.temporal.window_frames} → 进入单帧模式，策略="
            f"{params.temporal.single_frame_policy}（priority 下限 "
            f"{params.temporal.single_frame_priority_floor}）"
        )

    # ---- 后端 ----
    backends_to_run: list[str] = (
        list(BACKENDS) if args.backend == BACKEND_BOTH else [args.backend]
    )
    docs_by_backend: dict[str, list[io.FrameDocument]] = {}
    summaries: dict[str, dict[str, Any]] = {}
    torch_backend: TorchBackend | None = None
    try:
        if BACKEND_TORCH in backends_to_run:
            torch_backend = TorchBackend(weights)
        for name in backends_to_run:
            if name == BACKEND_TORCH:
                assert torch_backend is not None
                backend: Any = torch_backend
                label = str(weights)
            else:
                if torch_backend is None:
                    # 只用 onnx 时也要知道 nc/nk —— 从 ONNX 输出行数反推：
                    # rows = 4 + nc + nk，nk 由 schema 固定，故 nc = rows - 4 - nk。
                    nc, nk = _infer_nc_nk_from_onnx(onnx_path)
                else:
                    nc, nk = torch_backend.nc, torch_backend.nk
                backend = OnnxBackend(onnx_path, nc, nk)
                label = str(onnx_path)
            docs, run_summary = run_inference(
                inputs, backend, params, cfg,
                weights_label=label, nominal_fps=float(args.fps),
                per_frame=bool(args.per_frame),
            )
            docs_by_backend[name] = docs
            summaries[name] = aggregate_summary(docs, run_summary, params)
            summaries[name]["run"] = run_summary
            print(f"[infer] ✓ {name} 后端完成：{len(docs)} 帧 / "
                  f"{run_summary['seconds']:.2f}s（{run_summary['seconds_per_frame']:.3f}s/帧）")
    except InferError as exc:
        print(f"[infer] ❌ {exc}", file=sys.stderr)
        return 2
    except Exception as exc:  # noqa: BLE001 —— 不静默通过
        print(f"[infer] ❌ 推理失败：{type(exc).__name__}: {exc}", file=sys.stderr)
        return 3

    # 隔离后若一帧都不剩，这批就是坏批 → 非 0 退出（批次脚本据此停批）。
    if inputs and all(len(d) == 0 for d in docs_by_backend.values()) and any(
        s.get("n_failed_inputs") for s in summaries.values()
    ):
        print("[infer] ❌ 全部输入均处理失败（见上），本批判定失败", file=sys.stderr)
        return 5

    # ---- 逐帧打印 ----
    if not args.no_records:
        for name in backends_to_run:
            for doc in docs_by_backend[name]:
                print_frame_brief(doc)

    # ---- 落盘 ----
    written: dict[str, Any] = {}
    if not args.no_write:
        out_dir.mkdir(parents=True, exist_ok=True)
        suffix = f"_{args.tag}" if args.tag else ""
        for name in backends_to_run:
            jsonl_path = out_dir / f"records_{name}{suffix}.jsonl"
            n = write_jsonl(docs_by_backend[name], jsonl_path)
            written[f"{name}_jsonl"] = {"path": str(jsonl_path), "lines": n,
                                        "bytes": jsonl_path.stat().st_size}
            print(f"[infer] 已写出 {n} 行 JSONL: {jsonl_path}")

    # ---- 可视化标注（--draw；不给开关时整段跳过，输出与旧行为完全一致）----
    draw_info: dict[str, Any] | None = None
    if args.draw:
        if args.no_write:
            print("[draw] ⚠ --no-write 与 --draw 同时给定 → 跳过标注图落盘", file=sys.stderr)
        else:
            import src.annotate_draw as annotate

            # 只画主后端（torch 优先）：both 时两条后端文件名相同，重复画会互相覆盖。
            primary = BACKEND_TORCH if BACKEND_TORCH in backends_to_run else backends_to_run[0]
            docs_primary = docs_by_backend[primary]
            draw_out = (_resolve(args.draw_out) if args.draw_out is not None
                        else out_dir / "annotated")
            draw_out.mkdir(parents=True, exist_ok=True)
            n_img = n_box = n_kp = 0
            n_passable = n_vetoed = n_protected = 0
            # ★ T7：标签几何聚合（此前只在逐图 stats 里，批量交付无法从 summary 审计）。
            #   n_other_boxes = 其他类别框数；label_boxes = 实际写出的标签矩形数（求和）；
            #   n_label_overlaps = 互压对数；n_labels_skipped = 放不下而跳过的标签数。
            n_other = n_label_boxes = n_label_overlaps = n_labels_skipped = 0
            draw_veto_counts: dict[str, int] = {}
            drawn: list[str] = []
            draw_failed: list[str] = []
            for doc in docs_primary:
                src_path = Path(doc.source)
                try:
                    stats = annotate.draw_document(src_path, doc, draw_out / src_path.name)
                except Exception as exc:  # noqa: BLE001 —— 单张绘制失败隔离，不中断整批
                    draw_failed.append(f"{doc.frame_id}: {type(exc).__name__}: {exc}")
                    print(
                        f"[draw] ⚠ 绘制失败 {doc.frame_id}（{src_path}）: "
                        f"{type(exc).__name__}: {exc}（隔离跳过，继续整批）",
                        file=sys.stderr, flush=True,
                    )
                    continue
                n_img += 1
                n_box += int(stats["n_boxes"])
                n_kp += int(stats["n_keypoints"])
                n_passable += int(stats.get("n_passable_grass", 0))
                n_vetoed += int(stats.get("n_vetoed_grass", 0))
                n_protected += int(stats.get("n_protected_boxes", 0))
                n_other += int(stats.get("n_other_boxes", 0))
                n_label_boxes += len(stats.get("label_boxes") or [])
                n_label_overlaps += int(stats.get("n_label_overlaps", 0))
                n_labels_skipped += int(stats.get("n_labels_skipped", 0))
                for reason, cnt in (stats.get("veto_reason_counts") or {}).items():
                    key = str(reason)
                    draw_veto_counts[key] = draw_veto_counts.get(key, 0) + int(cnt)
                drawn.append(src_path.name)
            if n_img != len(docs_primary):
                print(
                    f"[draw] ⚠ 标注图 {n_img} 张 != 记录帧数 {len(docs_primary)}"
                    f"（与 JSONL 未做到 1:1，绘制失败 {len(draw_failed)} 张）",
                    file=sys.stderr, flush=True,
                )
            print(f"[draw] ✓ 标注图 {n_img}/{len(docs_primary)} 张 → {draw_out}"
                  f"（框 {n_box} / 关键点 {n_kp}，绘制失败 {len(draw_failed)}）")
            # ★ T5：让人一眼看出「可打击 x 条、否决 y 条」——关键点只画在可打击记录上。
            print(f"[draw]   可打击 {n_passable} 条 / 否决 {n_vetoed} 条 / "
                  f"保护区作物 {n_protected} 条；关键点 {n_kp} 个（只在可打击记录上）")
            print(f"[draw]   标签几何：其他类别框 {n_other} / 标签矩形 {n_label_boxes} / "
                  f"标签互压 {n_label_overlaps} / 标签跳过 {n_labels_skipped}")
            print(f"[draw]   否决原因计数 = {draw_veto_counts}")
            draw_info = {
                "backend": primary,
                "out": str(draw_out),
                "n_images": n_img,
                "n_frames": len(docs_primary),
                "n_failed": len(draw_failed),
                "failed": draw_failed,
                "n_boxes": n_box,
                "n_keypoints": n_kp,
                # ★ T5 新增：可打击 / 否决 / 保护区 三条计数与否决原因分桶
                "n_passable_grass": n_passable,
                "n_vetoed_grass": n_vetoed,
                "n_protected_boxes": n_protected,
                # ★ T7 新增：标签几何聚合（各图求和；label_boxes 是标签矩形**个数**）
                "n_other_boxes": n_other,
                "label_boxes": n_label_boxes,
                "n_label_overlaps": n_label_overlaps,
                "n_labels_skipped": n_labels_skipped,
                "veto_reason_counts": draw_veto_counts,
                "files": sorted(drawn),
                "font": annotate.font_status(),
                "display_names": dict(annotate.DISPLAY_NAMES_ZH),
            }

    # ---- 两后端结构一致性（--backend both 时自动做）----
    structure: dict[str, Any] | None = None
    if len(backends_to_run) == 2:
        structure = verify_structure_consistency(
            docs_by_backend[BACKEND_TORCH], docs_by_backend[BACKEND_ONNX]
        )
        print("\n[infer] ---- 两后端结构一致性（键集合 + 类型名，忽略数值）----")
        print(f"[infer]   identical = {structure['identical']}  "
              f"checked_frames = {structure['checked_frames']}  "
              f"signature_equal = {structure['signature_equal']}")
        if structure["diffs"]:
            for d in structure["diffs"][:20]:
                print(f"[infer]   ✗ {d}")
        else:
            print("[infer]   ✓ torch 与 onnx 的结构化输出结构完全一致")
        summaries["structure_check"] = structure

    # ---- 摘要落盘 ----
    report = {
        "inputs": [str(p) for p in inputs],
        "n_inputs": len(inputs),
        "mode": mode,
        "backend_requested": args.backend,
        "imgsz": imgsz,
        "config_path": str(cfg_path),
        "config_overrides": list(args.overrides),
        "pipeline_steps": list(pp.PIPELINE_STEPS),
        "backends": summaries,
        "written": written,
        "fire_allowed": None,
        "fire_allowed_owner": io.FIRE_ALLOWED_OWNER,
        "fire_allowed_note": io.FIRE_ALLOWED_NOTE,
        "vision_layer": io.VISION_LAYER_NOTE,
        "data_note": io.DATA_NOTE,
        "noise_data_only": noise_data_only(
            str(weights) if BACKEND_TORCH in backends_to_run else str(onnx_path)
        ),
    }
    if args.per_frame:
        # ★ 契约（T5 修复轮）：**只有开启 --per-frame 才追加这两个顶层键**；
        # 默认模式的 summary.json 顶层键集合必须与旧版一致（旧版没有这两个键）。
        report["per_frame"] = True
        report["temporal_mode"] = "per_frame"
    if draw_info is not None:
        # 只在 --draw 时追加：不加开关的 summary.json 键集合与旧版一致。
        report["draw"] = draw_info
    # ---- 摘要落盘（受 configs/safety.yaml 的 output.write_summary 控制）----
    # 为什么把摘要也做成可配：JSONL 是**接口契约**（每行一个 FrameDocument），必须写；
    # 而 summary.json 只是人眼核对用的副产品，某些流水线场景不需要它。
    # 关掉它（--set output.write_summary=false）不影响 JSONL 与任何判定。
    write_summary = bool(cfg.get("output", {}).get("write_summary", True))
    if not args.no_write and write_summary:
        suffix = f"_{args.tag}" if args.tag else ""
        summary_path = out_dir / f"summary{suffix}.json"
        summary_path.parent.mkdir(parents=True, exist_ok=True)
        summary_path.write_text(
            json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        report["written"]["summary_json"] = {"path": str(summary_path),
                                            "bytes": summary_path.stat().st_size}
        print(f"[infer] 已写出摘要: {summary_path}")
    elif not args.no_write:
        print("[infer] output.write_summary=false → 跳过写 summary.json（JSONL 照写）")

    # ---- 汇总 ----
    print("\n" + "=" * 78)
    print("汇总（2026-11 真实数据，val⊂train 指标仅作趋势参考；不是性能/安全结论，C7）")
    print("=" * 78)
    for name in backends_to_run:
        s = summaries[name]
        print(f"[infer] {name}: 帧={s['n_frames']} 记录={s['n_records']} "
              f"(草 {s['n_grass_records']} / 保护区作物 {s['n_protected_records']}) "
              f"vision_pass={s['n_vision_pass']}")
        print(f"[infer]   veto 计数 = {s['veto_reason_counts']}")
        print(f"[infer]   priority 分布 = {s['priority_counts']}")
        print(f"[infer]   ★ 保护区作物记录里带关键点的条数 = {s['n_protected_records_with_kp']}（必须为 0）")
    print(f"[infer] per_frame = {args.per_frame}（"
          + ("每张图独立 1 帧序列；single_frame_policy="
             f"{params.temporal.single_frame_policy}"
             if args.per_frame else "目录 = 一段序列，跨帧关联")
          + "）")
    if structure is not None:
        print(f"[infer] 两后端结构一致 = {structure['identical']}")
    print(f"[infer] 🔒 本程序不产出 fire_allowed；最终放火许可由控制侧判定"
          f"（vision_pass && control_safety_check && hardware_interlock）")
    print(f"[infer] 说明：{io.VISION_LAYER_NOTE}；{io.DATA_NOTE[:40]}…")
    print("=" * 78)

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2, default=str))

    # 退出码：结构不一致算失败（这是验收项之一，不能静默通过）
    if structure is not None and not structure["identical"]:
        print("[infer] ❌ 两后端结构化输出结构不一致（见上）", file=sys.stderr)
        return 4
    return 0


def _infer_nc_nk_from_onnx(onnx_path: Path) -> tuple[int, int]:
    """只用 ONNX 时，从输出行数反推 ``(nc, nk)``（nk 由 schema 固定）。"""
    import onnxruntime as ort

    if not onnx_path.is_file():
        raise InferError(f"ONNX 文件不存在: {onnx_path}")
    sess = ort.InferenceSession(str(onnx_path), providers=["CPUExecutionProvider"])
    shape = sess.get_outputs()[0].shape
    if len(shape) != 3 or not isinstance(shape[1], int):
        raise InferError(f"ONNX 输出形状无法反推 nc/nk: {shape}")
    nk = schema.NUM_KEYPOINTS * schema.KEYPOINT_DIM
    nc = int(shape[1]) - 4 - nk
    if nc <= 0:
        raise InferError(f"ONNX 输出 rows={shape[1]} 反推得 nc={nc} <= 0，结构异常")
    return nc, nk


if __name__ == "__main__":
    raise SystemExit(main())
