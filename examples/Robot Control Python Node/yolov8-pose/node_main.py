# -*- coding: utf-8 -*-
"""yolov8-pose 官方 python 节点入口。

职责链：MLFG 组播二进制轨收流（depth/image）加 camera_info 路径 B 订阅缓存内参，
复用 realtime.py 的推理与门控管线（LetterBox 640、七步后处理、三维门控、
window_frames 时序、保护作物跟踪），再按 rtv2.0 协议经路径 A 发布到
/sub/list 的订阅者，cv2 窗口实时显示，异常打印 traceback 后非零退出。
"""

from __future__ import annotations

import json
import os
import queue
import socket
import struct
import sys
import threading
import time
import traceback
import urllib.request
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any
from urllib.parse import unquote

PROJECT_ROOT = Path(__file__).resolve().parent
if str(PROJECT_ROOT) not in sys.path:
    sys.path.insert(0, str(PROJECT_ROOT))

import src._bootstrap as _bootstrap

CONFIG_DIR = _bootstrap.ensure_ultralytics_config_dir()

import cv2
import numpy as np
import torch

import realtime as rt

MCAST_GROUP = "239.255.42.97"
MCAST_PORT = 14550
# 组播入组/出口接口：强制回环，与 C++ 侧 IP_MULTICAST_IF 同口径。
# 不显式指定时由内核按默认路由选接口，本机多网卡下可能落到物理网卡进入局域网。
MCAST_IFACE = os.environ.get("ROBOT_CONTROL_MCAST_IFACE", "127.0.0.1")
TOPIC_DEPTH = "robot_control/depth"
TOPIC_IMAGE = "robot_control/image_realsense"
TOPIC_CAM_INFO = "robot_control/camera_info"
TOPIC_TRACKS = "robot_control/rtv2_tracks"

MLFG_MAGIC = 0x4D4C4647
MLFG_FMT = ">IBBIIHHIIIH"
MLFG_HDR_SIZE = struct.calcsize(MLFG_FMT)
MLFG_FRAG_BODY_CAP = 1368
MLFG_MSG_CAP = 16 * 1024 * 1024
REASSEMBLY_TIMEOUT_S = 0.5
REASSEMBLY_MAX_PENDING = 32
STATS_PERIOD_S = 5.0
RCVBUF_TARGET_BYTES = 4 * 1024 * 1024
SWEEP_INTERVAL_S = 0.1

CAM_INFO_PORT = int(os.environ.get("ROBOT_CONTROL_CAM_PORT", "8898"))
MASTER_URL = os.environ.get("ROBOT_CONTROL_MASTER", "http://127.0.0.1:11311").rstrip("/")
NODE_NAME = "yolov8-pose"
TRACKS_REFRESH_S = 2.0
# 单次 /sub/list 查询超时：master 不在本机时也必须快速失败，不得让后台线程长期占住一次查询。
TRACKS_REFRESH_TIMEOUT_S = 0.2
# 退避口径：TRACKS_REFRESH_S 是正常刷新周期；连续失败时在此基础上按 2 的幂拉长重试间隔，
# 指数上限 3（即 8 倍周期），且间隔绝对值不超过 TRACKS_BACKOFF_MAX_S，避免退避无限拉长。
TRACKS_BACKOFF_EXP_CAP = 3
TRACKS_BACKOFF_MAX_S = 16.0
# 发布队列容量：帧循环只入队、发送线程才发 POST，队列必须有界，否则订阅者挂死时
# 内存会随帧数线性增长。64 帧在 15fps 下约 4.3s 的缓冲，足够吸收一次抖动的发送抖动。
PUBLISH_QUEUE_MAX = 64
# 单次 POST 超时：发送已不在帧循环内，可容忍一次慢发送，但也要让挂死的订阅者
# 在有限时间内被放弃，避免发送线程永久占住一帧、队列只进不出。
PUBLISH_POST_TIMEOUT_S = 1.0


def fnv1a32(text: str) -> int:
    """FNV-1a 32 位，与 C++ fragment_codec.cpp 的 topic_hash 同口径（先去前导斜杠）。"""
    h = 2166136261
    for b in text.encode("ascii"):
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


