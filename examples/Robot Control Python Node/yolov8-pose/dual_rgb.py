# -*- coding: utf-8 -*-
"""双路 RGB 择一与 image 载荷解析纯逻辑（不依赖 torch / 网络 / 相机硬件）。

职责：
1. 定义 depth / image_realsense / image_stereo / camera_info 话题常量与白名单；
2. 解析 image_msg 的 24 字节头（6 个 u32）并按 codec 解码（0=raw BGR，1=JPEG q90）；
3. 按有效性与新鲜度从两路图像槽中择一，并按所选来源匹配 camera_info 内参。

node_main.py 组播收流循环复用本模块，单测可直接导入本模块验证而不必加载
torch/realtime 等重量级依赖。
"""

from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Any, Callable

import cv2
import numpy as np

TOPIC_DEPTH = "robot_control/depth"
TOPIC_IMAGE = "robot_control/image_realsense"
TOPIC_IMAGE_STEREO = "robot_control/image_stereo"
TOPIC_CAM_INFO = "robot_control/camera_info"

#: 图像话题 -> camera_info 的 camera 字段值；两者严格一一对应，禁止交叉套用内参
IMAGE_ORIGIN = {
    TOPIC_IMAGE: "realsense",
    TOPIC_IMAGE_STEREO: "stereo",
}
#: 固定顺序用于择一平分时间戳时的确定性裁决（先列者胜出）
IMAGE_TOPICS = (TOPIC_IMAGE, TOPIC_IMAGE_STEREO)
IMAGE_HEADER = "<6I"           # seq / width / height / channels / step / codec
IMAGE_HEADER_SIZE = struct.calcsize(IMAGE_HEADER)


def fnv1a32(text: str) -> int:
    """FNV-1a 32 位，与 C++ fragment_codec.cpp 的 topic_hash 同口径（先去前导斜杠）。"""
    h = 2166136261
    for b in text.encode("ascii"):
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


TOPIC_HASH_TO_IMAGE = {fnv1a32(t): t for t in IMAGE_TOPICS}
WANT_TOPIC_HASH = {fnv1a32(TOPIC_DEPTH)} | set(TOPIC_HASH_TO_IMAGE)


@dataclass
class ImagePacket:
    """一条校验通过的 image 载荷：头字段 + 解码后的 BGR 彩色图。"""

    seq: int
    width: int
    height: int
    channels: int
    step: int
    codec: int
    color: np.ndarray


@dataclass
class DecodeResult:
    """解码结果：成功时 packet 非空，失败时 reason 标记统计分类。"""

    packet: ImagePacket | None = None
    reason: str | None = None        # None / "bad_payload" / "jpeg_fail"
    codec: int | None = None


def decode_image_payload(
    blob: bytes,
    jpeg_decoder: Callable[[np.ndarray], Any] | None = None,
) -> DecodeResult:
    """解析 image_msg 24 字节头并按 codec 还原 BGR 图。

    width/height/channels/step 恒为解压后的原始图像尺寸，与深度逐像素对齐；
    codec=1 时剩余全部字节为 JPEG 码流，不按 step*height 校验长度。
    jpeg_decoder 可注入以便单测，默认 cv2.imdecode(..., IMREAD_COLOR)。
    """
    if len(blob) < IMAGE_HEADER_SIZE:
        return DecodeResult(reason="bad_payload")
    seq, w, h, channels, step, codec = struct.unpack(IMAGE_HEADER, blob[:IMAGE_HEADER_SIZE])
    if w == 0 or h == 0:
        return DecodeResult(reason="bad_payload")

    if codec == 1:
        decoder = jpeg_decoder if jpeg_decoder is not None else (
            lambda arr: cv2.imdecode(arr, cv2.IMREAD_COLOR)
        )
        try:
            arr = np.frombuffer(blob, dtype=np.uint8, offset=IMAGE_HEADER_SIZE)
            color = decoder(arr)
        except Exception:
            return DecodeResult(reason="jpeg_fail", codec=codec)
        if color is None or not isinstance(color, np.ndarray):
            return DecodeResult(reason="jpeg_fail", codec=codec)
        if color.ndim != 3 or color.shape[2] != 3:
            return DecodeResult(reason="jpeg_fail", codec=codec)
        if color.shape[0] != h or color.shape[1] != w:
            # 解码尺寸与头声明不符，防错丢弃
            return DecodeResult(reason="jpeg_fail", codec=codec)
        return DecodeResult(
            packet=ImagePacket(int(seq), w, h, channels, step, codec, color),
            codec=codec,
        )

    if codec != 0:
        return DecodeResult(reason="bad_payload", codec=codec)

    # raw 原始 BGR：偏移 24、按 step*h 校验并还原
    if (channels == 0 or step == 0 or step > w * channels
            or len(blob) < IMAGE_HEADER_SIZE + step * h):
        return DecodeResult(reason="bad_payload", codec=codec)
    buf = np.frombuffer(blob, dtype=np.uint8, count=step * h,
                        offset=IMAGE_HEADER_SIZE).reshape(h, step)
    view = buf[:, :w * channels].reshape(h, w, channels)
    if channels == 3:
        color = view.copy()
    elif channels == 1:
        color = cv2.cvtColor(view, cv2.COLOR_GRAY2BGR)
    elif channels == 4:
        color = cv2.cvtColor(view, cv2.COLOR_BGRA2BGR)
    else:
        return DecodeResult(reason="bad_payload", codec=codec)
    return DecodeResult(
        packet=ImagePacket(int(seq), w, h, channels, step, codec, color),
        codec=codec,
    )


def choose_image_source(
    image_slots: dict[str, tuple[int, Any, float]],
) -> str | None:
    """按新鲜度择一：两路都有有效图时取到达时刻最新的一路，都无则返回 None。

    image_slots 的值形如 (seq, color, arrived_monotonic)，仅由校验通过的载荷写入。
    """
    best_topic: str | None = None
    best_key: tuple[float, int] | None = None
    for idx, topic in enumerate(IMAGE_TOPICS):
        slot = image_slots.get(topic)
        if slot is None or slot[1] is None:
            continue
        key = (float(slot[2]), -idx)
        if best_key is None or key > best_key:
            best_key = key
            best_topic = topic
    return best_topic


def camera_of_payload(payload: dict[str, Any]) -> str | None:
    """从 camera_info 载荷取 camera 字段（只认 realsense / stereo）。"""
    camera = payload.get("camera")
    if not isinstance(camera, str):
        return None
    origin = camera.strip().lower()
    return origin if origin in set(IMAGE_ORIGIN.values()) else None


def intrinsics_for(
    cam_payloads: dict[str, dict[str, Any]],
    origin: str,
    iw: int,
    ih: int,
) -> tuple[float | None, float | None, float | None, float | None]:
    """按所选 RGB 来源的原始尺寸换算内参；缺失或非法时整体返回 None，绝不跨来源借用。"""
    cam = cam_payloads.get(origin)
    if not isinstance(cam, dict):
        return None, None, None, None
    try:
        cam_w = float(cam["width"])
        cam_h = float(cam["height"])
        if cam_w <= 0 or cam_h <= 0:
            return None, None, None, None
        sx = iw / cam_w
        sy = ih / cam_h
        return (
            float(cam["fx"]) * sx,
            float(cam["fy"]) * sy,
            float(cam["cx"]) * sx,
            float(cam["cy"]) * sy,
        )
    except (KeyError, TypeError, ValueError):
        return None, None, None, None
