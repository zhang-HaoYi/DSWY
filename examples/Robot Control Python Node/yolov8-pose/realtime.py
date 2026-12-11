"""实机程序（realtime.py）—— 采集/预处理/株级跟踪 + 模型加载/帧循环/窗口/输出（T3 整合）。

定位（方案 docs/compose/plans/2026-11-26-实机程序-realtime-py.md）
=================================================================
本文件是实机程序单文件入口（T1 采集+预处理、T2 保护作物跟踪、T3 主程序整合）。
r3 起帧循环为**异步双阶段管线**：采集/输出/显示留在主线程，前向与门控拆到两个
后台工作线程上并行，三个有界队列（``queue.Queue(maxsize=4)``）衔接，``None`` 作
阶段哨兵（帧对象永不是 None）：

    主线程 read ──in_q──> [infer 线程 realtime-infer：
                            preprocess_ndarray（与 infer.preprocess 逐位等价的 ndarray 入口）
                            → 前向（torch GPU 默认 / onnx 可选，import 复用 infer.py 的后端类）
                            → make_raw_output]
                  ──mid_q──> [gate 线程 realtime-gate（草种/保护作物跟踪状态只归本线程，无锁）：
                                make_frame_input → src.postprocess.run_postprocess（七步管线，零改动，C2；
                                depth_ctx 由 src.depth3d.build_depth_context 在本阶段构建 —— 深度上下文：
                                三维打击门控 + 关键点相机系三维坐标 xyz；C8：有深度（RealSense）时门控走
                                3D 相机系毫米，无深度（目录模式）/ infer.py 走原 2D 占位 mm_per_px 路径，
                                行为不变）
                                → ProtectedCropTracker（保护作物株级时序 id，C5）
                                → compute_kp_xyz → compute_crop_xyzs（关键点/保护区盒的相机系
                                  三维坐标 xyz，供控制台与增强通道传输，C8）]
                  ──out_q──> 主线程：FPS EMA（按 read 时刻）→ 格式化控制台行 + realtime_tracks.jsonl
                              增强通道（rtv2.0：首行 header 懒写一次 + 每帧一行 frame，
                              frame 行有 i/t/c/w/l 五字段（l 为红点行），目标 3D 一等公民 k=[x,y,z,conf]）
                              → --record 契约 v2.0 JSONL → 深度显示灰度映射（src.depth3d）
                              → cv2 双窗口（RGB 叠加 + 深度上色），ESC/q 退出

不死锁不变量：主线程每轮**先排空 out_q（get_nowait）→ 再 read → 再向 in_q 放帧
（阻塞背压）**；单帧异常在阶段内隔离为 ``{"error","stage","frame"}`` 结果项传到
主线程按原口径计数打印，不杀工作线程；收尾 stop_ev → 非阻塞补哨兵 → join →
关采集源/窗口/输出句柄（见 run_frame_loop docstring）。

与 infer.py 的关系
------------------
* 预处理口径**逐行复刻** ``infer.py::preprocess``（L227-254），唯一差别是输入为
  BGR ndarray（实机采集产物，不落盘读回）。
* 后端组装 **import 复用** ``infer.TorchBackend`` / ``infer.OnnxBackend`` /
  ``infer.make_raw_output`` / ``infer._infer_nc_nk_from_onnx``（C1：实机功能全部
  以 import 复用实现，不复制代码）。唯一偏差是 :class:`RealtimeTorchBackend` 的
  **设备放置**：infer.py 的 deepcopy 模型停在 CPU（实测 nc=4/nk=9 正常、CPU 稳态
  前向 ~0.08s），实机要 GPU 实时帧率，故加载后 ``.to("cuda")`` + run 内搬运输入
  + CUDA 预热（实测首帧 ~15s，不预热会打爆首帧 fps；预热后 ~0.013s）。
* 默认权重 **runs/ep400/weights/best.pt**、ONNX **runs/ep400/export/best.onnx**
  （纠正 infer.py 的噪声时代 t3_fix/onnx 旧默认；infer.py 文件本身不动，C1）。

时序口径
--------
* 草种内部时序门控（src/temporal.py，C6 原样保留）：run_postprocess 的
  TemporalTracker.begin_sequence 需要序列长度 n。实机是**无限流**，帧数未知，
  传 :data:`REALTIME_SEQUENCE_LENGTH`（10**9）表示「序列不结束」→ 永远不进
  single_frame 模式，草种按 window_frames 正常做跨帧门控；目录模式传实际帧数
  （与 infer.py 默认序列口径一致）。
* 保护作物株级 id（ProtectedCropTracker，C5）：与草种 tracker 无关，跨整个
  运行期持续。

硬约束
------
* **C3 责任边界**：fire_allowed/control_safety_check/hardware_interlock 恒 null；
  保护作物记录 priority=-1 不进候选。
* **C4 导入序列**：import src._bootstrap → ensure_ultralytics_config_dir() →
  之后才允许 import ultralytics / torch / infer / 模型相关模块。
* **C7 契约 v2.0 不扩展**：--record 逐帧 FrameDocument.to_dict() 原样 JSONL；
  crop_id / 三维坐标 xyz 等增强信息只进 :data:`TRACKS_OUT_DEFAULT` 增强通道。
* **C8 深度经 src/depth3d 提供三维门控、显示与三维坐标**：深度数据（depth
  ndarray + 完整内参 + depth_scale）经 src/depth3d 的出路 ——
  ①三维打击门控（``build_depth_context`` → ``run_postprocess(depth_ctx=...)``，
  有深度时第 4 步在相机坐标系毫米域量距离；无深度/infer.py 走原 2D 占位
  mm_per_px 路径，行为不变）；②显示（深度上色窗口的灰度映射与无效掩码）；
  ③关键点/保护区盒相机系三维坐标（控制台 ``xyz=`` 行与 realtime_tracks.jsonl
  v2 通道的条目 xyz，供传输使用）。
  模型前向输入只有 Frame.color（深度不进 preprocess_ndarray）。

用法
----
    ..\\.venv\\python3.12.7\\Scripts\\python.exe realtime.py --source realsense
    ..\\.venv\\python3.12.7\\Scripts\\python.exe realtime.py --source data\\images\\val --max-frames 10 --no-display
    ..\\.venv\\python3.12.7\\Scripts\\python.exe realtime.py --source data\\images\\val --record --tracks-out <path>
"""

from __future__ import annotations

import argparse
import json
import math
import queue
import sys
import threading
import time
from dataclasses import dataclass, field, replace as dc_replace
from pathlib import Path
from typing import Any, Final, Sequence

# ---------------------------------------------------------------------------
# 0. 路径与 vendored ultralytics —— 必须最先执行（C4，硬约束：导入顺序固定）
#    写法与 infer.py L60-68 逐行对齐。
# ---------------------------------------------------------------------------
PROJECT_ROOT = Path(__file__).resolve().parent
if str(PROJECT_ROOT) not in sys.path:
    sys.path.insert(0, str(PROJECT_ROOT))

import src._bootstrap as boot  # noqa: E402  —— 导入即把 third_party 放到 sys.path[0]

# 项目内配置目录：规避 C:\Users\...\settings.json 的写权限拒绝噪音（T1 记录）。
# 必须在 import ultralytics / infer 之前调用（C4）。
CONFIG_DIR = boot.ensure_ultralytics_config_dir()

import numpy as np  # noqa: E402
import torch  # noqa: E402  —— 后端设备放置用（C4 序列之后）

# ---------------------------------------------------------------------------
# 模型相关模块（C4：以上序列之后才允许出现；infer 依赖 torch/ultralytics，也在其后）
# ---------------------------------------------------------------------------
import cv2  # noqa: E402
import yaml  # noqa: E402
import src.depth3d as depth3d  # noqa: E402  —— 纯 numpy 深度三维/显示映射（C4 序列之后）
import src.io_schema as io  # noqa: E402
import src.keypoint_schema as schema  # noqa: E402
import src.laser_detector as laser_detector  # noqa: E402  —— 红点（激光光点）检测（纯 numpy+cv2）
import src.postprocess as pp  # noqa: E402
import src.safety as safety_mod  # noqa: E402
import src.temporal as temporal_mod  # noqa: E402  —— 只 import 复用 box_iou 纯函数（C1）
import infer as infer_mod  # noqa: E402  —— C1 import 复用：TorchBackend/OnnxBackend/make_raw_output

#: 与 infer.py::IMAGE_SUFFIXES 一致的目录模式支持扩展名
IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png", ".bmp", ".webp"}
DEFAULT_IMGSZ = 640  # configs/export.yaml::imgsz 同值；export.yaml 缺失时的兜底（有告警）

# ---------------------------------------------------------------------------
# T3 默认值（纠正 infer.py 的噪声时代旧默认；方案第 4 节关键决策）
# ---------------------------------------------------------------------------
#: 默认 torch 权重：2026-11-90 真实数据模型（**不是** infer.py 的 runs/t3_fix）
DEFAULT_WEIGHTS: Final[Path] = PROJECT_ROOT / "runs" / "2026-11-90" / "weights" / "best.pt"
#: 默认 ONNX：2026-11-90 导出产物（**不是** infer.py 的 runs/onnx）
DEFAULT_ONNX: Final[Path] = PROJECT_ROOT / "runs" / "2026-11-90" / "export" / "best.onnx"
#: 增强通道输出文件名默认值（cwd 下；验收时用 --tracks-out 指到临时目录）
TRACKS_OUT_DEFAULT: Final[str] = "realtime_tracks.jsonl"
#: 增强通道协议版本（rtv2.0 = 极简帧行 + 头信息只说一次 + 3D 一等公民；
#: header 行以 ``hdr`` 键为标志，frame 行含 i/t/c/w/l 五字段（l 为红点行）。契约 v2.0 走 --record 通道，C7 两者不混）
TRACKS_PROTO: Final[str] = "rtv2.0"
#: header 行的通道标识（短码，全局只说一次）
TRACKS_CH: Final[str] = "enhanced"
#: header 行的通道性质说明（取代旧逐帧 channel_note）
TRACKS_NOTE: Final[str] = (
    "非契约；fire_allowed 见 --record 通道；坐标系原点=相机，单位 m"
)
#: 坐标系契约（header.coord）：摄像头中心为原点，x 向前 / y 向右 / z 向下（越深越大），单位米。
#: depth3d 内部是针孔光学系 (X右,Y下,Z前) mm，写出帧行时由 :func:`_proto_pt` 重排为本契约 (x前,y右,z下) m。
TRACKS_COORD: Final[dict[str, str]] = {
    "o": "camera",
    "x": "forward",
    "y": "right",
    "z": "down_depth",
    "u": "m",
    "px_map": "x->图上,y->图右,z->图下",
}
#: veto 全码 → 帧行短码（帧行只写短码，释义查 header.veto 码表）。
#: 六类封闭枚举与 src/io_schema.VETO_REASONS 一一对应；用户示例只列了 tu/tc/oc 三个，
#: 此处补齐真实存在的六类，保证任何 veto 都能落帧行（不丢判定语义）。
VETO_CODE: Final[dict[str, str]] = {
    "temporal_unstable": "tu",
    "too_close": "tc",
    "overlap_protected": "oc",
    "class_ambiguous": "ca",
    "kp_out_of_box": "kb",
    "low_kp_conf": "lc",
}
#: veto 短码 → 全码（header.veto 反查表；帧行写短码，解释回全码）
VETO_CODE_INV: Final[dict[str, str]] = {v: k for k, v in VETO_CODE.items()}
#: 毫米 → 米的换算因子（内部几何量统一 mm，写出协议帧行统一 m）
_MM_TO_M: Final[float] = 0.001


def _proto_pt(xyz_mm: Sequence[float] | None) -> list[float] | None:
    """针孔光学系 (X右, Y下, Z前) mm → 协议系 (x前, y右, z下) m（3 位小数）。

    ``xyz_mm`` 为 None（目录模式无深度 / 采样失败 / 盒不可用）→ 返回 None，
    调用方据此把 k 的三维分量置 null（下游自动降级 2D 路径，不伪造坐标）。
    """
    if xyz_mm is None:
        return None
    ox, oy, oz = (float(v) for v in xyz_mm)
    return [round(oz * _MM_TO_M, 3), round(ox * _MM_TO_M, 3), round(oy * _MM_TO_M, 3)]


def _proto_veto(reasons: Sequence[str]) -> list[str]:
    """veto 全码列表 → 帧行短码列表（未知码原样透传，避免静默丢弃判定语义）。"""
    return [VETO_CODE.get(str(r), str(r)) for r in reasons]