WANT_TOPIC_HASH = {
    fnv1a32(TOPIC_DEPTH),
    fnv1a32(TOPIC_IMAGE),
}


class TopicPublisher:
    """路径 A 发布器：后台线程轮询 master 的 /sub/list，向每个订阅者 POST /msg/话题。

    两条后台线程，帧循环（publish）只做序列化与入队，绝不做任何网络 IO：
    1. tracks-sub-refresh 按节拍刷新订阅者快照（超时 200ms，失败指数退避）；
    2. tracks-pub-send 从有界队列取已序列化的 body，逐订阅者 POST（超时 1.0s）。

    队列有界且丢帧优先：帧循环的实时性高于每帧都送达，队列满时丢最旧帧并计数
    （describe 里的发布丢帧），绝不阻塞等待，因此订阅者挂死也不会拖住帧循环。
    """

    def __init__(self, topic: str, master_url: str, refresh_s: float = TRACKS_REFRESH_S) -> None:
        self._topic = topic
        self._master = master_url
        self._refresh_s = refresh_s
        self._lock = threading.Lock()
        self._subs: list[tuple[str, int]] = []
        self._last_refresh = 0.0
        self._n_pub = 0
        self._n_err = 0
        self._n_idle = 0
        self._n_drop = 0
        self._n_master_fail = 0
        self._fail_streak = 0
        self._master_down_logged = False
        self._stop_ev = threading.Event()
        # 发布队列：复用 MulticastFrameSource 的同一范式（queue.Queue + daemon 线程），
        # 有界容量 PUBLISH_QUEUE_MAX，满了由 publish() 丢最旧帧而不是等待。
        self._pub_q: queue.Queue[bytes] = queue.Queue(maxsize=PUBLISH_QUEUE_MAX)
        self._thread = threading.Thread(
            target=self._refresh_loop, name="tracks-sub-refresh", daemon=True,
        )
        self._send_thread = threading.Thread(
            target=self._send_loop, name="tracks-pub-send", daemon=True,
        )
        self._thread.start()
        self._send_thread.start()

    def _next_interval(self) -> float:
        """按连续失败次数返回下次刷新间隔：成功回落到刷新周期，失败按 2 的幂退避并封顶。"""
        with self._lock:
            fails = self._fail_streak
        if fails <= 0:
            return self._refresh_s
        exp = min(fails, TRACKS_BACKOFF_EXP_CAP)
        return min(self._refresh_s * (2 ** exp), TRACKS_BACKOFF_MAX_S)

    def _refresh_loop(self) -> None:
        """后台刷新节拍：首次立即查询，之后按 _refresh_s 叠加退避的间隔循环。"""
        while not self._stop_ev.is_set():
            self._refresh()
            if self._stop_ev.wait(self._next_interval()):
                return

    def _refresh(self) -> None:
        url = f"{self._master}/sub/list?topic={self._topic}"
        try:
            with urllib.request.urlopen(url, timeout=TRACKS_REFRESH_TIMEOUT_S) as resp:
                subs = json.load(resp)
            found: list[tuple[str, int]] = []
            for item in subs if isinstance(subs, list) else []:
                if isinstance(item, dict) and item.get("host") and item.get("port"):
                    found.append((str(item["host"]), int(item["port"])))
            with self._lock:
                self._subs = found
                self._last_refresh = time.monotonic()
                self._fail_streak = 0
                recovered = self._master_down_logged
                self._master_down_logged = False
            if recovered:
                print("[node] master /sub/list 查询恢复", flush=True)
        except Exception as exc:
            with self._lock:
                self._subs = []
                self._n_master_fail += 1
                self._fail_streak += 1
                self._last_refresh = time.monotonic()
                first_fail = not self._master_down_logged
                self._master_down_logged = True
            if first_fail:
                print(f"[node] master /sub/list 查询失败：{type(exc).__name__}: {exc}",
                      flush=True)

    def stop(self) -> None:
        """置位停机事件并等待两条后台线程收尾，保证进程退出不被在途 IO 拖住。"""
        self._stop_ev.set()
        me = threading.current_thread()
        # 刷新线程最多等一次 200ms 的 /sub/list 查询；发送线程最多等一次 1.0s 的 POST。
        # 两者都用 join 超时兜底：即使对端挂死也不会无限期卡住进程退出。
        for thread, grace in (
            (self._thread, TRACKS_REFRESH_TIMEOUT_S + 0.3),
            (self._send_thread, PUBLISH_POST_TIMEOUT_S + 0.3),
        ):
            if thread.is_alive() and thread is not me:
                thread.join(timeout=grace)

    def publish(self, payload: Any) -> None:
        """把一帧 rtv2.0 载荷入队交给发送线程；本函数只做序列化与入队，绝不发网络 IO。

        只读后台线程维护的订阅者快照，不做任何 master 查询与 POST，故帧循环不会被
        挂死的订阅者拖住。队列有界，满时丢最旧帧并计数，不阻塞等待。

        载荷可变性：payload 是调用方持有的可变对象（dict），入队后调用方可能继续
        修改它。虽然当前唯一的调用点 install_publish_hooks 里传的是 build_tracks_header
        / build_tracks_line 刚构造、此后只被 json.dumps 只读消费的新字典，但该契约
        不属于本类可强制的边界，故这里在入队前就序列化成 bytes，而不是把可变对象
        交给发送线程延迟序列化：既彻底消除别名风险，又让 body 逐字节确定。
        """
        with self._lock:
            subs = list(self._subs)
            if not subs:
                self._n_idle += 1
                return
        body = json.dumps(
            {"topic": self._topic, "type": "json", "payload": payload},
            ensure_ascii=False,
        ).encode("utf-8")
        try:
            self._pub_q.put_nowait(body)
        except queue.Full:
            # 丢帧优先：实时性高于每帧都送达，丢最旧的一帧给最新帧腾位置。
            try:
                self._pub_q.get_nowait()
            except queue.Empty:
                pass
            try:
                self._pub_q.put_nowait(body)
            except queue.Full:
                pass
            with self._lock:
                self._n_drop += 1

    def _send_loop(self) -> None:
        """发送线程：从有界队列取已序列化的 body，按最新订阅者快照逐条 POST。

        body 在 publish() 里已序列化，这里只做网络发送；每次取最新快照，订阅者
        增删由刷新线程负责，二者只通过锁交换数据。

        停机口径：置位 _stop_ev 后立刻退出，不再排空队列。队列里残余的帧直接丢弃
        是刻意的——停机时每一帧都可能要等满一次 POST 超时，排空 64 帧会把进程
        退出拖住数十秒，而停机后这些帧已无人消费。
        """
        while not self._stop_ev.is_set():
            try:
                body = self._pub_q.get(timeout=0.2)
            except queue.Empty:
                continue
            with self._lock:
                subs = list(self._subs)
            for host, port in subs:
                if self._stop_ev.is_set():
                    return
                url = f"http://{host}:{port}/msg/{self._topic}"
                req = urllib.request.Request(
                    url, data=body, method="POST",
                    headers={"Content-Type": "application/json"},
                )
                try:
                    with urllib.request.urlopen(req, timeout=PUBLISH_POST_TIMEOUT_S) as resp:
                        resp.read()
                    with self._lock:
                        self._n_pub += 1
                except Exception:
                    with self._lock:
                        self._n_err += 1

    def describe(self) -> str:
        with self._lock:
            return (
                f"rtv2.0 发布 成功={self._n_pub} 失败={self._n_err} "
                f"无订阅跳过={self._n_idle} master查询失败={self._n_master_fail} "
                f"发布丢帧={self._n_drop}"
            )


