# pose_decode_shader

> 模块文件：include/AI/neural_network/gpu/shaders/pose_decode_shader.h
> 职责：pose_head 解码折叠前向与反解码反向计算着色器（GLSL + HLSL，fp32 与 fp16 packed 变体）。
> 相关手册：[fp16_select.md](fp16_select.md)、[detect_assemble_shader.md](detect_assemble_shader.md)、[../../operators/pose_head_operator.md](../../operators/pose_head_operator.md)

## 目录

- [1. 绑定与常量](#1-绑定与常量)
- [2. 前向](#2-前向)
- [3. 反向](#3-反向)
- [4. fp16 packed](#4-fp16-packed)
- [5. 易错点](#5-易错点)

## 1. 绑定与常量

| 着色器 | 绑定 |
|---|---|
| k_pose_decode_* | u0..u2 = 三尺度原始卷积输出（读），u3 = 解码输出（写） |
| k_pose_decode_bwd_* | u0 = 解码输出梯度（读），u1..u3 = 三尺度原始输出（读，vis 导数需要），u4..u6 = 各尺度输出梯度（写） |

push_constants 14 槽：total=N*kc*A、N、kc=3K、A、sp0..sp2、w0..w2、stride0..stride2、vis_logit_grad（1 = vis 反向直通 logit 空间梯度，与 loss.kpt_vis_is_probability 成对）。线程 = total（每输出元素一线程），local_size_x=256。

## 2. 前向

gid → n、c、a；a 落入尺度 s 得 sp、w、stride；dim = c%3：dim0 输出 (2*raw + a%w)*stride，dim1 输出 (2*raw + a/w)*stride，dim2 输出 sigmoid(raw)。与 CPU forward_multi 逐元素同构。

## 3. 反向

dim0/dim1 梯度 = g*2*stride；dim2 梯度：vis_logit_grad=0 时 g*v*(1-v)（v 由原始 vis 输出重算 sigmoid），vis_logit_grad=1 时 g 直通（上游已是 logit 空间 p-v，避免 fp16 饱和失真与除零）。

## 4. fp16 packed

约定同 detect_assemble_shader：uint 字存两 half，读端 unpack（unpackHalf2x16 / f16tof32），写端 atomicAnd/atomicOr 半字写；解码与累加恒 fp32，路线 A 不引入 native half。

## 5. 易错点

- 三尺度 sp/w/stride 必须按尺度对齐；w 只用于 col/row，不是输出宽度。
- 通道序固定 x,y,vis 三元组；不要把 K 与 3 写反。
- 反向默认必须读原始输出重算 sigmoid，不能用已解码 vis 近似；仅 vis_logit_grad=1 的训练路径直通。