#: 深度标定来源标注（方案 C8 / 目标表：calibration_source=realsense_depth_pinhole；
#: v2 header 的 calibration 段使用）
CALIBRATION_SOURCE: Final[str] = "realsense_depth_pinhole"
#: 实机无限流的序列长度（TemporalTracker.begin_sequence 需要 n；帧数未知 → 大数
#: 表示「序列不结束」，使草种 window_frames 门控在实机上按连续帧正常工作）。
REALTIME_SEQUENCE_LENGTH: Final[int] = 10**9

# pyrealsense2 尚未安装（T4 才装依赖）—— 本文件顶层绝不 import 它；
# 只在 RealSenseManager 内部惰性导入，保证目录模式在无 SDK 环境下可用。


class RealtimeError(RuntimeError):
    """实机程序的可定位错误（不静默通过）。"""


def _force_utf8_stdio() -> None:
    """Windows 下 stdout 被重定向到管道时默认 GBK，中文会 UnicodeEncodeError（同 infer.py）。"""
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")  # type: ignore[attr-defined]
        except (AttributeError, OSError, ValueError):
            pass


_force_utf8_stdio()


# ---------------------------------------------------------------------------
# 1. 帧对象：采集层与消费层（模型/显示/传输输出）的唯一交接结构
# ---------------------------------------------------------------------------
@dataclass
class Frame:
    """一帧采集结果。

    字段
    ----
    color:
        BGR ndarray（uint8, HWC）—— **唯一**允许进入模型预处理的图像数据。
        与 OpenCV / pyrealsense2 的原生输出一致，无需转换。
    depth:
        uint16 ndarray（HxW，原始 z16 值；0 = 无效空洞）或 None。
        ★ C8：深度数据只允许流向「三维打击门控」「显示」「关键点/保护区盒三维坐标」
        三条路径（见模块 docstring 与 src/depth3d.py、
        :func:`depth3d.build_depth_context` / :func:`depth_display_view` /
        :func:`compute_kp_xyz` / :func:`compute_crop_xyzs`），
        结构上不与 ``preprocess_ndarray`` 的输入有任何通路。
        目录模式恒为 None（无深度来源，也不伪造）→ 门控回退 2D 路径。
    depth_fx / depth_fy / depth_cx / depth_cy:
        深度对齐到彩色流后的完整内参（fx/fy/ppx/ppy，单位像素）；RealSense 模式
        来自对齐后彩色流 ``get_intrinsics()``，目录模式恒为 None。
        与 depth 一起构成 src/depth3d 的针孔模型输入（关键点 → 相机系 XYZ）。
    depth_scale:
        RealSense 深度传感器换算系数（SDK 惯例：raw × scale = 米，实测 ≈0.001）；
        正式字段（取代旧的动态 ``_depth_scale`` 挂载）。None 表示「raw 即毫米」
        （目录模式 / 未经采集层填充），与 src/depth3d 的毫米换算口径一致。
    frame_index:
        本帧在本轮运行中的序号（0 起）。
    source:
        采集来源描述（设备序列号或目录路径）。
    timestamp:
        采集时刻（秒）；RealSense 用 SDK 时间戳，目录模式用本地时钟。
    """

    color: np.ndarray
    depth: np.ndarray | None
    depth_fx: float | None
    frame_index: int
    source: str
    timestamp: float
    # 对齐后彩色流完整内参 + 深度换算系数（RealSense 填充；目录模式恒 None，
    # 与 depth_fx 同批填充 —— src/depth3d.build_depth_context 要求四者齐全）
    depth_fy: float | None = None
    depth_cx: float | None = None
    depth_cy: float | None = None
    depth_scale: float | None = None

    @property
    def height(self) -> int:
        return int(self.color.shape[0])

    @property
    def width(self) -> int:
        return int(self.color.shape[1])


# ---------------------------------------------------------------------------
# 2. 采集层 —— 两个来源、同一接口（read() → Frame | None）
# ---------------------------------------------------------------------------

class RealSenseManager:
    """Intel RealSense 采集（pyrealsense2 pipeline：COLOR + DEPTH，depth 对齐到彩色）。

    ★ 惰性导入（硬性要求）：``import pyrealsense2`` 只发生在 :meth:`start`
    内部 —— 本机尚未安装 pyrealsense2（T4 才装依赖），目录模式必须能在
    无 SDK 的环境下正常工作；类定义本身不得触发 import。

    帧获取失败 / 相机拔出：``read()`` 内部按 ``retries`` 次重试
    （每次间隔 ``retry_delay_s``）；仍失败则抛 :class:`RealtimeError`，
    由调用方决定停止或重建。``stop()`` 幂等，可安全重复调用。
    """

    name = "realsense"

    def __init__(
        self,
        width: int = 1280,
        height: int = 720,
        fps: int = 30,
        retries: int = 3,
        retry_delay_s: float = 1.0,
    ) -> None:
        self.width = int(width)
        self.height = int(height)
        self.fps = int(fps)
        self.retries = int(retries)
        self.retry_delay_s = float(retry_delay_s)
        self._pipeline: Any = None
        self._align: Any = None
        self._serial: str | None = None
        self._started = False

    # -- 生命周期 ----------------------------------------------------------
    def start(self) -> None:
        """创建并启动 pipeline；pyrealsense2 在此惰性导入（C4 序列不受影响）。"""
        if self._started:
            return
        try:
            import pyrealsense2 as rs  # ← 惰性导入：只走 RealSense 分支
        except ImportError as exc:
            raise RealtimeError(
                "pyrealsense2 未安装（实机采集需要；T4 依赖任务会安装）。"
                "当前环境请改用目录降级模式：--source <图片目录>"
            ) from exc
        try:
            ctx = rs.context()
            devices = list(ctx.query_devices())
            if not devices:
                raise RealtimeError(
                    "未检测到 RealSense 相机。请检查 USB 连接；"
                    "当前环境请改用目录降级模式：--source <图片目录>"
                )
            self._serial = str(devices[0].get_info(rs.camera_info.serial_number))
            self._pipeline = rs.pipeline()
            config = rs.config()
            config.enable_device(self._serial)
            config.enable_stream(rs.stream.color, self.width, self.height, rs.format.bgr8, self.fps)
            config.enable_stream(rs.stream.depth, self.width, self.height, rs.format.z16, self.fps)
            profile = self._pipeline.start(config)
            # depth 对齐到彩色流：对齐后 depth 与 color 同分辨率同光心，
            # 逐像素 (u,v) 可直接取深度（显示与三维坐标都基于对齐后帧）。
            self._align = rs.align(rs.stream.color)
            dprofile = profile.get_device().first_depth_sensor()
            self._depth_scale = float(dprofile.get_depth_scale())
            self._started = True
            print(f"[realtime] RealSense 就绪: serial={self._serial} "
                  f"color/depth={self.width}x{self.height}@{self.fps} "
                  f"depth_scale={self._depth_scale}")
        except RealtimeError:
            self.stop()
            raise
        except Exception as exc:  # noqa: BLE001 —— SDK 任意异常都转成可定位错误
            self.stop()
            raise RealtimeError(
                f"RealSense pipeline 启动失败（设备 {self._serial or '?'}）: "
                f"{type(exc).__name__}: {exc}"
            ) from exc

    def stop(self) -> None:
        """停止 pipeline（幂等）。"""
        if self._pipeline is not None:
            try:
                self._pipeline.stop()
            except Exception:  # noqa: BLE001 —— 已停止/设备拔出时忽略
                pass
            self._pipeline = None
        self._align = None
        self._started = False

    # -- 读取 --------------------------------------------------------------
    def read(self) -> Frame | None:
        """取一帧（对齐后 color + depth + 完整彩色内参 fx/fy/ppx/ppy + depth_scale）；失败重试后仍失败则报错。

        返回值语义：正常时返回 :class:`Frame`（RealSense 模式下 depth 恒非 None）。
        本方法**不**用返回 None 表达故障 —— 取帧失败属于流式错误，在重试耗尽后
        以 :class:`RealtimeError` 异常表达，让调用方把「故障」与「正常流结束」
        严格区分开（正常流结束只发生在目录模式 / --max-frames 截断）。
        """
        if not self._started:
            raise RealtimeError("RealSenseManager 未启动：先调用 start()")
        # 注意：此处不再 import pyrealsense2 —— start() 已导入并持有 pipeline 对象，
        # read() 全程只通过对象方法访问 SDK，无 SDK 环境连本方法都不可能被调到。

        last_exc: Exception | None = None
        for attempt in range(1, self.retries + 1):
            try:
                frames = self._pipeline.wait_for_frames(timeout_ms=5000)
                aligned = self._align.process(frames)
                color_frame = aligned.get_color_frame()
                depth_frame = aligned.get_depth_frame()
                if not color_frame or not depth_frame:
                    raise RealtimeError("对齐后帧不完整（color/depth 缺失）")
                color = np.ascontiguousarray(color_frame.get_data())        # BGR uint8
                depth = np.ascontiguousarray(depth_frame.get_data())        # uint16 毫米
                cprofile = color_frame.get_profile().as_video_stream_profile()
                intr = cprofile.get_intrinsics()  # 对齐后彩色流完整内参（fx/fy/ppx/ppy）
                tstamp = frames.get_timestamp() / 1000.0  # ms → s
                frame = Frame(
                    color=color,
                    depth=depth,
                    depth_fx=float(intr.fx),  # 对齐后彩色流内参，供显示/三维坐标用（C8）
                    depth_fy=float(intr.fy),
                    depth_cx=float(intr.ppx),
                    depth_cy=float(intr.ppy),
                    depth_scale=self._depth_scale,  # raw×scale=米（src/depth3d 换算口径）
                    frame_index=-1,           # 由 FrameSource 统一编号
                    source=f"realsense:{self._serial}",
                    timestamp=float(tstamp),
                )
                return frame
            except Exception as exc:  # noqa: BLE001 —— 拔出/超时等，重试
                last_exc = exc
                if attempt < self.retries:
                    print(f"[realtime] ⚠ 读取帧失败（第 {attempt}/{self.retries} 次）："
                          f"{type(exc).__name__}: {exc}；{self.retry_delay_s}s 后重试",
                          file=sys.stderr, flush=True)
                    time.sleep(self.retry_delay_s)
        raise RealtimeError(
            f"RealSense 连续 {self.retries} 次取帧失败，已放弃（可能是相机拔出/USB 断连）: "
            f"{type(last_exc).__name__}: {last_exc}"
        ) from last_exc


class DirectorySource:
    """目录降级采集：按文件名排序逐帧产出，接口与 RealSenseManager 完全一致。

    * 只取 :data:`IMAGE_SUFFIXES` 内的文件，``sorted(..., key=name)`` 字典序即帧序
      （与 ``infer.py::collect_inputs`` 同口径）。
    * ``--max-frames`` 语义：到达上限后 ``read()`` 返回 None（流结束），不抛错。
    * depth 恒为 None、depth_fx 等内参恒为 None（无深度来源，不伪造 —— C8 下
      目录模式三条深度路径（三维打击门控 / 显示 / 关键点与保护区盒三维坐标）
     全部天然不可达，各自判空跳过，只剩显示层 "no depth" 占位窗）。
    """

    name = "directory"

    def __init__(self, directory: Path | str, max_frames: int | None = None) -> None:
        d = Path(directory)
        if not d.exists():
            raise RealtimeError(f"输入路径不存在: {d}")
        if d.is_file():
            if d.suffix.lower() not in IMAGE_SUFFIXES:
                raise RealtimeError(f"输入文件不是支持的图片格式: {d}")
            files = [d]
        else:
            files = sorted(
                (p for p in d.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_SUFFIXES),
                key=lambda p: p.name,
            )
            if not files:
                raise RealtimeError(f"目录下没有支持的图片: {d}")
        if max_frames is not None and max_frames > 0:
            files = files[: int(max_frames)]
        self._files = files
        self._dir = d
        self._cursor = 0

    def __len__(self) -> int:
        return len(self._files)

    def start(self) -> None:
        print(f"[realtime] 目录模式就绪: {self._dir}（{len(self._files)} 帧）")

    def stop(self) -> None:
        pass  # 目录模式无外部资源

    def read(self) -> Frame | None:
        """下一帧；流结束返回 None（--max-frames 截断同此语义）。"""
        if self._cursor >= len(self._files):
            return None
        # 读图用 vendored ultralytics 的多语言安全 imread（np.fromfile+imdecode）：
        # 本仓库路径含中文，cv2.imread 在 Windows 上对非 ANSI 路径会静默返回 None；
        # patches.imread 不改任何现有文件，属 import 复用（C1）。
        from ultralytics.utils.patches import imread

        path = self._files[self._cursor]
        self._cursor += 1
        img = imread(str(path))
        if img is None:
            raise RealtimeError(f"无法读取图片: {path}")
        return Frame(
            color=img,
            depth=None,
            depth_fx=None,
            frame_index=-1,  # 由 FrameSource 统一编号
            source=str(path),
            timestamp=time.time(),
        )