def install_publish_hooks(publisher: TopicPublisher) -> None:
    """把发布挂到 realtime 的协议组装函数上，组装口径保持单一来源。"""
    orig_header = rt.build_tracks_header
    orig_line = rt.build_tracks_line

    def header_hook(frame: Any, backend_name: str, weights_label: str) -> Any:
        hdr = orig_header(frame, backend_name, weights_label)
        publisher.publish(hdr)
        return hdr

    def line_hook(*args: Any, **kwargs: Any) -> Any:
        line = orig_line(*args, **kwargs)
        publisher.publish(line)
        return line

    rt.build_tracks_header = header_hook
    rt.build_tracks_line = line_hook


class MulticastFrameSource:
    """组播 MLFG 收流源：按（话题哈希, 消息序号）重组、逐片 CRC32 校验、成帧配对。"""

    def __init__(self) -> None:
        self._stop_ev = threading.Event()
        self._sock: socket.socket | None = None
        self._lock = threading.Lock()
        self._pending: dict[tuple[int, int], dict[str, Any]] = {}
        # 收帧队列有界为 1，下游慢时只保留最新帧，防止旧帧无限积压造成帧延迟随时间累积。
        self._frame_q: queue.Queue[Any] = queue.Queue(maxsize=1)
        self._depth_slot: tuple[int, Any] | None = None
        self._image_slot: tuple[int, Any] | None = None
        self._paired_img_seq: int | None = None
        self._cam_payload: dict[str, Any] | None = None
        self._httpd: ThreadingHTTPServer | None = None
        self._started = False
        self._frames_built = 0
        self._frames_read = 0
        # 因收帧队列满而丢弃的旧帧数，供 describe() 观察。
        self._frames_dropped = 0
        self._first_logged = False
        self._cam_logged = False
        self._reg_logged = False
        self._reg_fail_logged = False
        self._t_start = time.monotonic()
        self._last_stats = time.monotonic()
        self._stats: dict[str, int] = {
            "rx": 0, "ok": 0, "crc_fail": 0, "timeout": 0, "malformed": 0,
            "other_topic": 0, "len_mismatch": 0, "bad_payload": 0, "no_depth": 0,
            "jpeg_ok": 0, "jpeg_fail": 0,
        }

    def __enter__(self) -> "MulticastFrameSource":
        self.start()
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self.stop()

    def start(self) -> None:
        if self._started:
            return
        print(f"[node] 组播收流启动 {MCAST_GROUP}:{MCAST_PORT}"
              f"（MLFG 二进制轨，整消息超时 {int(REASSEMBLY_TIMEOUT_S * 1000)}ms 丢弃）",
              flush=True)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, RCVBUF_TARGET_BYTES)
        rcvbuf_actual = sock.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)
        if rcvbuf_actual < RCVBUF_TARGET_BYTES:
            print(f"[node] 警告 SO_RCVBUF 回读 {rcvbuf_actual}B 低于目标 "
                  f"{RCVBUF_TARGET_BYTES}B，内核可能截断", flush=True)
        else:
            print(f"[node] SO_RCVBUF 目标={RCVBUF_TARGET_BYTES}B 实际={rcvbuf_actual}B"
                  f"（系统取整后达标）", flush=True)
        sock.bind(("", MCAST_PORT))
        # 入组接口显式绑回环（127.0.0.1）：与 C++ 侧 udp_mcast_transport 的
        # IP_MULTICAST_IF / imr_interface 口径一致。取 INADDR_ANY 时内核按默认
        # 路由自选接口，本机同时有以太网与 WLAN 时不保证选回环。ip_mreq 是两个
        # in_addr（各 4 字节），故用 "4s4s" 而非 "4sl"（后者是 4 字节 + native long，
        # 在 64 位平台上长度与结构体不符）。
        mreq = struct.pack("4s4s", socket.inet_aton(MCAST_GROUP),
                           socket.inet_aton(MCAST_IFACE))
        try:
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
        except OSError as e:
            print(f"[node] 加入组播组失败 group={MCAST_GROUP} iface={MCAST_IFACE}: {e}"
                  f"（将收不到 MLFG 载荷，检查回环组播是否被系统策略禁用）", flush=True)
            sock.close()
            raise
        sock.settimeout(0.2)
        self._sock = sock
        threading.Thread(target=self._recv_loop, name="mlfg-recv", daemon=True).start()
        threading.Thread(target=self._cam_thread, name="cam-info", daemon=True).start()
        self._started = True

    def stop(self) -> None:
        self._stop_ev.set()
        if self._sock is not None:
            try:
                self._sock.close()
            except OSError:
                pass
            self._sock = None
        if self._httpd is not None:
            try:
                self._httpd.shutdown()
                self._httpd.server_close()
            except Exception:
                pass
            self._httpd = None

    @property
    def frames_read(self) -> int:
        return self._frames_read

    def read(self, timeout: float | None = None) -> Any:
        """阻塞取下一帧配对结果；停机或超时返回 None。"""
        deadline = None if timeout is None else time.monotonic() + timeout
        while not self._stop_ev.is_set():
            try:
                frame = self._frame_q.get(timeout=0.2)
                self._frames_read += 1
                return frame
            except queue.Empty:
                if deadline is not None and time.monotonic() >= deadline:
                    return None
                continue
        return None

    def describe(self) -> str:
        s = self._stats
        return (
            f"rx={s['rx']} 重组成功={s['ok']} crc错={s['crc_fail']} "
            f"整消息超时={s['timeout']} 畸形={s['malformed']} 他题={s['other_topic']} "
            f"长度不符={s['len_mismatch']} 载荷坏={s['bad_payload']} "
            f"无深度弃像={s['no_depth']} jpeg成功={s['jpeg_ok']} jpeg失败={s['jpeg_fail']} "
            f"建帧={self._frames_built} 读出={self._frames_read}"
            f" 弃旧帧={self._frames_dropped}"
        )

    def _recv_loop(self) -> None:
        last_sweep = time.monotonic()
        while not self._stop_ev.is_set():
            try:
                data, _addr = self._sock.recvfrom(2048)  # type: ignore[union-attr]
            except socket.timeout:
                last_sweep = self._maybe_sweep(last_sweep)
                continue
            except OSError:
                if self._stop_ev.is_set():
                    break
                continue
            self._stats["rx"] += 1
            self._handle_datagram(data)
            last_sweep = self._maybe_sweep(last_sweep)
            self._maybe_stats()

    def _maybe_sweep(self, last_sweep: float) -> float:
        now = time.monotonic()
        if now - last_sweep < SWEEP_INTERVAL_S:
            return last_sweep
        self._sweep()
        return now

    def _handle_datagram(self, data: bytes) -> None:
        if len(data) < MLFG_HDR_SIZE:
            self._stats["malformed"] += 1
            return
        (magic, version, _flags, topic_hash, msg_seq, frag_idx, frag_count,
         payload_len, total_len, crc, _reserved) = struct.unpack(MLFG_FMT, data[:MLFG_HDR_SIZE])
        if magic != MLFG_MAGIC or version != 1:
            self._stats["malformed"] += 1
            return
        if topic_hash not in WANT_TOPIC_HASH:
            self._stats["other_topic"] += 1
            return
        if (frag_count == 0 or frag_idx >= frag_count or payload_len > MLFG_FRAG_BODY_CAP
                or total_len > MLFG_MSG_CAP or len(data) < MLFG_HDR_SIZE + payload_len):
            self._stats["malformed"] += 1
            return
        payload = data[MLFG_HDR_SIZE:MLFG_HDR_SIZE + payload_len]
        if (zlib.crc32(payload) & 0xFFFFFFFF) != crc:
            self._stats["crc_fail"] += 1
            return
        key = (topic_hash, msg_seq)
        now = time.monotonic()
        with self._lock:
            ent = self._pending.get(key)
            if ent is None:
                if len(self._pending) >= REASSEMBLY_MAX_PENDING:
                    oldest = min(self._pending, key=lambda k: self._pending[k]["first"])
                    self._pending.pop(oldest, None)
                ent = {"frag": {}, "first": now, "tlen": total_len, "n": frag_count}
                self._pending[key] = ent
            if frag_idx in ent["frag"]:
                return
            ent["frag"][frag_idx] = payload
            if len(ent["frag"]) != ent["n"]:
                return
            parts = [ent["frag"][i] for i in range(ent["n"])]
            self._pending.pop(key, None)
        blob = b"".join(parts)
        if total_len and len(blob) != total_len:
            self._stats["len_mismatch"] += 1
            return
        self._stats["ok"] += 1
        self._dispatch(topic_hash, blob)

    def _sweep(self) -> None:
        now = time.monotonic()
        with self._lock:
            expired = [k for k, v in self._pending.items()
                       if now - v["first"] >= REASSEMBLY_TIMEOUT_S]
            for k in expired:
                self._pending.pop(k, None)
        if expired:
            self._stats["timeout"] += len(expired)

    def _maybe_stats(self) -> None:
        now = time.monotonic()
        if now - self._last_stats < STATS_PERIOD_S:
            return
        self._last_stats = now
        elapsed = max(now - self._t_start, 1e-6)
        fps = self._frames_built / elapsed
        depth = self._depth_slot
        image = self._image_slot
        dwh = f"{depth[1].shape[1]}x{depth[1].shape[0]}" if depth else "无"
        iwh = f"{image[1].shape[1]}x{image[1].shape[0]}" if image else "无"
        cam = "是" if self._cam_payload else "否"
        print(f"[node] 收流 {self.describe()} 深度={dwh} 图像={iwh} "
              f"内参缓存={cam} 均速={fps:.2f}fps", flush=True)

    def _dispatch(self, topic_hash: int, blob: bytes) -> None:
        if topic_hash == fnv1a32(TOPIC_DEPTH):
            self._on_depth(blob)
        else:
            self._on_image(blob)

    def _on_depth(self, blob: bytes) -> None:
        if len(blob) < 20:
            self._stats["bad_payload"] += 1
            return
        _seq, w, h, _max_range, count = struct.unpack("<IIIfI", blob[:20])
        if w == 0 or h == 0 or count != w * h or len(blob) != 20 + count * 4:
            self._stats["bad_payload"] += 1
            return
        arr = np.frombuffer(blob, dtype="<f4", count=count, offset=20)
        self._depth_slot = (int(_seq), arr.reshape(h, w).copy())
        self._try_pair()

    def _on_image(self, blob: bytes) -> None:
        # payload 头 6 个 u32（24 字节）：seq/w/h/channels/step/codec。
        # width/height/channels/step 恒为解压后的原始图像尺寸，与深度严格逐像素对齐；
        # codec=0 走 raw 原始 BGR，codec=1 走 JPEG 码流（imdecode 还原同尺寸 BGR）。
        if len(blob) < 24:
            self._stats["bad_payload"] += 1
            return
        seq, w, h, channels, step, codec = struct.unpack("<6I", blob[:24])
        if w == 0 or h == 0:
            self._stats["bad_payload"] += 1
            return

        if codec == 1:
            # JPEG 码流：剩余全部字节为 jpeg，按头部原始尺寸解码还原同尺寸 BGR。
            arr = np.frombuffer(blob, dtype=np.uint8, offset=24)
            color = cv2.imdecode(arr, cv2.IMREAD_COLOR)
            if color is None:
                self._stats["jpeg_fail"] += 1
                self._stats["bad_payload"] += 1
                return
            if color.shape[0] != h or color.shape[1] != w:
                # 解码尺寸与头声明不符，防错丢弃
                self._stats["jpeg_fail"] += 1
                self._stats["bad_payload"] += 1
                return
            self._stats["jpeg_ok"] += 1
            self._image_slot = (int(seq), color)
            self._try_pair()
            return

        if codec != 0:
            # 未知 codec：限流打印一次并判坏载荷
            if not getattr(self, "_codec_warned", False):
                self._codec_warned = True
                print(f"[node] [ERR] 未知 image codec={codec}，整帧丢弃（只报一次）", flush=True)
            self._stats["bad_payload"] += 1
            return

        # raw 原始 BGR：偏移 24、按 step*h 校验并逐行还原
        if (channels == 0 or step == 0 or step > w * channels
                or len(blob) < 24 + step * h):
            self._stats["bad_payload"] += 1
            return
        buf = np.frombuffer(blob, dtype=np.uint8, count=step * h, offset=24).reshape(h, step)
        view = buf[:, :w * channels].reshape(h, w, channels)
        if channels == 3:
            color = view.copy()
        elif channels == 1:
            color = cv2.cvtColor(view, cv2.COLOR_GRAY2BGR)
        elif channels == 4:
            color = cv2.cvtColor(view, cv2.COLOR_BGRA2BGR)
        else:
            self._stats["bad_payload"] += 1
            return
        self._image_slot = (int(seq), color)
        self._try_pair()

    def _try_pair(self) -> None:
        image = self._image_slot
        depth = self._depth_slot
        if image is None or depth is None:
            if image is not None and depth is None:
                self._stats["no_depth"] += 1
            return
        img_seq, color = image
        if img_seq == self._paired_img_seq:
            return
        depth_seq, depth_arr = depth
        ih, iw = color.shape[:2]
        cam = self._cam_payload
        fx = fy = cx = cy = None
        if isinstance(cam, dict):
            try:
                cam_w = float(cam["width"])
                cam_h = float(cam["height"])
                sx = iw / cam_w if cam_w > 0 else 1.0
                sy = ih / cam_h if cam_h > 0 else 1.0
                fx = float(cam["fx"]) * sx
                fy = float(cam["fy"]) * sy
                cx = float(cam["cx"]) * sx
                cy = float(cam["cy"]) * sy
            except (KeyError, TypeError, ValueError):
                fx = fy = cx = cy = None
        # 深度权威尺寸来自 depth_msg 载荷的 w/h，按比例换算到彩色像素系
        if depth_arr.shape[0] != ih or depth_arr.shape[1] != iw:
            depth_arr = cv2.resize(depth_arr, (iw, ih), interpolation=cv2.INTER_NEAREST)
        frame = rt.Frame(
            color=color,
            depth=depth_arr,
            depth_fx=fx,
            frame_index=self._frames_built,
            source="multicast",
            timestamp=time.time(),
            depth_fy=fy,
            depth_cx=cx,
            depth_cy=cy,
            depth_scale=1.0,
        )
        self._paired_img_seq = img_seq
        self._frames_built += 1
        if not self._first_logged:
            self._first_logged = True
            inner = "有" if fx is not None else "无"
            print(f"[node] 首帧配对：color={iw}x{ih} depth={depth_arr.shape[1]}x"
                  f"{depth_arr.shape[0]} 内参={inner}", flush=True)
        # 队列容量 1，满时丢掉旧帧塞入最新帧（drop-oldest）；延迟因此有上限，
        # 代价是下游慢时偶发跳帧，符合实时追踪优先语义。
        while True:
            try:
                self._frame_q.get_nowait()
                self._frames_dropped += 1
            except queue.Empty:
                break
        self._frame_q.put_nowait(frame)

    def _set_cam_payload(self, payload: dict[str, Any]) -> None:
        self._cam_payload = payload
        if not self._cam_logged:
            self._cam_logged = True
            print(f"[node] camera_info 缓存：fx={payload.get('fx')} fy={payload.get('fy')} "
                  f"cx={payload.get('cx')} cy={payload.get('cy')} "
                  f"尺寸={payload.get('width')}x{payload.get('height')} "
                  f"depth={payload.get('depth_width')}x{payload.get('depth_height')} "
                  f"stride={payload.get('stride')} unit={payload.get('depth_unit')} "
                  f"max_range={payload.get('max_range')}", flush=True)

    def _cam_thread(self) -> None:
        owner = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args: Any) -> None:
                pass

            def _reply(self, code: int, obj: dict[str, Any]) -> None:
                data = json.dumps(obj).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_POST(self) -> None:  # noqa: N802
                n = int(self.headers.get("Content-Length") or 0)
                raw = self.rfile.read(n) if n else b""
                try:
                    body = json.loads(raw) if raw else None
                except Exception:
                    body = None
                path = unquote(self.path)
                if path.startswith("/msg/") and isinstance(body, dict):
                    if path[len("/msg/"):] != TOPIC_CAM_INFO:
                        self._reply(404, {"ok": False})
                        return
                    payload = body.get("payload")
                    if isinstance(payload, str):
                        try:
                            payload = json.loads(payload)
                        except Exception:
                            payload = None
                    if isinstance(payload, dict):
                        owner._set_cam_payload(payload)
                        self._reply(200, {"ok": True})
                        return
                self._reply(404, {"ok": False})

        try:
            self._httpd = ThreadingHTTPServer(("0.0.0.0", CAM_INFO_PORT), Handler)
            threading.Thread(
                target=self._httpd.serve_forever, kwargs={"poll_interval": 0.5},
                daemon=True,
            ).start()
            print(f"[node] camera_info 路径 B：HTTP 0.0.0.0:{CAM_INFO_PORT} 就绪", flush=True)
        except OSError as exc:
            print(f"[node] camera_info HTTP 启动失败：{exc}"
                  f"（拿不到内参，帧级三维门控整体回退 2D）", flush=True)
            return

        url = f"{MASTER_URL}/sub/register"
        while not self._stop_ev.is_set():
            data = json.dumps({
                "topic": TOPIC_CAM_INFO,
                "node": NODE_NAME,
                "host": "127.0.0.1",
                "port": CAM_INFO_PORT,
            }).encode("utf-8")
            req = urllib.request.Request(
                url, data=data, method="POST",
                headers={"Content-Type": "application/json"},
            )
            try:
                with urllib.request.urlopen(req, timeout=2.0):
                    pass
                if not self._reg_logged:
                    self._reg_logged = True
                    print(f"[node] camera_info 已注册 {MASTER_URL}/sub/register"
                          f"（5s 心跳，TTL 15s）", flush=True)
            except Exception as exc:
                if not self._reg_fail_logged or int(time.monotonic()) % 60 < 6:
                    self._reg_fail_logged = True
                    print(f"[node] camera_info 注册失败：{type(exc).__name__}: {exc}",
                          flush=True)
            self._stop_ev.wait(5.0)


