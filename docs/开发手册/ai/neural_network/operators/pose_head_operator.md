# pose_head_operator

> 模块文件：include/AI/neural_network/operators/pose_head_operator.h + src/AI/neural_network/operators/pose_head_operator.cpp
> 职责：YOLOv8-pose 关键点复合头（三尺度特征 → 已解码关键点），CPU 前向/反向与 DX12 常驻前向/反向。
> 相关手册：[../README.md](../README.md)、[composite_operator.md](composite_operator.md)、[conv_bn_silu_operator.md](conv_bn_silu_operator.md)、[../gpu/shaders/pose_decode_shader.md](../gpu/shaders/pose_decode_shader.md)、[../v3/train.md](../v3/train.md)

## 目录

- [1. 契约](#1-契约)
- [2. API](#2-api)
- [3. 前向](#3-前向)
- [4. 反向](#4-反向)
- [5. GPU 路径](#5-gpu-路径)
- [6. 易错点](#6-易错点)
- [7. 测试](#7-测试)

## 1. 契约

| 项 | 口径 |
|---|---|
| 输入 | 三尺度特征图 [N,C,H,W]，通道由 in_channels_list 唯一匹配（不假定入参顺序） |
| 分支 | 每尺度 (branch_depth-1) 层 3x3 Conv-BN-SiLU + 1 层 1x1 Conv 尾；cbs_channels 为 scale-major 展平、每尺度 branch_depth 项、末项 = kpt_channels |
| 输出 | [N,3K,A]，通道序 k0_x,k0_y,k0_vis,...；锚点序 = 尺度升序、行优先（row*w+col） |
| 解码 | decode_folded 必须为 true：x=(2*x_raw+col)*stride、y=(2*y_raw+row)*stride、vis=sigmoid(vis_raw)；输出即 letterbox 像素，下游不得二次解码/二次 sigmoid |
| 结构来源 | 只由 IR params 构造自身，无模型名/类别数特判 |
| 参数 | conv weight/bias、bn gamma/beta 经 CompositeOperator 递归收集（scale-major）；尾层仅 W/b |
| 训练态 vis 反向口径 | setup 可选参数 kpt_vis_grad_logit_space（默认 false）：false 时 vis 梯度乘 v*(1-v)（本算子输出的真实导数）；true 时 vis 通道直通上游梯度（上游已是 logit 空间 p-v，训练 plan 由 apply_task_head_specs 注入，与 loss.kpt_vis_is_probability 成对） |

## 2. API

| 接口 | 说明 |
|---|---|
| setup(OperatorConfig) | 校验 7 键参数自洽并真建每尺度子算子链 |
| forward_multi(inputs) | CPU 三尺度前向 → [N,3K,A]；缓存尺度映射、形状与原始卷积输出供反向 |
| backward_multi(grad_output) | CPU 反向：反解码 → 逐尺度逆序子链 → 各输入梯度（照节点输入序返回） |
| forward_multi_device(inputs) | DX12：逐尺度子链 forward_device + pose_decode 着色器 |
| backward_gpu_multi_tensor(grad_output) | DX12：pose_decode_bwd 拆回各尺度梯度 + 逐尺度逆序 backward_gpu_tensor |
| warm/flush/collect/finish/clear/sync 钩子 | 递归下沉到带参子算子（Prologue/Epilogue/回退缓存同步） |
| supports_gpu() | true（编译期路由仍需注册表 gpu_backends 含 dx12，见 lower.cpp 的 gpu_capable_key） |

## 3. 前向

1. 按通道匹配三尺度并校验 batch 一致、空间非 0。
2. 逐尺度子链前向得到原始卷积输出 [N,3K,H_s,W_s]。
3. 按尺度升序拼接到 [N,3K,A] 后解码（x/y 乘 stride、vis sigmoid）。
4. 写入反向缓存（cached_scale_of_ / cached_input_shapes_ / cached_scale_shapes_ / cached_raw_）。

## 4. 反向

1. 反解码：x/y 梯度乘 2*stride；vis 梯度乘 v*(1-v)（v 由缓存的原始 vis 输出重算 sigmoid）；kpt_vis_grad_logit_space=true 时 vis 通道直通上游梯度（不再乘 v*(1-v)）。
2. 逐尺度逆序子链反向（尾 conv → CBS...），参数梯度由子算子原地累加进 Parameter::grad。
3. 按节点输入序返回各尺度输入梯度。

## 5. GPU 路径

- 前向：子链逐层 forward_device（训练态 ConvBnSiLU 走子链；中间层降级即失败）→ pose_decode 着色器一次完成跨尺度拼接 + 解码；输出存储随输入 dtype（fp32/fp16 packed）。
- 反向：pose_decode_bwd 把已解码输出梯度拆成各尺度原始输出梯度 → 各尺度逆序 backward_gpu_tensor；参数梯度只写 GPU pending，由会话批尾统一读回。
- fp16：读端 unpack、写端半字原子写；解码与累加恒 fp32（路线 A）。着色器 name 经 pick_shader 选择（pose_decode_hlsl/_fp16/_gl）。
- 失败：任一层失败返回 failure，会话按既有通道回退 CPU 并计数（不静默）。
- 回退缓存：GPU 前向成功会清空 cached_raw_；GPU 反向失败回退 CPU 前，sync_cpu_backward_cache_from_gpu 从 cached_raw_gpu_ 下载重建 cached_raw_（含形状缓存）并递归同步子算子缓存，CPU backward_multi 才可用。
- push_constants 14 槽：total/N/kc/A/sp[3]/w[3]/stride[3]/vis_logit_grad。

## 6. 易错点

- cbs_channels 是 scale-major 9 项（每尺度 branch_depth 项），不是 per-scale 各 3 项；末项必须等于 kpt_channels。
- decode_folded 恒 true；若下游再 dfl 解码或再 sigmoid，数值与梯度都会错。
- backward 依赖前向缓存；forward_multi 与 forward_multi_device 都会写入同一组缓存，前向走了别的路径后不可直接 backward。
- 训练态 BN 语义由子算子决定：CPU 反向必须在前向为训练态时调用；eval 态融合前向不填子链缓存。
- GPU 前向 + GPU 反向失败回退 CPU 时必须先 sync（重建 cached_raw_），否则 CPU backward_multi 报前向原始输出缓存缺失。
- kpt_vis_grad_logit_space 必须与 loss.kpt_vis_is_probability 成对：只开一侧会造成 vis 梯度多乘/少乘 v*(1-v)。

## 7. 测试

| 测试 | 覆盖 |
|---|---|
| tests/ai/neural_network/operators/test_pose_head_train.cpp | CPU backward_multi 参数/三尺度输入梯度中心差分对拍（含解码与 BN 训练态）；vis logit 空间直通模式的 logit 读出对拍 |
| tests/ai/neural_network/v3/test_v3_pose_train.cpp | 训练图含 pose_head 复合节点、kpt 任务过 compile_train、kpt 损失梯度与 vis 概率边界、真实数据 e2e、TrainRunner pose plan、DX12 归因、pose_decode CPU↔GPU fp32/fp16 对拍、GPU 反向失败 CPU 回退（回退计数 + CPU 梯度） |