class FrameSource:
    """两种来源的统一薄封装：start() → 循环 read()（自动编号/截断）→ stop()。"""

    def __init__(self, backend: "RealSenseManager | DirectorySource",
                 max_frames: int | None = None) -> None:
        self._backend = backend
        self._max_frames = max_frames if (max_frames is not None and max_frames > 0) else None
        self._count = 0

    def __enter__(self) -> "FrameSource":
        self._backend.start()
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self._backend.stop()

    def read(self) -> Frame | None:
        """下一帧；达到 --max-frames 或来源耗尽时返回 None。

        注意：来源自身的「取帧失败」以异常表达（RealtimeError），
        与「正常流结束」(None) 严格区分。
        """
        if self._max_frames is not None and self._count >= self._max_frames:
            return None
        frame = self._backend.read()
        if frame is None:
            return None
        frame.frame_index = self._count
        self._count += 1
        return frame

    @property
    def frames_read(self) -> int:
        return self._count

    @property
    def backend(self) -> "RealSenseManager | DirectorySource":
        return self._backend


def open_source(source: str, max_frames: int | None) -> FrameSource:
    """按 --source 值构造采集源。'realsense' 或存在的目录路径。"""
    if source == "realsense":
        return FrameSource(RealSenseManager(), max_frames=max_frames)
    return FrameSource(DirectorySource(source, max_frames=max_frames), max_frames=max_frames)


# ---------------------------------------------------------------------------
# 3. 深度显示辅助（C8 显示路径）
# ---------------------------------------------------------------------------
def depth_display_view(frame: Frame) -> tuple[np.ndarray, np.ndarray] | None:
    """深度帧 → (0..255 灰度显示视图, 有效掩码)，委托 :func:`src.depth3d.depth_display_gray`。

    ★ Bug 修复（深度全蓝）：旧实现 ``depth.astype(float32) * depth_scale`` 得到的是
    **米**（0.5~4.0），clip 到 [0,255] 后整屏灰度 0~4 → applyColorMap 全蓝。
    现按毫米做 p2..p98 百分位拉伸到 [1,255]（src/depth3d 内），有效掩码标识
    raw>0 的像素；无效像素灰度恒 0，由 :func:`draw_depth_view` 上色后涂黑。
    目录模式（depth is None）返回 None → 现有 "no depth" 占位窗。

    这是深度数据通往「显示」路径的唯一入口，返回值不得进入 ``preprocess_ndarray``。
    """
    if frame.depth is None:
        return None  # 目录模式 / 无深度来源：显示层判空跳过
    return depth3d.depth_display_gray(frame.depth, frame.depth_scale)


# ---------------------------------------------------------------------------
# 5. 预处理：ndarray 入口（与 infer.preprocess 逐位等价）
# ---------------------------------------------------------------------------
def preprocess_ndarray(color_bgr: np.ndarray, imgsz: int) -> tuple[np.ndarray, dict[str, Any]]:
    """按 ultralytics 推理口径做 letterbox + BGR→RGB + /255，返回 NCHW float32 + meta。

    与 ``infer.py::preprocess``（L227-254）**逐行对齐**，差异仅有输入来源：
    infer 用 ``cv2.imread(路径)``，本函数直接收 BGR ndarray（实机采集产物）。
    逐行对照（infer.py 编号）::

        orig_h, orig_w = img.shape[:2]                       # L239 同
        lb = LetterBox((imgsz, imgsz), auto=False, stride=32)  # L240 同
        out = lb(image=img)                                   # L241 同
        x = ascontiguousarray(out.transpose(2,0,1)[::-1]) /255  # L243 同（BGR→RGB）
        ratio = min(new_h/orig_h, new_w/orig_w)               # L244 同
        pad_x = (new_w - orig_w*ratio)/2                      # L245 同
        pad_y = (new_h - orig_h*ratio)/2                      # L246 同
        meta = {orig_hw, imgsz, ratio, pad, input_shape}      # L247-253 同键同式

    ``imgsz`` 为正方形边长（与 configs/export.yaml::imgsz 一致；auto=False 固定
    方形 letterbox，无右/下侧 extra padding —— 这是与 predict 默认 letterbox 的
    关键区别，也是两后端输入逐位相同的前提）。

    ★ C8：本函数的输入**只允许**是 :attr:`Frame.color`（BGR 可见光）；
    Frame.depth 在结构上没有任何通路进入本函数。
    """
    from ultralytics.data.augment import LetterBox  # vendored（C4 序列之后才 import）

    img = color_bgr
    if img is None:
        raise RealtimeError("preprocess_ndarray 收到 None 帧（采集层异常）")
    if getattr(img, "ndim", 0) != 3 or img.shape[2] != 3:
        raise RealtimeError(
            f"preprocess_ndarray 需要 HWC BGR(3通道) ndarray，收到 shape={getattr(img, 'shape', None)}"
        )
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
# 6. 配置与摘要（T3：imgsz 由 CLI/export.yaml 决定，真实值喂 summarize_config）
# ---------------------------------------------------------------------------
def _load_export_imgsz() -> int:
    """``--imgsz`` 未给时取 ``configs/export.yaml`` 的 imgsz（与训练/导出一致）。

    与 infer.py::_load_export_imgsz 同构；实时程序对配置缺失更宽容：
    export.yaml 缺失/缺键时告警并回落 :data:`DEFAULT_IMGSZ`（不硬失败），
    回落值会打印，便于验收对账。
    """
    p = PROJECT_ROOT / "configs" / "export.yaml"
    try:
        with p.open("r", encoding="utf-8") as fh:
            cfg = yaml.safe_load(fh) or {}
        if "imgsz" in cfg:
            return int(cfg["imgsz"])
    except OSError as exc:
        print(f"[realtime] ⚠ 读取 {p} 失败（{exc}），imgsz 回落 {DEFAULT_IMGSZ}",
              file=sys.stderr, flush=True)
        return DEFAULT_IMGSZ
    print(f"[realtime] ⚠ {p} 缺少 imgsz 键，imgsz 回落 {DEFAULT_IMGSZ}",
          file=sys.stderr, flush=True)
    return DEFAULT_IMGSZ


def load_safety_params(config_path: Path | None = None,
                       imgsz: int = DEFAULT_IMGSZ) -> tuple[dict[str, Any], pp.PostprocessParams]:
    """加载 safety.yaml（真源）并构造七步管线参数（C5：零硬编码阈值）。

    ``imgsz`` 来自 --imgsz / configs/export.yaml（真实值，不再占位）：
    写进 cfg 后经 :func:`summarize_config` 进入每帧 config 摘要（可追溯），
    不覆盖 safety.yaml 任何键。
    """
    cfg_path = config_path or (PROJECT_ROOT / "configs" / "safety.yaml")
    cfg = safety_mod.load_safety_config(cfg_path)
    cfg["imgsz"] = int(imgsz)  # 仅进摘要（T1 占位问题已修：真实 imgsz 由 CLI 决定）
    params = pp.PostprocessParams.from_config(cfg)
    return cfg, params


