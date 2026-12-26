# -*- coding: utf-8 -*-
"""T2B：双路 RGB 择一、来源内参匹配与 codec=0/1 载荷解析单测（unittest / CTest）。

不依赖 torch / realtime / 相机硬件：用 sys.modules 桩加载 node_main.py，
直接驱动其 _dispatch / _on_image / _try_pair / _set_cam_payload 真实实现。
"""

import cv2
import numpy as np
import runpy
import struct
import sys
import types
import unittest
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
PY_NODE_DIR = REPO_ROOT / "examples" / "Robot Control Python Node" / "yolov8-pose"
sys.path.insert(0, str(PY_NODE_DIR))

import dual_rgb as dr  # noqa: E402


def make_image_blob(seq, w, h, channels, step, codec, payload):
    return struct.pack("<6I", seq, w, h, channels, step, codec) + payload


def make_depth_blob(seq, w, h, z=1.5):
    arr = np.full((h, w), z, dtype="<f4")
    return struct.pack("<IIIfI", seq, w, h, 4.5, w * h) + arr.tobytes()


def make_jpeg(w, h, seed=7):
    color = np.full((h, w, 3), seed, dtype=np.uint8)
    ok, buf = cv2.imencode(".jpg", color, [cv2.IMWRITE_JPEG_QUALITY, 90])
    assert ok
    return buf.tobytes()


class DualRgbPayloadTest(unittest.TestCase):
    def test_whitelist_contains_both_image_topics(self):
        self.assertIn(dr.fnv1a32(dr.TOPIC_DEPTH), dr.WANT_TOPIC_HASH)
        self.assertIn(dr.fnv1a32(dr.TOPIC_IMAGE), dr.WANT_TOPIC_HASH)
        self.assertIn(dr.fnv1a32(dr.TOPIC_IMAGE_STEREO), dr.WANT_TOPIC_HASH)
        self.assertEqual(len(dr.WANT_TOPIC_HASH), 3)

    def test_decode_raw_codec0(self):
        w, h, ch = 4, 3, 3
        raw = np.arange(w * h * ch, dtype=np.uint8).tobytes()
        blob = make_image_blob(9, w, h, ch, w * ch, 0, raw)
        res = dr.decode_image_payload(blob)
        self.assertIsNone(res.reason)
        self.assertEqual(res.packet.codec, 0)
        self.assertEqual(res.packet.seq, 9)
        self.assertEqual(res.packet.color.shape, (h, w, 3))
        self.assertEqual(res.packet.color.tobytes(), raw)

    def test_decode_jpeg_codec1_and_reject_bad(self):
        w, h = 32, 24
        jpeg = make_jpeg(w, h)
        blob = make_image_blob(12, w, h, 3, w * 3, 1, jpeg)
        res = dr.decode_image_payload(blob)
        self.assertIsNone(res.reason)
        self.assertEqual(res.packet.codec, 1)
        self.assertEqual(res.packet.color.shape, (h, w, 3))
        self.assertEqual(res.packet.step, w * 3)

        # 头声明尺寸与 JPEG 解码尺寸不符 -> jpeg_fail
        bad_size = make_image_blob(13, w + 1, h, 3, (w + 1) * 3, 1, jpeg)
        self.assertEqual(dr.decode_image_payload(bad_size).reason, "jpeg_fail")
        # 损坏码流 -> jpeg_fail
        bad_jpeg = make_image_blob(14, w, h, 3, w * 3, 1, b"not a jpeg")
        self.assertEqual(dr.decode_image_payload(bad_jpeg).reason, "jpeg_fail")
        # 未知 codec / 截断 raw / 截断头 -> bad_payload
        self.assertEqual(dr.decode_image_payload(
            make_image_blob(15, w, h, 3, w * 3, 2, jpeg)).reason, "bad_payload")
        self.assertEqual(dr.decode_image_payload(
            make_image_blob(16, w, h, 3, w * 3, 0, b"\x00\x01")).reason, "bad_payload")
        self.assertEqual(dr.decode_image_payload(b"\x00" * 20).reason, "bad_payload")

    def test_choose_source_and_intrinsics_isolation(self):
        rs_cam = {"camera": "realsense", "fx": 600.0, "fy": 600.0,
                  "cx": 32.0, "cy": 24.0, "width": 64, "height": 48}
        st_cam = {"camera": "stereo", "fx": 1000.0, "fy": 1000.0,
                  "cx": 80.0, "cy": 60.0, "width": 160, "height": 120}
        cams = {"realsense": rs_cam, "stereo": st_cam}
        self.assertEqual(dr.camera_of_payload(rs_cam), "realsense")
        self.assertIsNone(dr.camera_of_payload({"fx": 1.0}))  # 缺 camera 字段
        self.assertEqual(dr.intrinsics_for(cams, "stereo", 160, 120),
                         (1000.0, 1000.0, 80.0, 60.0))
        self.assertEqual(dr.intrinsics_for(cams, "realsense", 64, 48),
                         (600.0, 600.0, 32.0, 24.0))
        # 只有源内参时按原始尺寸比例换算
        self.assertEqual(dr.intrinsics_for(cams, "stereo", 80, 60),
                         (500.0, 500.0, 40.0, 30.0))
        # 缺失来源内参不得借用另一路
        self.assertEqual(dr.intrinsics_for({"stereo": st_cam}, "realsense", 64, 48),
                         (None, None, None, None))

        dummy = np.zeros((1, 1, 3), dtype=np.uint8)
        self.assertIsNone(dr.choose_image_source({}))
        slots = {dr.TOPIC_IMAGE_STEREO: (1, dummy, 10.0),
                 dr.TOPIC_IMAGE: (2, dummy, 11.0)}
        self.assertEqual(dr.choose_image_source(slots), dr.TOPIC_IMAGE)
        slots[dr.TOPIC_IMAGE_STEREO] = (3, dummy, 12.0)
        self.assertEqual(dr.choose_image_source(slots), dr.TOPIC_IMAGE_STEREO)


class NodeMainDualRgbTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # 桩掉重量级依赖，加载 node_main.py 真实的 MulticastFrameSource 实现
        bootstrap = types.ModuleType("src._bootstrap")
        bootstrap.ensure_ultralytics_config_dir = lambda: str(PY_NODE_DIR)
        src_pkg = types.ModuleType("src")
        src_pkg.__path__ = []
        torch_stub = types.ModuleType("torch")
        rt_stub = types.ModuleType("realtime")

        @dataclass
        class Frame:
            color: object
            depth: object
            depth_fx: object
            frame_index: int
            source: str
            timestamp: float
            depth_fy: object = None
            depth_cx: object = None
            depth_cy: object = None
            depth_scale: object = None

        rt_stub.Frame = Frame
        saved = {k: sys.modules.get(k) for k in ("src", "src._bootstrap", "torch", "realtime")}
        sys.modules["src"] = src_pkg
        sys.modules["src._bootstrap"] = bootstrap
        sys.modules["torch"] = torch_stub
        sys.modules["realtime"] = rt_stub
        try:
            cls.ns = runpy.run_path(str(PY_NODE_DIR / "node_main.py"),
                                    run_name="dual_rgb_unit_test")
        finally:
            for k, v in saved.items():
                if v is None:
                    sys.modules.pop(k, None)
                else:
                    sys.modules[k] = v

    def new_source(self):
        return self.ns["MulticastFrameSource"]()

    def test_dispatch_split_slots_and_freshness_selection(self):
        src = self.new_source()
        fnv = self.ns["fnv1a32"]
        topic_rs = dr.TOPIC_IMAGE
        topic_st = dr.TOPIC_IMAGE_STEREO
        rs_cam = {"camera": "realsense", "fx": 600.0, "fy": 600.0,
                  "cx": 32.0, "cy": 24.0, "width": 64, "height": 48}
        st_cam = {"camera": "stereo", "fx": 1000.0, "fy": 1000.0,
                  "cx": 80.0, "cy": 60.0, "width": 160, "height": 120}
        src._set_cam_payload(rs_cam)
        src._set_cam_payload(st_cam)
        self.assertEqual(set(src._cam_payloads), {"realsense", "stereo"})

        # 两路均无图像，只有深度也不崩
        src._dispatch(fnv(dr.TOPIC_DEPTH), make_depth_blob(1, 20, 15))
        self.assertEqual(src._frames_built, 0)

        # 先只来深度、无图像，不建帧
        src._dispatch(fnv(dr.TOPIC_DEPTH), make_depth_blob(1, 20, 15))
        self.assertEqual(src._frames_built, 0)

        # stereo JPEG 到达，落到 stereo 槽并与已有深度配对，内参取 stereo
        st_blob = make_image_blob(1, 160, 120, 3, 480, 1, make_jpeg(160, 120, 11))
        src._dispatch(fnv(topic_st), st_blob)
        self.assertIn(topic_st, src._image_slots)
        self.assertNotIn(topic_rs, src._image_slots)
        self.assertEqual(src._frames_built, 1)
        self.assertEqual(src._stats["jpeg_ok"], 1)
        frame = src.read(timeout=0.01)
        self.assertEqual(frame.source, "multicast:stereo")
        self.assertEqual(frame.color.shape, (120, 160, 3))
        self.assertEqual(frame.depth.shape, (120, 160))
        self.assertAlmostEqual(frame.depth_fx, 1000.0)
        self.assertEqual(src._stats["pair_stereo"], 1)

        # 同 seq 深度再来：按话题去重不重复建帧
        src._dispatch(fnv(dr.TOPIC_DEPTH), make_depth_blob(2, 20, 15))
        self.assertEqual(src._frames_built, 1)

        # realSense raw 更新到达（时间更新）-> 择 realsense，内参 600 而非 stereo 1000
        raw_rs = np.full((48, 64, 3), 33, dtype=np.uint8).tobytes()
        rs_blob = make_image_blob(3, 64, 48, 3, 192, 0, raw_rs)
        src._dispatch(fnv(topic_rs), rs_blob)
        self.assertEqual(src._frames_built, 2)
        frame2 = src.read(timeout=0.01)
        self.assertEqual(frame2.source, "multicast:realsense")
        self.assertEqual(frame2.color.shape, (48, 64, 3))
        self.assertEqual(frame2.depth.shape, (48, 64))
        self.assertAlmostEqual(frame2.depth_fx, 600.0)
        self.assertEqual(src._stats["pair_realsense"], 1)
        self.assertEqual(src._last_image_origin, "realsense")
        desc = src.describe()
        for token in ("图像realsense=1", "图像stereo=1", "配对realsense=1",
                      "配对stereo=1", "jpeg成功=1", "jpeg失败=0", "当前来源=realsense"):
            self.assertIn(token, desc)

    def test_missing_source_intrinsics_not_borrowed(self):
        src = self.new_source()
        fnv = self.ns["fnv1a32"]
        src._set_cam_payload({"camera": "stereo", "fx": 1000.0, "fy": 1000.0,
                              "cx": 80.0, "cy": 60.0, "width": 160, "height": 120})
        src._dispatch(fnv(dr.TOPIC_DEPTH), make_depth_blob(1, 20, 15))
        raw_rs = np.full((48, 64, 3), 9, dtype=np.uint8).tobytes()
        src._dispatch(fnv(dr.TOPIC_IMAGE), make_image_blob(2, 64, 48, 3, 192, 0, raw_rs))
        frame = src.read(timeout=0.01)
        self.assertEqual(frame.source, "multicast:realsense")
        self.assertIsNone(frame.depth_fx)
        self.assertIsNone(frame.depth_fy)
        self.assertIsNone(frame.depth_cx)
        self.assertIsNone(frame.depth_cy)

    def test_malformed_camera_info_and_jpeg_failure_no_crash(self):
        src = self.new_source()
        fnv = self.ns["fnv1a32"]
        src._set_cam_payload({"fx": 123.0, "width": 64, "height": 48})  # 缺 camera
        self.assertEqual(src._cam_payloads, {})

        # JPEG 头声明 160x120，但码流实际 32x24 -> 尺寸校验拒收，不污染槽
        bad = make_image_blob(5, 160, 120, 3, 480, 1, make_jpeg(32, 24))
        src._dispatch(fnv(dr.TOPIC_IMAGE_STEREO), bad)
        self.assertEqual(src._stats["jpeg_fail"], 1)
        self.assertEqual(src._stats["bad_payload"], 1)
        self.assertEqual(src._image_slots, {})
        self.assertIn("jpeg失败=1", src.describe())


if __name__ == "__main__":
    unittest.main(verbosity=2)