def main() -> int:
    t_start = time.monotonic()
    print("[node] yolov8-pose python 节点启动（依赖安装由 rocore 在入口前完成）",
          flush=True)
    backend_kind = os.environ.get("YOLOV8_POSE_BACKEND", "torch").strip().lower()
    cfg, params = rt.load_safety_params(imgsz=640)
    imgsz = rt._load_export_imgsz()
    if backend_kind == "onnx":
        backend = rt.load_onnx_backend(rt.DEFAULT_ONNX)
        weights_label = "onnx:runs/2026-11-90/export/best.onnx"
    else:
        backend = rt.load_torch_backend(rt.DEFAULT_WEIGHTS, imgsz)
        weights_label = "torch:runs/2026-11-90/weights/best.pt"
    print(f"[node] 后端={backend.name} imgsz={imgsz} 阈值=safety.yaml（零硬编码）",
          flush=True)

    t0 = time.monotonic()
    backend.run(np.zeros((1, 3, imgsz, imgsz), dtype=np.float32))
    device = "CUDA" if torch.cuda.is_available() else "CPU"
    print(f"[node] 首帧预热完成 {time.monotonic() - t0:.2f}s（{device}）", flush=True)

    publisher = TopicPublisher(TOPIC_TRACKS, MASTER_URL)
    install_publish_hooks(publisher)
    source = MulticastFrameSource()
    try:
        code = rt.run_frame_loop(
            source=source,
            backend=backend,
            cfg=cfg,
            params=params,
            imgsz=imgsz,
            weights_label=weights_label,
            seq_len=rt.REALTIME_SEQUENCE_LENGTH,
            track_ttl=rt.DEFAULT_TRACK_TTL,
            tracks_out=PROJECT_ROOT / "realtime_tracks.jsonl",
            record_out=None,
            display=True,
        )
    finally:
        source.stop()
        publisher.stop()
        print(f"[node] 收流汇总：{source.describe()}", flush=True)
        print(f"[node] {publisher.describe()}", flush=True)
        print(f"[node] 运行时长 {time.monotonic() - t_start:.1f}s", flush=True)
    return code


if __name__ == "__main__":
    try:
        exit_code = main()
    except KeyboardInterrupt:
        print("[node] 用户中断", flush=True)
        exit_code = 130
    except BaseException:
        traceback.print_exc()
        exit_code = 1
    sys.exit(exit_code)