def summarize_config(cfg: dict[str, Any]) -> dict[str, Any]:
    """与 infer.py::summarize_config 同构的最小摘要（写进每帧的 ``config`` 字段）。"""
    return {
        "source": "configs/safety.yaml",
        "imgsz": int(cfg["imgsz"]),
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


def make_frame_input(frame: Frame, weights_label: str, cfg: dict[str, Any]) -> pp.FrameInput:
    """采集帧 → 后处理入口所需的 FrameInput（frame_id 用 realtime_%06d）。"""
    return pp.FrameInput(
        frame_id=f"realtime_{frame.frame_index:06d}",
        timestamp=round(float(frame.timestamp), 6),
        frame_index=int(frame.frame_index),
        source=str(frame.source),
        weights=weights_label,
        config_summary=summarize_config(cfg),
    )


# ---------------------------------------------------------------------------
# 6.5 后端加载（C1 import 复用 infer.py；唯一偏差=设备放置，理由=实时 fps）
# ---------------------------------------------------------------------------
class RealtimeTorchBackend(infer_mod.TorchBackend):
    """复用 ``infer.TorchBackend``（nc/nk/kpt_shape 校验在其 __init__ 内完成）。

    ★ 与 infer.py 的**唯一偏差**：设备放置。infer.py 的 deepcopy 模型停在
    checkpoint 加载设备（实测 CPU；nc=4/nk=9/kpt_shape=(3,3) 校验同口径），
    离线批处理无碍；实机要 GPU 实时帧率，故加载后 ``.to("cuda")``（可用时），
    并在 :meth:`run` 内把输入搬运到同设备 + ``detach().cpu().numpy()`` 拉回
    （后处理仍是 numpy 口径）。deviation 记录于 docstring，其余逻辑照搬。

    CUDA 预热：首帧前向含内核选择/cuDNN 初始化（实测 ~15s），用零张量跑一次
    把开销移到加载期，避免实机首帧 fps 打爆。
    """

    def __init__(self, weights: Path, imgsz: int = DEFAULT_IMGSZ, prefer_gpu: bool = True) -> None:
        super().__init__(weights)  # nc/nk/kpt_shape 校验（=schema 常量）在 infer 内完成
        if prefer_gpu and torch.cuda.is_available():
            self.device = torch.device("cuda")
        else:
            self.device = torch.device("cpu")
        self.model = self.model.to(self.device)
        if self.device.type == "cuda":
            z = np.zeros((1, 3, int(imgsz), int(imgsz)), dtype=np.float32)
            t0 = time.time()
            self.run(z)
            print(f"[realtime] CUDA 预热完成（{time.time() - t0:.1f}s，device={self.device}）")
        print(f"[realtime] torch 后端设备 = {self.device}")

    def run(self, x: np.ndarray) -> "np.ndarray":
        """前向（infer.TorchBackend.run 同构，唯一差异 = 输入 .to(self.device)）。"""
        with torch.no_grad():
            y = self.model(torch.from_numpy(x).to(self.device))
        # export=False 时模型返回 (合并张量, head 原始字典)；只取顶层张量，
        # 与 ONNX 输出同语义（与 infer.py 注释一致）。
        if isinstance(y, (tuple, list)):
            tensors = [t for t in y if isinstance(t, torch.Tensor)]
            if not tensors:
                raise RealtimeError(f"torch 输出里没有顶层张量: {[type(t).__name__ for t in y]}")
            y = tensors[0]
        if not isinstance(y, torch.Tensor):
            raise RealtimeError(f"未识别的 torch 输出类型: {type(y)}")
        arr = y.detach().cpu().numpy()
        if arr.ndim != 3 or arr.shape[0] != 1:
            raise RealtimeError(f"torch 输出形状异常: {arr.shape}（期望 (1, rows, anchors)）")
        return arr[0]


def load_torch_backend(weights: Path, imgsz: int) -> RealtimeTorchBackend:
    """torch 后端加载入口（默认权重 ep400；schema 校验在 infer.TorchBackend 内）。"""
    if not weights.is_file():
        raise RealtimeError(f"权重文件不存在: {weights}")
    return RealtimeTorchBackend(weights, imgsz=imgsz, prefer_gpu=True)


def load_onnx_backend(onnx_path: Path) -> infer_mod.OnnxBackend:
    """onnx 后端加载入口（CPUExecutionProvider，T7 复现口径；nc/nk 显式校验）。

    nc 从输出行数反推（infer._infer_nc_nk_from_onnx，rows = 4 + nc + nk），并
    按 schema 校验 nc=4/nk=9（kpt_shape 由 nk=NUM_KEYPOINTS×KEYPOINT_DIM 锁定），
    与 torch 路径的 ``_check_schema`` 等价 —— 两条后端都拒绝 schema 不符的模型。
    """
    if not onnx_path.is_file():
        raise RealtimeError(f"ONNX 文件不存在: {onnx_path}")
    nc, nk = infer_mod._infer_nc_nk_from_onnx(onnx_path)
    want_nk = schema.NUM_KEYPOINTS * schema.KEYPOINT_DIM
    if nc != schema.NUM_CLASSES:
        raise RealtimeError(f"ONNX 反推 nc={nc} 与 schema 的 {schema.NUM_CLASSES} 不一致，拒绝推理")
    if nk != want_nk:
        raise RealtimeError(f"ONNX 反推 nk={nk} != schema 定义的 {want_nk}，拒绝推理")
    backend = infer_mod.OnnxBackend(onnx_path, nc, nk)
    print(f"[realtime] onnx 后端设备 = cpu（T7 复现口径，单线程）")
    return backend


# ---------------------------------------------------------------------------
# 7. ProtectedCropTracker —— 保护作物株级时序 id（T2；C5）
# ---------------------------------------------------------------------------
#: 默认容忍丢失窗口（帧）。CLI --track-ttl 覆盖此默认。
DEFAULT_TRACK_TTL: Final[int] = 30
#: 帧间关联的框 IoU 下限（与 configs/safety.yaml::temporal.assoc_iou_min 同值同风格）。
CROP_ASSOC_IOU_MIN: Final[float] = 0.30
#: 帧间关联的绝对中心距离下限（像素，与 safety.yaml::temporal.assoc_tol_px_min 同风格）。
CROP_ASSOC_TOL_PX_MIN: Final[float] = 3.0
#: 帧间关联的相对中心距离系数（× 框短边，与 safety.yaml::temporal.assoc_tol_ratio 同风格）。
CROP_ASSOC_TOL_RATIO: Final[float] = 0.05


@dataclass(frozen=True)
class CropTrackSnapshot:
    """一帧里单条保护作物轨迹的快照（:meth:`ProtectedCropTracker.update` 返回元素）。

    ``crop_id`` 为株级时序 id（从 1 起单调递增，单次运行内不回收）；
    ``box`` 为本帧匹配到的原图像素框；``frames_seen`` 为该轨迹累计被观测帧数；
    ``lost_frames`` 为连续未匹配帧数（刚匹配上时为 0）。
    """

    crop_id: int
    box: tuple[float, float, float, float]
    frames_seen: int
    lost_frames: int


class ProtectedCropTracker:
    """保护作物（class 0）株级时序 id 跟踪器 —— 独立实现，不改 src/temporal.py。

    与 :class:`src.temporal.TemporalTracker` 的关系
    ================================================
    temporal.py 只跟踪草种关键点，``begin_sequence`` 每序列清零状态、id 从 0 重排，
    与本需求（株级 id 跨整个运行期持续、从 1 起、只增不减）语义不符，故独立实现。
    复用面仅 :func:`src.temporal.box_iou` 纯函数（几何定义与草种关联一致）；
    输入只允许保护作物框，杂草不进本 tracker（C6：杂草走草种自己的时序门控）。

    单位与坐标系
    ============
    输入 ``boxes_px`` 为**原图像素域** xyxy 框 ``[(x1, y1, x2, y2), ...]``，
    与 :class:`src.postprocess.Detection.box`（run_postprocess 第 1 步 NMS 后
    已换回原图像素）同域 —— 帧循环把保护作物检测框直接喂给 :meth:`update`。

    关联判据（二判据「或」，任一满足即视为候选匹配）
    ================================================
    1. **框 IoU ≥ 0.30**（防相邻两株因框微移而串 id）；
    2. **中心距离 ≤ max(3 px, 0.05 × 框短边)**（自适应容差：框大容忍更大跳动，
       框小保底绝对下限；与草种关联容差同思路）。
    即：IoU 达标**或**中心距离达标，任一成立该 (轨迹, 观测) 对即进入候选集并
    参与贪心一对一分配（候选按 IoU 降序逐一占用，已分配的轨迹/观测退出本轮）；
    两条判据**都不**满足的对不进贪心表、判为失配（遮挡后小幅漂移、IoU 掉到
    0.3 以下时仍可靠中心距离续上）。

    匹配算法
    ========
    贪心一对一：先对全部 (轨迹, 观测) 候对计算 IoU，按 IoU 降序逐一分配，
    已分配的轨迹/观测不再参与（防同帧多株串 id）。匹配不上的既有轨迹
    ``lost_frames += 1``；匹配不上的新观测开新轨迹。窗口外裁剪在贪心匹配
    **之前**执行（先删后配，死轨迹绝不参与关联，保证窗口边界语义精确）。

    id 生命周期（C5）
    =================
    * id 从 1 起单调递增，只增不减、不回收 —— 被裁剪/复位轨迹的 id 永不复用；
    * ``lost_frames <= ttl`` 内重现沿用原 id；``lost_frames > ttl`` 视为离开视野，
      update 开始时删除该轨迹，重现分配新 id；
    * ``ttl=0``：丢失即断 —— 该帧未匹配立即删除轨迹，下一帧重现必得新 id；
    * :meth:`reset` 清空全部轨迹并把计数归零（程序重启语义，下次从 1 重新开始）。
      无持久化。
    """

    def __init__(self, ttl: int = DEFAULT_TRACK_TTL) -> None:
        ttl = int(ttl)
        if ttl < 0:
            raise RealtimeError(f"ProtectedCropTracker ttl 不得为负: {ttl}")
        self.ttl = ttl
        self._tracks: list[dict[str, Any]] = []
        self._next_crop_id = 1  # C5：从 1 起，单调递增，不回收

    # -- 状态 --------------------------------------------------------------
    @property
    def n_tracks(self) -> int:
        """当前存活的轨迹数（含丢失未超窗的）。"""
        return len(self._tracks)

    def reset(self) -> None:
        """清空全部轨迹与计数（程序重启语义；之后 id 从 1 重新开始）。"""
        self._tracks = []
        self._next_crop_id = 1

    # -- 每帧更新 -----------------------------------------------------------
    def update(self, boxes_px: Sequence[Sequence[float]]) -> list[CropTrackSnapshot]:
        """输入本帧保护作物框列表，返回本帧轨迹快照（仅匹配上的轨迹）。

        步骤：① 删除 ``lost_frames > ttl`` 的轨迹（先删后配）；② 贪心 IoU 降序
        一对一匹配；③ 未匹配轨迹 ``lost_frames += 1``；④ 未匹配观测开新轨迹。
        返回快照按 crop_id 升序，只包含本帧被观测匹配上的轨迹。
        """
        # ① 窗口外裁剪（先删后配）：死轨迹绝不参与本轮关联。
        if self._tracks:
            keep = [t for t in self._tracks if int(t["lost_frames"]) <= self.ttl]
            self._tracks = keep

        # ② 贪心一对一匹配：候选对按 IoU 降序分配。
        pairs: list[tuple[float, int, int]] = []
        for ti, track in enumerate(self._tracks):
            for oi, box in enumerate(boxes_px):
                iou = temporal_mod.box_iou(track["box"], box)
                center_ok = self._center_close(track["box"], box)
                if iou >= CROP_ASSOC_IOU_MIN or center_ok:
                    pairs.append((iou, ti, oi))
        pairs.sort(key=lambda p: (-p[0], p[1], p[2]))

        matched_track: set[int] = set()
        matched_obs: set[int] = set()
        for _, ti, oi in pairs:
            if ti in matched_track or oi in matched_obs:
                continue  # 一对一：同帧多株不串 id
            track = self._tracks[ti]
            box = tuple(float(v) for v in boxes_px[oi])
            track["box"] = box
            track["frames_seen"] = int(track["frames_seen"]) + 1
            track["lost_frames"] = 0
            matched_track.add(ti)
            matched_obs.add(oi)

        # ③ 未匹配的既有轨迹：丢失一帧。
        for ti, track in enumerate(self._tracks):
            if ti not in matched_track:
                track["lost_frames"] = int(track["lost_frames"]) + 1

        # ④ 未匹配观测：开新轨迹（id 只增不减）。
        for oi, box in enumerate(boxes_px):
            if oi not in matched_obs:
                self._tracks.append({
                    "id": self._next_crop_id,
                    "box": tuple(float(v) for v in box),
                    "frames_seen": 1,
                    "lost_frames": 0,
                })
                self._next_crop_id += 1

        return [
            CropTrackSnapshot(
                crop_id=int(t["id"]),
                box=t["box"],  # type: ignore[arg-type]
                frames_seen=int(t["frames_seen"]),
                lost_frames=int(t["lost_frames"]),
            )
            for t in sorted(self._tracks, key=lambda t: int(t["id"]))
            if int(t["lost_frames"]) == 0
        ]

    @staticmethod
    def _center_close(a: Sequence[float], b: Sequence[float]) -> bool:
        """中心距离 ≤ max(3 px, 0.05 × 框短边)。

        容差取**观测框** b 的短边 —— 与草种口径 src/temporal.py L348 同构
        （草种 ``_find_match`` 里 ``assoc_tolerance_px(obs.bbox, ...)`` 同样用
        当前观测框计算自适应容差，而非历史轨迹框）。
        """
        ax1, ay1, ax2, ay2 = (float(v) for v in a)
        bx1, by1, bx2, by2 = (float(v) for v in b)
        dist = math.hypot((ax1 + ax2) / 2.0 - (bx1 + bx2) / 2.0,
                          (ay1 + ay2) / 2.0 - (by1 + by2) / 2.0)
        short = min(max(0.0, bx2 - bx1), max(0.0, by2 - by1))
        tol = max(CROP_ASSOC_TOL_PX_MIN, CROP_ASSOC_TOL_RATIO * short)
        return dist <= tol


# ---------------------------------------------------------------------------
# 8. 帧级格式化输出（C6 精确定义；控制台 + realtime_tracks.jsonl 同口径）
# ---------------------------------------------------------------------------
def _fmt_box(box: Sequence[float]) -> str:
    """xyxy 框 → 控制台紧凑字符串（1 位小数）。"""
    x1, y1, x2, y2 = (float(v) for v in box)
    return f"({x1:.1f},{y1:.1f},{x2:.1f},{y2:.1f})"


def _fmt_veto(veto_reasons: Sequence[str]) -> str:
    """veto 列表 → 控制台紧凑字符串（空列表显示 []）。"""
    if not veto_reasons:
        return "[]"
    return "[" + ",".join(str(v) for v in veto_reasons) + "]"


def format_protected_line(snap: "CropTrackSnapshot", rec: io.TargetRecord | None) -> str:
    """保护作物控制台行：crop_id / box / d_to_protected / allowed_offset / veto。

    d_to_protected / allowed_offset / veto 取该株本帧 v2.0 记录的实际值
    （保护作物记录 is_target=False、无关键点，第 4/5 步不填 → 如实打印 null，
    不发明几何量）；rec=None（记录被 include_protected_records=false 过滤时）
    三项同为 null。
    """
    d = "null" if (rec is None or rec.d_to_protected is None) else f"{rec.d_to_protected:.3f}mm"
    off = "null" if (rec is None or rec.allowed_offset is None) else f"{rec.allowed_offset:.3f}mm"
    veto = "[]" if rec is None else _fmt_veto(rec.veto_reasons)
    name = rec.class_name if rec is not None else schema.class_name(schema.CLASS_ASPARAGUS)
    return (f"[realtime]   作物 crop_id={snap.crop_id} {name} "
            f"box={_fmt_box(snap.box)} d_to_protected={d} allowed_offset={off} veto={veto}")


def format_weed_line(rec: io.TargetRecord,
                     kp_xyz: tuple[float, float, float] | None = None) -> str:
    """杂草控制台行：**恰为** 中心位置 / 关键点（含置信度）/ allowed_offset / veto / xyz。

    ★ C6：无任何时序 id 字段（不打印草种 track id / frames_seen / temporal_*）；
    草种内部时序门控只体现在 veto 列表（temporal_unstable）里，原样保留。
    ★ 行尾 ``xyz=(X,Y,Z)``（mm，1 位小数）为关键点相机系三维坐标（src/depth3d），
    深度不可用/内参不全/采样失败时为 ``xyz=null`` —— 如实输出，不伪造坐标。
    """
    x1, y1, x2, y2 = (float(v) for v in rec.bbox)
    cx, cy = (x1 + x2) / 2.0, (y1 + y2) / 2.0
    if rec.kp is None:
        kp_txt, conf_txt = "null", "null"
    else:
        kp_txt = f"({rec.kp[0]:.1f},{rec.kp[1]:.1f})"
        conf_txt = "null" if rec.kp_conf is None else f"{rec.kp_conf:.3f}"
    off = "null" if rec.allowed_offset is None else f"{rec.allowed_offset:.3f}mm"
    xyz_txt = ("xyz=null" if kp_xyz is None
               else f"xyz=({kp_xyz[0]:.1f},{kp_xyz[1]:.1f},{kp_xyz[2]:.1f})")
    return (f"[realtime]   杂草 {rec.class_name} center=({cx:.1f},{cy:.1f}) "
            f"kp={kp_txt} conf={conf_txt} allowed_offset={off} veto={_fmt_veto(rec.veto_reasons)} "
            f"{xyz_txt}")


def compute_kp_xyz(doc: io.FrameDocument,
                   depth_ctx: "depth3d.DepthContext | None"
                   ) -> list[tuple[float, float, float] | None]:
    """为 doc.records **逐条**（按下标对齐）计算关键点相机系三维坐标 (X,Y,Z)（mm）。

    只对 is_target 且有关键点的记录采样；depth_ctx 为 None（目录模式/内参不全）
    或采样失败（深度空洞填不上）→ 该条为 None。保持小而独立：r3/r4 重构帧循环时
    本函数签名不变，直接复用。
    """
    out: list[tuple[float, float, float] | None] = []
    for rec in doc.records:
        if depth_ctx is not None and rec.is_target and rec.kp is not None:
            out.append(depth_ctx.point3d(float(rec.kp[0]), float(rec.kp[1])))
        else:
            out.append(None)
    return out


def compute_crop_xyzs(snaps: Sequence["CropTrackSnapshot"],
                      depth_ctx: "depth3d.DepthContext | None"
                      ) -> list[tuple[float, float, float] | None]:
    """为 snaps **逐条**（按下标对齐）计算保护区作物三维盒**中心** (X,Y,Z)（mm）。

    中心 = ``((X1+X2)/2, (Y1+Y2)/2, (z_lo+z_hi)/2)``，盒来自
    :meth:`depth3d.DepthContext.crop_box3d`。depth_ctx 为 None（目录模式/
    内参不全）或盒不可用（框区有效深度不足/出界）→ 该条为 None（不伪造坐标）。
    在 gate 阶段与 ``compute_kp_xyz`` 同批计算，随结果项传回主线程（主线程
    不重复构建/查询 DepthContext）。
    """
    out: list[tuple[float, float, float] | None] = []
    for s in snaps:
        if depth_ctx is None:
            out.append(None)
            continue
        box3d = depth_ctx.crop_box3d(s.box)
        if box3d is None:
            out.append(None)
        else:
            out.append(((box3d.x1 + box3d.x2) / 2.0,
                        (box3d.y1 + box3d.y2) / 2.0,
                        (box3d.z_lo + box3d.z_hi) / 2.0))
    return out


def frame_head_line(frame_index: int, fps: float | None,
                    n_protected: int, n_weeds: int) -> str:
    """每帧控制台首行：帧号 / fps / 数量概览。"""
    fps_txt = "--" if fps is None else f"{fps:.1f}"
    return (f"[realtime] f#{frame_index:06d} fps={fps_txt} "
            f"保护作物={n_protected} 杂草={n_weeds}")


def frame_veto_counts(records: Sequence[io.TargetRecord]) -> dict[str, int]:
    """本帧 veto 统计（草种候选；同一记录多条原因各计一次，同 infer.aggregate）。"""
    counts: dict[str, int] = {}
    for rec in records:
        if not rec.is_target:
            continue
        for reason in set(rec.veto_reasons):
            counts[str(reason)] = counts.get(str(reason), 0) + 1
    return counts


def build_tracks_header(frame: Frame, backend_name: str, weights_label: str) -> dict[str, Any]:
    """realtime_tracks.jsonl 的 **header 行**（rtv2.0，每文件只写一次）。

    头信息只说一次的收口行：凡逐帧不变的全量上移至此 —— 协议版本 ``hdr``、
    通道标识 ``ch``、通道性质 ``note``、后端 ``backend``、权重 ``weights``、首帧来源
    ``src``、帧级门控域 ``gating``、坐标系契约 ``coord``、相机内参 ``cam``、标定
    来源 ``calib`` 与 veto 码表 ``veto``。frame 行不再重复任何一个。由 ``_consume``
    在第一帧被消费时懒写（零帧文件不产生 header）。

    * ``cam``：内参齐全且有深度（RealSense）→ 针孔内参 {fx,fy,cx,cy[,ds]}；
      目录模式 / 内参缺失 → null（无像素↔3D 换算基准，不伪造标定）。
    * ``veto``：帧行只写短码（tu/tc/oc/ca/kb/lc），释义查本码表（短码→全码）。
    * ``coord``：原点=相机，x 前 / y 右 / z 下（越深越大），单位 m。
    """
    has_depth = frame.depth is not None
    intr_complete = (frame.depth_fx is not None and frame.depth_fy is not None
                     and frame.depth_cx is not None and frame.depth_cy is not None)
    cam: dict[str, Any] | None = None
    if has_depth and intr_complete:
        cam = {
            "fx": round(float(frame.depth_fx), 4),
            "fy": round(float(frame.depth_fy), 4),
            "cx": round(float(frame.depth_cx), 4),
            "cy": round(float(frame.depth_cy), 4),
        }
        if frame.depth_scale is not None:
            cam["ds"] = float(frame.depth_scale)
    return {
        "hdr": TRACKS_PROTO,
        "ch": TRACKS_CH,
        "note": TRACKS_NOTE,
        "backend": str(backend_name),
        "weights": str(weights_label),
        "src": str(frame.source),
        "gating": "3d_with_2d_fallback" if has_depth else "2d",
        "coord": TRACKS_COORD,
        "cam": cam,
        "calib": CALIBRATION_SOURCE if cam is not None else None,
        "veto": dict(VETO_CODE_INV),
    }


def build_tracks_line(frame: Frame, doc: io.FrameDocument,
                      snaps: Sequence["CropTrackSnapshot"],
                      rec_by_box: dict[tuple[float, ...], io.TargetRecord],
                      fps: float | None,
                      kp_xyzs: Sequence[tuple[float, float, float] | None],
                      crop_xyzs: Sequence[tuple[float, float, float] | None],
                      laser: "tuple[float, float, tuple[float, float, float] | None] | None" = None
                      ) -> dict[str, Any]:
    """realtime_tracks.jsonl 的一个 **frame 行**（rtv2.0，每帧一行，5 字段）。

    帧行极简：``{i, t, c, w, l}`` —— 能推导的一律不落盘（frame_id 由 i 推、
    n_weeds 由 len(w) 推、fps 由相邻 t 推、veto_stats/metadata 全删）；全局
    不变量上移 header（协议版本/通道/坐标系/内参/标定/veto 码表）。3D 为一等公民：
    杂草关键点 ``k=[x,y,z,conf]``、作物中心 ``k=[x,y,z]``，坐标为 header.coord 定义的
    相机系米（x前/y右/z下），由 ``_proto_pt`` 从 depth3d 的 mm 重排换算。

    * 杂草 ``w[]``：``cls``、``p``（像素中心，仅供调试/可视化）、``k``（[x,y,z,conf]，
      无深度/采样失败 → 三维分量为 null 即 ``[null,null,null,conf]``，下游自动降级 2D）、
      ``off``（允许作业偏移，米）、``dp``（到最近受保护作物的 3D 距离，米，
      无则 null）、``v``（veto 短码数组，释义查 header.veto；[]/缺省=可作业）。
    * 作物 ``c[]``：``id``、``cls``、``box``（像素 xyxy）、``k``（三维中心 [x,y,z]，
      无深度/盒不可用 → null）、``n``（累计出现帧数）、``lost``（连续丢失帧数）。
    * 红点 ``l``（每帧恒在，下游好解析）：``p``=[u,v]（像素中心，1 位小数），
      ``k``=[x,y,z]（协议系米，由 ``_proto_pt`` 重排；无深度/未检测到 → [null,null,null]）。
      未检测到红点时整条为 ``{"p":null,"k":[null,null,null]}``；不混进 ``w[]``、
      不计入 ``n_weed`` 统计。

    数值精度：``x,y,z`` 保留 3 位小数、``conf`` 保留 6 位、``off/dp`` 米 3 位、``t`` 毫秒。
    ★ C6：杂草条目无任何时序 id 字段；★ C7：本通道不构造 v2.0 字段
    （fire_allowed 等责任边界字段只在 --record 契约通道）。
    """
    crops: list[dict[str, Any]] = []
    for i, s in enumerate(snaps):
        rec = rec_by_box.get(tuple(float(v) for v in s.box))
        ck = _proto_pt(crop_xyzs[i] if i < len(crop_xyzs) else None)
        crops.append({
            "id": int(s.crop_id),
            "cls": rec.class_name if rec is not None else "protected_crop",
            "box": [round(float(v), 3) for v in s.box],
            "k": ck,
            "n": int(s.frames_seen),
            "lost": int(s.lost_frames),
        })
    weeds: list[dict[str, Any]] = []
    for idx, rec in enumerate(doc.records):
        if not rec.is_target:
            continue
        pt3 = _proto_pt(kp_xyzs[idx] if idx < len(kp_xyzs) else None)
        x1, y1, x2, y2 = (float(v) for v in rec.bbox)
        off_m = None if rec.allowed_offset is None else round(io._f(rec.allowed_offset) * _MM_TO_M, 3)
        dp_m = None if rec.d_to_protected is None else round(io._f(rec.d_to_protected) * _MM_TO_M, 3)
        weeds.append({
            "cls": str(rec.class_name),
            "p": [round((x1 + x2) / 2.0, 1), round((y1 + y2) / 2.0, 1)],
            "k": (pt3 + [None if rec.kp_conf is None else round(float(rec.kp_conf), 6)]
                  if pt3 is not None
                  else [None, None, None,
                        None if rec.kp_conf is None else round(float(rec.kp_conf), 6)]),
            "off": off_m,
            "dp": dp_m,
            "v": _proto_veto(rec.veto_reasons),
        })
    # 红点帧行字段 l：laser=(u, v, xyz_mm|None)，xyz_mm 来自 gate 阶段 depth_ctx.point3d。
    # 无深度/采样失败 → k 三分量为 null；未检测到红点 → p=null、k 三分量 null。
    if laser is None:
        laser_line = {"p": None, "k": [None, None, None]}
    else:
        lu, lv, laser_xyz = laser
        laser_line = {
            "p": [round(float(lu), 1), round(float(lv), 1)],
            "k": _proto_pt(laser_xyz) if laser_xyz is not None else [None, None, None],
        }
    return {
        "i": int(frame.frame_index),
        "t": round(float(doc.timestamp), 3),
        "c": crops,
        "w": weeds,
        "l": laser_line,
    }


# ---------------------------------------------------------------------------
# 9. 显示叠加（cv2 轻量 ASCII 标注，不用 Pillow 中文；深度 applyColorMap）
# ---------------------------------------------------------------------------
WIN_RGB: Final[str] = "realtime_rgb"
WIN_DEPTH: Final[str] = "realtime_depth"
#: 红点「口」字标记半边长（像素）：方框边长 = 2*LASER_MARK_HALF；可调。
LASER_MARK_HALF: Final[int] = 12
#: 红点「口」字标记四边中点垂直短横线的半长（像素）；可调。
LASER_MARK_TICK: Final[int] = 4
#: 红点「口」字标记颜色（BGR）：亮红底 + 黄色描边在深色背景最显眼。
LASER_MARK_COLOR: Final[tuple[int, int, int]] = (0, 255, 255)
#: 红点检测日志的最小间隔（秒）。py 侧对外组播当前没有消费者，命中状态只能靠控制台/
#: 落文件观察；全帧率打印会淹没 27fps 的 f# 行，故限流到 1Hz。
#: 可调：想看得更勤就下调（如 0.5），日志太频繁就上调（如 2.0）。
LASER_LOG_INTERVAL_S: Final[float] = 1.0
#: 红点日志上次打印的 monotonic 时刻（限流状态，仅 _log_laser 读写；
#: 0.0 表示尚未打印过，首帧即打）。
_laser_log_last_ts: float = 0.0


def _log_laser(laser: "tuple[float, float, tuple[float, float, float] | None] | None",
               laser_score: float) -> None:
    """红点检测结果 1Hz 限流打印（命中状态 + (u,v) + 红晕分 + 相机系三维）。

    laser 为 gate 阶段的 (u, v, xyz_mm|None)，laser_score 为 detect_laser 的
    redBloom。命中打 u/v/红晕分/三维，无深度时显式 k=null；未命中打 no-target。
    一律 flush=True —— 子进程 stdout 没有消费者时要能直接落文件，不靠退出刷缓冲。
    """
    global _laser_log_last_ts
    now = time.monotonic()
    if now - _laser_log_last_ts < LASER_LOG_INTERVAL_S:
        return
    _laser_log_last_ts = now
    if laser is None:
        print("[realtime] 红点 no-target", flush=True)
        return
    lu, lv, laser_xyz = laser
    xyz = _proto_pt(laser_xyz)
    if xyz is None:
        k_txt = "null"
    else:
        k_txt = f"({xyz[0]:.3f},{xyz[1]:.3f},{xyz[2]:.3f})m"
    print(f"[realtime] 红点 hit u={lu:.1f} v={lv:.1f} bloom={laser_score:.0f} k={k_txt}",
          flush=True)


def draw_rgb_overlay(color_bgr: np.ndarray, doc: io.FrameDocument,
                     snaps: Sequence["CropTrackSnapshot"],
                     rec_by_box: dict[tuple[float, ...], io.TargetRecord],
                     fps: float | None,
                     laser: "tuple[float, float, Any] | None" = None) -> np.ndarray:
    """RGB 帧 + 轻量 ASCII 叠加（保护作物框+crop_id+类名；杂草框+中心+关键点）。

    ``laser`` 为 gate 阶段算好的 (u, v, xyz_mm|None)（第三项本函数不读），命中时在质心处画
    「口」字方框 + 四边中点各一条垂直于边的短横线（靶心框，BGR 亮黄）；未检测到
    （None）时不画。新增可选参数带默认值，兼容既有调用点。
    """
    canvas = color_bgr.copy()
    h, w = int(canvas.shape[0]), int(canvas.shape[1])
    fps_txt = "--" if fps is None else f"{fps:.1f}"
    cv2.putText(canvas, f"fps:{fps_txt} frame:{int(doc.frame_index)}",
                (10, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (255, 255, 255), 2, cv2.LINE_AA)
    # 保护作物：绿色系框 + crop_id + 类名（crop_id 在叠加层优先显眼）。
    for s in snaps:
        x1, y1, x2, y2 = (int(round(v)) for v in s.box)
        cv2.rectangle(canvas, (x1, y1), (x2, y2), (0, 200, 0), 2)
        rec = rec_by_box.get(tuple(float(v) for v in s.box))
        name = rec.class_name if rec is not None else "protected"
        cv2.putText(canvas, f"crop#{s.crop_id} {name}", (x1, max(14, y1 - 6)),
                    cv2.FONT_HERSHEY_SIMPLEX, 0.55, (0, 200, 0), 1, cv2.LINE_AA)
    # 杂草：各自类别色框 + 中心十字 + 关键点圆点（不画任何 id/时序文本，C6）。
    for rec in doc.records:
        if not rec.is_target:
            continue
        x1, y1, x2, y2 = (int(round(v)) for v in rec.bbox)
        color = schema.CLASS_COLORS.get(int(rec.class_id), (0, 0, 255))
        cv2.rectangle(canvas, (x1, y1), (x2, y2), color, 1)
        cx, cy = (x1 + x2) // 2, (y1 + y2) // 2
        cv2.drawMarker(canvas, (cx, cy), color, cv2.MARKER_CROSS, 10, 1)
        if rec.kp is not None:
            kx, ky = int(round(float(rec.kp[0]))), int(round(float(rec.kp[1])))
            cv2.circle(canvas, (min(max(kx, 0), w - 1), min(max(ky, 0), h - 1)), 4, color, -1)
    # 红点（激光光点）：「口」字方框 + 四边中点垂直于边的短横线（靶心框）。
    if laser is not None:
        lu, lv = int(round(float(laser[0]))), int(round(float(laser[1])))
        half, tick = LASER_MARK_HALF, LASER_MARK_TICK
        x1, x2 = lu - half, lu + half
        y1, y2 = lv - half, lv + half
        # 四条边
        cv2.line(canvas, (x1, y1), (x2, y1), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (x2, y1), (x2, y2), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (x2, y2), (x1, y2), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (x1, y2), (x1, y1), LASER_MARK_COLOR, 2)
        # 四边中点各一条垂直于边的短横线
        cv2.line(canvas, (lu, y1 - tick), (lu, y1 + tick), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (lu, y2 - tick), (lu, y2 + tick), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (x1 - tick, lv), (x1 + tick, lv), LASER_MARK_COLOR, 2)
        cv2.line(canvas, (x2 - tick, lv), (x2 + tick, lv), LASER_MARK_COLOR, 2)
    return canvas


def draw_depth_view(frame: Frame) -> np.ndarray | None:
    """深度帧 → applyColorMap 上色视图（C8 显示路径；无深度来源返回 None）。

    无效像素（raw==0，灰度 0）上色后**涂黑**：JET 色表把 0 映射成深蓝，
    不涂黑会把「无深度数据」显示成「很近的深度」——这正是 Bug1 全蓝观感的
    来源之一（灰度拉伸修掉主因，涂黑修掉无效区）。
    """
    view = depth_display_view(frame)
    if view is None:
        return None
    gray, valid = view
    colored = cv2.applyColorMap(gray, cv2.COLORMAP_JET)
    colored[~valid] = (0, 0, 0)
    return colored


def show_windows(rgb_canvas: np.ndarray, frame: Frame) -> bool:
    """双窗口刷新 + 按键处理。返回 False 表示用户按 ESC/q 要求退出。

    cv2.imshow 在远程/无桌面会话可能不可用 —— 异常向上抛给帧循环统一降级
    （关显示、继续跑），不让显示问题杀死采集。
    """
    cv2.imshow(WIN_RGB, rgb_canvas)
    depth_view = draw_depth_view(frame)
    if depth_view is None:
        black = np.zeros((240, 320, 3), dtype=np.uint8)
        cv2.putText(black, "no depth (directory mode)", (12, 120),
                    cv2.FONT_HERSHEY_SIMPLEX, 0.55, (200, 200, 200), 1, cv2.LINE_AA)
        depth_view = black
    cv2.imshow(WIN_DEPTH, depth_view)
    key = cv2.waitKey(1) & 0xFF
    return key not in (27, ord("q"), ord("Q"))


def close_windows() -> None:
    """销毁全部 cv2 窗口（幂等；无 GUI 环境下异常吞掉）。"""
    try:
        cv2.destroyAllWindows()
    except Exception:  # noqa: BLE001
        pass


# ---------------------------------------------------------------------------
# 10. 帧循环（异步双阶段管线：采集/输出/显示在主线程，前向与门控在后台线程）
# ---------------------------------------------------------------------------
def _resolve(path: Path) -> Path:
    """相对路径按 PROJECT_ROOT 解析（与 infer._resolve 同口径）。"""
    return path if path.is_absolute() else (PROJECT_ROOT / path).resolve()


def run_frame_loop(
    *,
    source: FrameSource,
    backend: Any,
    cfg: dict[str, Any],
    params: pp.PostprocessParams,
    imgsz: int,
    weights_label: str,
    seq_len: int,
    track_ttl: int,
    tracks_out: Path,
    record_out: Path | None,
    display: bool,
) -> int:
    """主帧循环（异步双阶段管线）。返回进程退出码（0 = 正常结束/ESC；130 = Ctrl+C；
    3 = 流式错误/工作线程异常退出；2 = 采集器启动失败）。

    管线（r3）::

        主线程 read ──in_q──> [infer 线程 realtime-infer：
                                preprocess_ndarray → backend.run → make_raw_output]
                      ──mid_q──> [gate 线程 realtime-gate：
                                    make_frame_input → run_postprocess(depth_ctx)
                                    → crop_tracker.update → compute_kp_xyz
                                    → compute_crop_xyzs（相机系 xyz，随结果项回主线程）]
                      ──out_q──> 主线程（FPS EMA / 控制台 / JSONL / 显示）

    主线程保留：读帧、fps EMA（按 read 时刻，与同步口径一致）、控制台格式化输出、
    tracks/record JSONL 写入、双窗口显示、计数与汇总；工作线程只经闭包拿只读参数
    （cfg/weights_label/imgsz/params/seq_len/track_ttl）。

    ★ 不死锁不变量（实现必须保持该顺序）：主线程每轮**先排空 out_q
    （get_nowait 循环处理全部可得结果）→ 再 read → 再向 in_q 放帧（阻塞 put）**。
    in_q 满时 out_q 刚被排空 → 下游（gate/infer）必能逐级取走、腾出槽位 →
    in_q.put 必然返回；若先 put 后排空，「in_q 满 + mid_q 满 + out_q 满 +
    主线程阻塞在 put」会成环形死锁。

    ★ 单帧异常隔离：阶段内捕获后把 ``{"error", "stage", "frame"}`` 结果项推入
    下一队列（infer 的错误项由 gate 原样转发），主线程收到后按原口径计数打印并
    跳过该帧 —— 工作线程不因单帧异常退出。

    生命周期/退出码与同步版一致：流结束（read→None）→ 哨兵依次穿过
    in_q→mid_q→out_q → 主线程阻塞排空至哨兵 → join(5s) → 汇总 → 退出 0；
    RealtimeError → 打印、exit 3、**不设 stop_ev** 补哨兵阻塞排空在途帧
    （已读帧不丢，同同步版「已读的帧必然被处理完」）后 break；Ctrl+C → 130；
    工作线程外层兜底异常（per-frame try 之外）→ 打印错误、置位 stop_ev、
    下游补哨兵 → 主循环收束、exit 3；finally 依次 stop_ev → 非阻塞补哨兵
    → join(5s) → 关采集源/窗口/输出句柄（句柄在 join 之后显式关，保证缓冲
    全部落盘）。

    ★ C8 结构说明：进入 run_postprocess 的五个入参 ——
    raw（Frame.color 前向产物）、params（safety.yaml）、frame（Frame 元信息）、
    tracker（草种 TemporalTracker）、depth_ctx（src/depth3d 深度上下文）。
    其中 depth_ctx 是**唯一**的深度入口（r2 三维门控）：目录模式恒 None →
    第 4 步走原 2D 占位 mm_per_px 路径，行为与 r1 逐位一致；RealSense 模式
    有深度 → 相机系毫米 3D 门控（帧级/记录级回退规则见 postprocess 第 4 步注释）。
    本函数其余深度消费点：``compute_kp_xyz``（控制台 ``xyz=`` 行与 tracks 通道
    weed 条目 xyz）与 ``compute_crop_xyzs``（tracks 通道 protected 条目 xyz 盒中心）
    在 gate 阶段逐帧各算一次（一帧一次，与同步版一致，随结果项传回主线程）；
    ``depth3d`` 显示映射（上色窗口）在主线程渲染时按需计算。模型前向输入仍只有
    Frame.color（深度不进 preprocess_ndarray）。
    """
    # ---- 启动打印（内容只依赖只读参数，与同步版逐字一致）--------------------
    # 草种时序（C6 门控原样保留）：实机 seq_len=REALTIME_SEQUENCE_LENGTH(10**9)
    # （无限流，序列不结束）；目录模式 = 实际帧数（与 infer.py 默认序列口径一致）。
    # tracker 对象本身在 gate 线程内创建 —— 状态只归 gate 线程（单线程访问，
    # 无需锁），主线程只在 join 之后读一次汇总（join 提供 happens-before 保证）。
    if seq_len >= REALTIME_SEQUENCE_LENGTH // 2:
        print(f"[realtime] 草种时序：无限流模式，begin_sequence({seq_len})（实机帧数未知，"
              f"永不进 single_frame 模式；window_frames={params.temporal.window_frames}）")
    else:
        print(f"[realtime] 草种时序：目录模式，begin_sequence({seq_len})（实际帧数；"
              f"n<{params.temporal.window_frames} 时按 single_frame_policy="
              f"{params.temporal.single_frame_policy}）")
    print(f"[realtime] 保护作物跟踪：ttl={track_ttl}（--track-ttl）")

    # fail fast（与同步版 ProtectedCropTracker.__init__ 同口径同文案）：负 ttl
    # 若推迟到 gate 线程创建时才抛，工作线程带病退出会让主线程 in_q.put 永久
    # 阻塞（流水线失去消费端）——必须在线程启动前拒绝。
    if int(track_ttl) < 0:
        raise RealtimeError(f"ProtectedCropTracker ttl 不得为负: {int(track_ttl)}")

    # 输出句柄（UTF-8 无 BOM、\n 换行，与 infer.write_jsonl 同口径）
    tracks_out.parent.mkdir(parents=True, exist_ok=True)
    tracks_fh = tracks_out.open("w", encoding="utf-8", newline="\n")
    record_fh = None
    if record_out is not None:
        record_out.parent.mkdir(parents=True, exist_ok=True)
        record_fh = record_out.open("w", encoding="utf-8", newline="\n")
        print(f"[realtime] --record 契约 v2.0 通道 → {record_out}")

    # ---- 异步双阶段管线：三个有界队列 + 两个后台工作线程 --------------------
    # in_q: 主线程 → infer；mid_q: infer → gate；out_q: gate → 主线程。
    # None 作阶段哨兵（帧对象/结果项永不是 None）。
    in_q: queue.Queue[Any] = queue.Queue(maxsize=4)
    mid_q: queue.Queue[Any] = queue.Queue(maxsize=4)
    out_q: queue.Queue[Any] = queue.Queue(maxsize=4)
    stop_ev = threading.Event()
    #: gate 线程创建的 crop_tracker 引用（仅 join 之后由主线程读，见上方说明）
    gate_state: dict[str, Any] = {}

    exit_code = 0
    n_done = 0
    n_failed = 0
    display_on = bool(display)
    ema_dt: float | None = None
    fps_display: float | None = None
    last_ts: float | None = None
    #: tracks 通道 v2 header 是否已写（懒写：第一帧被消费时写在最前，零帧文件无 header）
    header_written = False

    def _put(q: "queue.Queue[Any]", item: Any) -> bool:
        """带背压的入队：stop_ev 置位后不再入队（停机后不向下游继续投递）。"""
        while not stop_ev.is_set():
            try:
                q.put(item, timeout=0.2)
                return True
            except queue.Full:
                continue
        return False

    def _consume(item: Any) -> bool:
        """消费一个 out_q 结果项；返回 True = 用户按 ESC/q 要求退出。

        与同步版逐帧输出逐字对应（顺序：FPS EMA → 控制台行 → tracks JSONL →
        record JSONL → n_done → 显示）；错误项按原口径计数打印后跳过该帧。
        """
        nonlocal n_done, n_failed, ema_dt, fps_display, last_ts, display_on, header_written
        if isinstance(item, dict):  # 阶段异常隔离项（{"error","stage","frame"}）
            exc = item["error"]
            n_failed += 1
            print(f"[realtime] ⚠ 帧 {item['frame'].frame_index} 处理失败"
                  f"（{item['stage']}）{type(exc).__name__}: {exc}（隔离跳过）",
                  file=sys.stderr, flush=True)
            return False
        frame, t_frame, doc, snaps, rec_by_box, kp_xyzs, crop_xyzs, laser = item

        # ---- FPS（EMA 平滑；按 read 时刻，与同步口径一致）----
        if last_ts is not None:
            dt = t_frame - last_ts
            ema_dt = dt if ema_dt is None else 0.3 * dt + 0.7 * ema_dt
            if ema_dt > 0:
                fps_display = 1.0 / ema_dt
        last_ts = t_frame

        # ---- 控制台格式化输出（C6）+ 关键点三维坐标（gate 阶段已算好）----
        n_prot = sum(1 for r in doc.records if not r.is_target)
        n_weed = sum(1 for r in doc.records if r.is_target)
        print(frame_head_line(frame.frame_index, fps_display, n_prot, n_weed))
        for s in snaps:
            print(format_protected_line(s, rec_by_box.get(tuple(float(v) for v in s.box))))
        for rec, kp_xyz in zip(doc.records, kp_xyzs):
            if rec.is_target:
                print(format_weed_line(rec, kp_xyz=kp_xyz))

        # ---- realtime_tracks.jsonl（增强通道 rtv2.0：header 懒写一次
        #      + 每帧一行 frame；常量字段只进 header，frame 行 i/t/c/w/l（l 为红点行），目标 3D k）----
        if not header_written:
            header = build_tracks_header(frame, str(doc.backend), str(doc.weights))
            tracks_fh.write(json.dumps(header, ensure_ascii=False))
            tracks_fh.write("\n")
            header_written = True
        line = build_tracks_line(frame, doc, snaps, rec_by_box, fps_display,
                                 kp_xyzs, crop_xyzs, laser)
        tracks_fh.write(json.dumps(line, ensure_ascii=False))
        tracks_fh.write("\n")
        # ---- --record：契约 v2.0 原样 JSONL（C7；FrameDocument.to_dict 不扩展）----
        if record_fh is not None:
            record_fh.write(json.dumps(doc.to_dict(), ensure_ascii=False))
            record_fh.write("\n")

        n_done += 1

        # ---- 双窗口显示（--no-display 关；ESC/q 优雅退出）----
        if display_on:
            try:
                canvas = draw_rgb_overlay(frame.color, doc, snaps, rec_by_box, fps_display, laser)
                if not show_windows(canvas, frame):
                    print("[realtime] 用户按键退出（ESC/q）")
                    return True
            except cv2.error as exc:
                print(f"[realtime] ⚠ cv2 显示不可用（{exc}），降级为无显示继续",
                      file=sys.stderr, flush=True)
                display_on = False
                close_windows()
        return False

    def _drain_until_sentinel() -> str:
        """阻塞排空 out_q 直到收到阶段哨兵（在途帧逐帧 ``_consume``）。

        返回 ``"sentinel"``（正常收尾）、``"quit"``（用户 ESC/q）或
        ``"stopped"``（stop_ev 被工作线程外层兜底异常置位且队列已空 ——
        下游已死、哨兵不再到来，停止等待以免主线程永久阻塞）。
        正常流结束与 RealtimeError 排空共用本函数（修复项1/2）。
        """
        while True:
            try:
                item = out_q.get(timeout=0.2)
            except queue.Empty:
                if stop_ev.is_set():
                    return "stopped"
                continue
            if item is None:
                return "sentinel"
            if _consume(item):
                return "quit"

    def _infer_worker() -> None:
        """infer 阶段：preprocess → 前向 → make_raw_output（唯一触碰 backend 的线程）。"""
        try:
            while not stop_ev.is_set():
                try:
                    item = in_q.get(timeout=0.2)
                except queue.Empty:
                    continue
                if item is None:  # 阶段哨兵（帧对象/结果项永不是 None）
                    _put(mid_q, None)
                    return
                frame, t_frame = item
                try:
                    # ---- 前向（C2：阈值全部来自 safety.yaml）----
                    x, meta = preprocess_ndarray(frame.color, imgsz)
                    pred = backend.run(x)
                    raw = infer_mod.make_raw_output(backend.name, pred, meta, backend.nc, backend.nk)
                except Exception as exc:  # noqa: BLE001 —— 单帧失败隔离（同 infer 口径），不杀线程
                    _put(mid_q, {"error": exc, "stage": "infer", "frame": frame})
                    continue
                _put(mid_q, (frame, t_frame, raw))
        except Exception as exc:  # noqa: BLE001 —— 外层兜底（修复项1）：
            # per-frame try **之外**的异常若不接住，本线程消失 → 主线程
            # in_q.put 永久阻塞（只能 Ctrl+C）。打印明确错误 → 置位 stop_ev
            # （_put 与主循环都检查它，主线程得以解除阻塞退出，exit 3）→
            # best-effort 向下游补 None 哨兵（下游队列满则吞掉，不阻塞）。
            print(f"[realtime] ❌ 工作线程 {threading.current_thread().name} 异常退出: "
                  f"{type(exc).__name__}: {exc}", file=sys.stderr, flush=True)
            stop_ev.set()
            try:
                mid_q.put_nowait(None)
            except queue.Full:
                pass

    def _gate_worker() -> None:
        """gate 阶段：七步管线 + 跟踪 + 相机系三维坐标（状态只归本线程）。"""
        try:
            # ---- 状态只归 gate 线程：tracker 在此创建、此后仅本线程读写（无锁）；
            # grass_tracker 完全私有于本线程，crop_tracker 仅在 join 后供主线程读
            # 汇总。cfg/weights_label/imgsz/params/seq_len/track_ttl 为闭包只读参数。----
            grass_tracker = temporal_mod.TemporalTracker(params.temporal)
            grass_tracker.begin_sequence(int(seq_len))
            crop_tracker = ProtectedCropTracker(ttl=track_ttl)
            gate_state["crop_tracker"] = crop_tracker
            while not stop_ev.is_set():
                try:
                    item = mid_q.get(timeout=0.2)
                except queue.Empty:
                    continue
                if item is None:  # 阶段哨兵
                    _put(out_q, None)
                    return
                if isinstance(item, dict):  # infer 阶段错误项：原样转发给主线程计数
                    _put(out_q, item)
                    continue
                frame, t_frame, raw = item
                try:
                    frame_input = make_frame_input(frame, weights_label, cfg)
                    # 深度上下文：3D 门控与 XYZ 共用同一份（目录模式恒 None → 2D 路径）
                    depth_ctx = depth3d.build_depth_context(frame)
                    doc = pp.run_postprocess(raw, params, frame_input,
                                             tracker=grass_tracker, depth_ctx=depth_ctx)

                    # ---- 保护作物株级跟踪（C5）+ 记录按框对齐（供行文本/通道复用）----
                    protected_boxes = [tuple(float(v) for v in r.bbox)
                                       for r in doc.records if not r.is_target]
                    snaps = crop_tracker.update(protected_boxes)
                    rec_by_box: dict[tuple[float, ...], io.TargetRecord] = {}
                    for rec in doc.records:
                        if not rec.is_target:
                            rec_by_box.setdefault(tuple(float(v) for v in rec.bbox), rec)

                    # ---- 相机系三维坐标（C8，供控制台与 tracks 通道传输）：在本
                    # 阶段用同一份 depth_ctx 算好，随结果项回主线程（主线程不重复
                    # 构建/查询 DepthContext）----
                    kp_xyzs = compute_kp_xyz(doc, depth_ctx)
                    crop_xyzs = compute_crop_xyzs(snaps, depth_ctx)

                    # ---- 红点（激光光点）检测 + 相机系三维坐标（gate 阶段算好，随
                    # 结果项回主线程）：detect_laser 用「近白偏红核心 + 外围红晕」双层
                    # 判别，返回 (u, v, redBloom)；命中时 depth_ctx.point3d 拿 XYZ(mm)
                    # （无深度/采样失败 → None），主线程 _proto_pt 重排为协议系米并写
                    # 帧行 l。检测异常隔离在本帧内，不让红点功能拖垮整条跟踪管线。
                    # 检测结果按 1Hz 限流打一行日志（组播当前无消费者，只能看控制台）。----
                    laser: "tuple[float, float, tuple[float, float, float] | None] | None" = None
                    laser_score = 0.0
                    try:
                        laser_hit = laser_detector.detect_laser(frame.color)
                        if laser_hit is not None:
                            lu, lv, laser_score = laser_hit
                            laser_xyz = (depth_ctx.point3d(lu, lv)
                                         if depth_ctx is not None else None)
                            laser = (lu, lv, laser_xyz)
                    except Exception:  # noqa: BLE001 —— 红点检测失败按未检测到降级
                        laser = None
                        laser_score = 0.0
                    _log_laser(laser, laser_score)
                except Exception as exc:  # noqa: BLE001 —— 单帧失败隔离（同 infer 口径），不杀线程
                    _put(out_q, {"error": exc, "stage": "gate", "frame": frame})
                    continue
                _put(out_q, (frame, t_frame, doc, snaps, rec_by_box, kp_xyzs, crop_xyzs, laser))
        except Exception as exc:  # noqa: BLE001 —— 外层兜底（修复项1）：
            # 含 tracker 构造在内的 per-frame try **之外**的异常若不接住，本线程
            # 消失 → 主线程 in_q.put 永久阻塞，且汇总处 gate_state["crop_tracker"]
            # KeyError。打印明确错误 → 置位 stop_ev（主线程解除阻塞退出，exit 3）→
            # best-effort 向下游补 None 哨兵（队列满则吞掉）。
            print(f"[realtime] ❌ 工作线程 {threading.current_thread().name} 异常退出: "
                  f"{type(exc).__name__}: {exc}", file=sys.stderr, flush=True)
            stop_ev.set()
            try:
                out_q.put_nowait(None)
            except queue.Full:
                pass

    # ---- 启动工作线程（命名 + daemon 兜底：主进程退出时不残留）----
    infer_t = threading.Thread(target=_infer_worker, name="realtime-infer", daemon=True)
    gate_t = threading.Thread(target=_gate_worker, name="realtime-gate", daemon=True)
    infer_t.start()
    gate_t.start()

    t0 = time.time()
    try:
        # 采集器 start（RealSense pipeline / 目录清单）：无相机/无 SDK 时给出明确
        # 报错与降级指引（不崩溃、退出码非 0 —— T1 质量门），此处统一接住。
        try:
            source.__enter__()
        except RealtimeError as exc:
            print(f"[realtime] ❌ {exc}", file=sys.stderr)
            exit_code = 2
            return exit_code
        quit_req = False
        while True:
            # ---- ① 先排空 out_q（get_nowait 处理全部可得结果）—— ★ 不死锁
            # 不变量：只有先排空 out_q，流水线下游才有空槽逐级向前腾挪，
            # ③ 的 in_q.put（阻塞背压）才保证能返回（详见 docstring）。----
            got_sentinel = False
            while True:
                try:
                    item = out_q.get_nowait()
                except queue.Empty:
                    break
                if item is None:
                    # 正常收尾哨兵只在下方「流结束」分支注入，此处理论不可达；
                    # 收到即按收尾处理（不再补放哨兵）。
                    got_sentinel = True
                    break
                if _consume(item):
                    quit_req = True
                    break
            if got_sentinel or quit_req:
                break
            # 修复项1：worker 外层兜底异常会置位 stop_ev → 主循环立即收束
            #（下方循环后统一判 exit 3），不再读帧/入队。
            if stop_ev.is_set():
                break

            # ---- ② 读一帧 ----
            try:
                frame = source.read()
            except RealtimeError as exc:
                print(f"[realtime] ❌ {exc}", file=sys.stderr)
                exit_code = 3
                # 修复项2：不设 stop_ev —— 已入队的在途帧必须全部产出（与同步版
                # 「已读的帧必然被处理完」对齐）：补哨兵后走与「正常流结束」相同的
                # 阻塞排空（逐帧 _consume 直到哨兵），排空完再 break（退出码保持 3）。
                _put(in_q, None)
                _drain_until_sentinel()
                break
            if frame is None:
                # ---- 正常流结束：哨兵依次穿过 in_q → infer → mid_q → gate →
                # out_q，主线程阻塞排空 out_q 直到收到哨兵（在途帧全部消费完）。----
                # 修复项1：补哨兵也走 _put（stop_ev 置位时立即返回 False ——
                # worker 已死则 in_q 无人消费，阻塞 put 会永久挂起）。
                _put(in_q, None)
                status = _drain_until_sentinel()
                if status == "sentinel":
                    print(f"[realtime] 流结束（共读取 {source.frames_read} 帧）")
                break
            t_frame = time.time()
            # ---- ③ 放入 in_q（阻塞背压）：见 ① 的不变量；修复项1：同时感知
            # stop_ev —— worker 死亡后 in_q 无人消费，纯阻塞 put 会永久挂起 ----
            if not _put(in_q, (frame, t_frame)):
                break  # stop_ev 置位（worker 死亡）→ 收束，循环后判 exit 3
        # 修复项1：worker 外层兜底异常置位 stop_ev（此刻 finally 尚未执行）→
        # 非正常收尾，退出码不能是 0 → 归为 3（处理失败）。正常流结束/ESC 退出时
        # stop_ev 尚未置位（finally 才 set），既有语义（0/130/2）不受影响。
        if stop_ev.is_set() and exit_code == 0:
            exit_code = 3
        # KeyboardInterrupt 在读帧/排空/入队任意点触发都走此分支（与同步版同位）
    except KeyboardInterrupt:
        print("\n[realtime] 用户中断（Ctrl+C），优雅退出", file=sys.stderr)
        exit_code = 130
    finally:
        # ---- 收尾顺序：停线程 → 非阻塞补哨兵 → join → 关源/窗口/输出句柄 ----
        stop_ev.set()
        for _q in (in_q, mid_q, out_q):
            try:
                _q.put_nowait(None)  # 非阻塞补哨兵：唤醒可能停在 get 上的工作线程
            except queue.Full:
                pass
        infer_t.join(timeout=5.0)
        gate_t.join(timeout=5.0)
        try:
            source.__exit__(None, None, None)  # RealSense pipeline 释放 / 目录无资源
        except Exception:  # noqa: BLE001 —— 释放失败不吞掉正常退出码
            pass
        close_windows()  # 优雅释放：窗口
        # 显式关闭输出句柄（同步版遗漏，异步下必须在 join 之后关）：此刻主线程
        # 已停止消费 out_q、工作线程已退出且从不写文件 —— 关闭保证缓冲全部落盘，
        # 且此后没有任何线程会写已关闭的句柄。
        tracks_fh.close()
        if record_fh is not None:
            record_fh.close()

    elapsed = time.time() - t0
    fps_avg = (n_done / elapsed) if (elapsed > 0 and n_done) else 0.0
    print("=" * 78)
    print(f"[realtime] 处理 {n_done} 帧（失败隔离 {n_failed} 帧）/ {elapsed:.3f}s "
          f"→ 平均 {fps_avg:.2f} fps")
    # crop_tracker 只归 gate 线程；此处已在 join 之后（happens-before），安全读取。
    # 修复项1：gate 线程若在外层兜底异常中退出（含 tracker 构造失败），gate_state
    # 可能没有该键 → 防御式读取，打印「不可用」而不是 KeyError。
    crop_tracker = gate_state.get("crop_tracker")
    if crop_tracker is not None:
        print(f"[realtime] 保护作物：本轮累计 id={crop_tracker._next_crop_id - 1}、"
              f"结束时存活轨迹={crop_tracker.n_tracks}")
    else:
        print("[realtime] 保护作物：不可用（gate 线程未完成初始化或已异常退出）")
    print(f"[realtime] 增强通道（{TRACKS_PROTO}）→ {tracks_out}")
    if record_fh is not None or record_out is not None:
        print(f"[realtime] 契约 v2.0 通道 → {record_out}")
    print(f"[realtime] 🔒 fire_allowed = null（{io.FIRE_ALLOWED_OWNER}）；"
          f"门控按深度有无走 3D/2D 路径，条目 xyz 为相机系坐标（C8）")
    print("=" * 78)
    if n_done == 0 and n_failed > 0 and exit_code == 0:
        exit_code = 3  # 全部帧处理失败 → 非零退出（不静默通过）
    return exit_code


# ---------------------------------------------------------------------------
# 11. CLI
# ---------------------------------------------------------------------------
def build_arg_parser() -> argparse.ArgumentParser:
    """构造 CLI 解析器（T3 完整版）。"""
    p = argparse.ArgumentParser(
        description=(
            "实机程序（realtime.py）：RealSense/目录采集 + ep400 关键点模型 + 七步后处理 + "
            "保护作物株级 id + 深度三维门控与相机系坐标（C8）。"
            "🔒 fire_allowed 归控制侧，本程序不产出（C4）。"
        ),
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    p.add_argument("--source", required=True,
                   help="'realsense' 或包含图片的目录路径（目录=按文件名排序逐帧）")
    p.add_argument("--backend", choices=("torch", "onnx"), default="torch",
                   help="推理后端（torch 默认走 GPU；onnx 为 CPU 复现口径）")
    p.add_argument("--weights", type=Path, default=DEFAULT_WEIGHTS,
                   help="PyTorch 权重 .pt（ep400 真实数据模型）")
    p.add_argument("--onnx", type=Path, default=DEFAULT_ONNX,
                   help="ONNX 模型（ep400 导出产物）")
    p.add_argument("--config", type=Path, default=PROJECT_ROOT / "configs" / "safety.yaml",
                   help="阈值配置 yaml（真源，C5）")
    p.add_argument("--imgsz", type=int, default=None,
                   help="网络输入边长（默认取 configs/export.yaml::imgsz）")
    p.add_argument("--track-ttl", type=int, default=DEFAULT_TRACK_TTL,
                   help="保护作物容忍丢失窗口（帧；0 = 丢失即断）")
    p.add_argument("--max-frames", type=int, default=0,
                   help="最多处理 N 帧（0 = 不限）；到达后 read() 返回 None（流结束）")
    p.add_argument("--record", action="store_true",
                   help="逐帧落盘契约 v2.0 原样 JSONL（FrameDocument.to_dict，UTF-8 无 BOM）")
    p.add_argument("--record-out", type=Path, default=None,
                   help="--record 输出路径（默认 records_realtime_<backend>.jsonl，cwd）")
    p.add_argument("--tracks-out", type=Path, default=None,
                   help=f"增强通道输出路径（默认 {TRACKS_OUT_DEFAULT}，cwd）")
    p.add_argument("--no-display", action="store_true",
                   help="无头模式，不打开 cv2 窗口（目录回归 / 远程会话用）")
    p.add_argument("--list-frames", action="store_true",
                   help="只列出将被处理的帧文件（目录模式诊断用）")
    p.add_argument("--no-temporal", action="store_true",
                   help="关闭草种时序门控（temporal.window_frames 置 1，首帧即进候选，"
                        "不再因 temporal_unstable 被拦）；单帧出图/联调常用")
    return p


def _dir_frame_list(source: str, max_frames: int | None) -> int:
    """--list-frames：打印帧清单并返回帧数（诊断辅助，不读图内容）。"""
    src = DirectorySource(source, max_frames=max_frames)
    for i, p in enumerate(src._files):  # noqa: SLF001 —— 单文件内部诊断
        print(f"[realtime]   frame[{i:03d}] = {p.name}")
    return len(src._files)


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    max_frames = args.max_frames if args.max_frames and args.max_frames > 0 else None
    imgsz = int(args.imgsz) if args.imgsz is not None else _load_export_imgsz()

    print("=" * 78)
    print("实机程序 realtime.py（T3：采集/预处理/跟踪 + 模型加载/帧循环/输出）")
    print(f"[realtime] python     = {sys.executable}")
    print(f"[realtime] project    = {PROJECT_ROOT}")
    print(f"[realtime] config dir = {CONFIG_DIR}")
    print(f"[realtime] imgsz      = {imgsz}（--imgsz 或 configs/export.yaml）")
    print(f"[realtime] 阈值配置   = {args.config}")
    print(f"[realtime] 🔒 fire_allowed 归控制侧（C4）；门控：有深度（RealSense）走 3D "
          f"相机系毫米（box3d），无深度（目录模式）/ infer.py 走原 2D 占位 mm_per_px 路径（C8）")
    print("=" * 78)

    # --list-frames：诊断分支（不需要采集器/模型）
    if args.list_frames:
        if args.source == "realsense":
            print("[realtime] --list-frames 仅支持目录模式", file=sys.stderr)
            return 2
        n = _dir_frame_list(str(_resolve(Path(args.source))), max_frames)
        print(f"[realtime] 共 {n} 帧（--max-frames={args.max_frames}）")
        return 0

    # ---- 配置（C5）----
    try:
        cfg, params = load_safety_params(_resolve(Path(args.config)), imgsz=imgsz)
    except Exception as exc:  # noqa: BLE001
        print(f"[realtime] ❌ 配置加载失败：{type(exc).__name__}: {exc}", file=sys.stderr)
        return 2
    print(f"[realtime] 七步管线 = {' → '.join(pp.PIPELINE_STEPS)}")
    # --no-temporal：把草种时序门控窗口置 1（首帧即进候选，不再因 temporal_unstable
    # 被拦）——window_frames=1 在 src/temporal.py 里即「不做时序门控」的合法语义。
    if args.no_temporal:
        params = dc_replace(params, temporal=dc_replace(params.temporal, window_frames=1))
        print("[realtime] ⚙ --no-temporal：草种时序门控已关闭（temporal.window_frames=1）")

    # ---- 采集源构造（目录模式可在此失败：路径不存在/无图片 → exit 2）----
    try:
        source = open_source(str(_resolve(Path(args.source))) if args.source != "realsense"
                             else args.source, max_frames)
    except RealtimeError as exc:
        print(f"[realtime] ❌ {exc}", file=sys.stderr)
        return 2

    # ---- 序列长度：实机无限流传大数；目录模式传实际帧数 ----
    if isinstance(source.backend, DirectorySource):
        seq_len = len(source.backend)
    else:
        seq_len = REALTIME_SEQUENCE_LENGTH

    # ---- 后端加载（C4 序列之后；schema 校验在 infer 类内 / load_onnx_backend 内）----
    weights_label: str
    try:
        if args.backend == "torch":
            weights = _resolve(Path(args.weights))
            backend: Any = load_torch_backend(weights, imgsz=imgsz)
            weights_label = str(weights)
        else:
            onnx_path = _resolve(Path(args.onnx))
            backend = load_onnx_backend(onnx_path)
            weights_label = str(onnx_path)
    except RealtimeError as exc:
        print(f"[realtime] ❌ {exc}", file=sys.stderr)
        return 2
    except Exception as exc:  # noqa: BLE001 —— 不静默通过
        print(f"[realtime] ❌ 后端加载失败：{type(exc).__name__}: {exc}", file=sys.stderr)
        return 2

    # ---- 输出路径 ----
    tracks_out = Path(args.tracks_out) if args.tracks_out is not None else Path(TRACKS_OUT_DEFAULT)
    record_out = (Path(args.record_out) if args.record_out is not None
                  else Path(f"records_realtime_{args.backend}.jsonl")) if args.record else None

    # ---- 主循环 ----
    return run_frame_loop(
        source=source,
        backend=backend,
        cfg=cfg,
        params=params,
        imgsz=imgsz,
        weights_label=weights_label,
        seq_len=seq_len,
        track_ttl=int(args.track_ttl),
        tracks_out=tracks_out,
        record_out=record_out,
        display=not args.no_display,
    )


if __name__ == "__main__":
    raise SystemExit(main())
