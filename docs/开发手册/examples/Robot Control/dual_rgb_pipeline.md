# 双路 RGB 择一与 JPEG 压缩口径

> 适用范围：examples/Robot Control Python Node/yolov8-pose/dual_rgb.py、examples/Robot Control Python Node/yolov8-pose/node_main.py、examples/Robot Control/stereo_camera_node.cpp、examples/Robot Control/realsense_camera_node.cpp
> 模块文件：examples/Robot Control/src/net/topic_msgs.h（image_msg 与 payload_traits 特化）
> 职责：两路彩色图载荷解析、按话题分槽择一、来源内参匹配、双目左目 JPEG q90 压缩
> 交叉：[STANDARDS.md](../../../../STANDARDS.md)、[README.md](./README.md)、[../message/08_api_fragment_codec.md](../../message/node/fragment_codec.md)、[examples/Robot Control/README.md](../../../../examples/Robot Control/README.md) §5.3/§5.4

## 目录

- [1 话题白名单与载荷头](#1-话题白名单与载荷头)
- [2 双路 RGB 择一与来源内参](#2-双路-rgb-择一与来源内参)
- [3 双目 JPEG q90 压缩口径](#3-双目-jpeg-q90-压缩口径)
- [4 测试清单](#4-测试清单)
- [5 易错点](#5-易错点)

## 1 话题白名单与载荷头

Python 节点 `node_main.py` 的 WANT_TOPIC_HASH 同时收入 depth 与两路 image（由 dual_rgb.py 统一维护）：

| 话题 | 发布方 | topic_hash 来源 | 载荷头 |
|---|---|---|---|
| robot_control/depth | stereo / realsense 相机包 | fnv1a32(TOPIC_DEPTH) | 20 B：seq/w/h/max_range + count×float |
| robot_control/image_realsense | realsense_camera_node | fnv1a32(TOPIC_IMAGE) | 24 B：6 个 u32 + 像素/码流 |
| robot_control/image_stereo | stereo_camera_node | fnv1a32(TOPIC_IMAGE_STEREO) | 24 B：6 个 u32 + 像素/码流 |

image_msg 的 24 字节头依次为 seq、width、height、channels、step、codec；width/height/channels/step 恒为解压后的原始图像尺寸，与深度逐像素对齐：

| codec | data 语义 | 长度校验 |
|---|---|---|
| 0 | 原始 BGR 行主序 | step × height |
| 1 | JPEG q90 码流 | 24 B 头之后剩余全部字节，不按 step × height 校验 |
| 其他 | 未知，拒绝 | 判整帧无效 |

## 2 双路 RGB 择一与来源内参

| 项 | 口径 |
|---|---|
| 分槽 | `_image_slots` 按话题名区分，槽值 `(seq, color, arrived_monotonic)`；仅校验通过的载荷写入 |
| 择一 | `choose_image_source` 在两路有效槽中取到达时刻最新者；两路均无数据时不建帧、不崩溃 |
| 去重 | `_paired_img_seq` 按话题独立维护，避免同一 seq 与深度重复配对 |
| 内参 | camera_info 按 `camera` 字段分槽（realsense / stereo）；`intrinsics_for` 只取所选来源的内参并按所选来源原始尺寸比例换算 |
| 缺失 | 所选来源内参缺失或 camera 字段不可识别时整体返回 None，不跨来源借用；深度仍按所选 RGB 原始尺寸最近邻 resize |
| 统计 | describe() 输出 `图像realsense`、`图像stereo`、`配对realsense`、`配对stereo`、`jpeg成功`、`jpeg失败`、`当前来源` |

## 3 双目 JPEG q90 压缩口径

| 项 | stereo_camera_node（T2B） | realsense_camera_node（T15） |
|---|---|---|
| 发布频率 | 左目 image 默认 5 Hz，depth/cloud 默认 10 Hz（独立） | depth 与 image 同频，默认 27 Hz |
| 原始尺寸 | 1280×720×3，step=3840 | 640×480×3，step=1920 |
| 编码 | cv::imencode(".jpg", left, buf, {IMWRITE_JPEG_QUALITY, 90})，codec=1 | 同口径 |
| 失败回退 | codec=0 保留原始 BGR，限流打一次 [ERR] | 同口径 |
| 指纹 | 编码后对实际发送字节算 fnv1a32，维持 RX 自订阅探针 tx_match | 同口径 |
| TX 日志 | bytes = im.data.size() + 24（6 个 u32 头），打印 codec/frags/hash | 同口径 |
| camera_info | camera="stereo"，stride=8，align=false | camera="realsense"，stride=1，align=true |

## 4 测试清单

| 测试 | 文件 | 覆盖 |
|---|---|---|
| test_robot_image_codec | tests/message/test_robot_image_codec.cpp | image_msg codec=0/1 序列化往返、截断与未知 codec 拒绝（debug::test） |
| test_robot_dual_rgb | tests/message/test_robot_dual_rgb.py | 白名单、codec=0/1 解码、择一新鲜度、来源内参隔离、失败容错（unittest，注册 CTest） |

执行：`ctest --test-dir build -C Debug -R "test_robot_image_codec|test_robot_dual_rgb" --output-on-failure`。

## 5 易错点

- 不要把 stereo 的 1280×720 内参套到 realsense 的 640×480 图上，反之亦然；缺少 camera 字段的 camera_info 一律忽略缓存。
- 指纹必须在 JPEG 编码之后计算，否则 RX 自订阅探针的 tx_match 恒为 false。
- TX 日志的 bytes 口径是 24 字节头加实际发送字节（旧 20 字节为 depth 头口径）。
- 两路 topic_hash 不同，重组键 (topic_hash, msg_seq) 天然隔离；去重序号必须按话题维护，不能共用单个 _paired_img_seq。
