# Ultralytics 模型转载到本库

面向：把 **Ultralytics 导出的 YOLOv8 系 ONNX**（`producer=pytorch`、`model.N.*` 命名）转成 My_lib `neural_network` 可加载、可在 `yolov8_demo` 推理的产物。

**本库架构是唯一目标形态**。Ultralytics 只是权重来源；库内 `YOLOV8N_JSON`、算子语义、连接约定均以本库为准。官方权重与本库拓扑不一致处，须在转化配置里**显式对齐到本库一侧**，不能反过来改库去迁就权重。

> **两条路径**：① **库内直读**（推荐，2026-11-01 起）——`versioning/onnx/ultralytics_recognizer` 直接读官方 `.onnx`，
> 自动完成本节的手工约定并产出 `NetworkConfig` + 权重，见 [§10](#10-库内直读t3-识别器)；
> ② **离线脚本**——本文档 §2–§9 描述的 `convert_yolov8n.py` 流程（保留，可作对照与一次性转换）。

参考实现：离线脚本 `convert_yolov8n.py`（2026-10-19，COCO 80 类 yolov8n 真机验收；**已不在源树**，
仅历史构建产物 `build/bin/**/yolov8_demo/res/models/yolov8n-office/` 里留存副本）。模型资产在
`examples/yolov8_demo/res/models/yolov8n-office{,-old}/`（`-office/` 为官方模型直出、`-old/` 为
转换后配对产物），该目录不进库。
库内直读参考实现：`src/AI/neural_network/versioning/onnx/ultralytics_recognizer.cpp`（见 [versioning/onnx/onnx_recognizer.md](./versioning/onnx/onnx_recognizer.md)）。

---

## 1. 为何官方 ONNX 不能直接 `load_into`

| 维度 | Ultralytics 导出 | 本库 |
|------|------------------|------|
| 节点 | 标准算子图（Conv/Mul/Split…），~262 节 | 一算子一节点，`domain=mylib` |
| 命名 | `model.22.cv3.0.2.bias` | `op_i_param_p` |
| 结构来源 | ONNX 图本身 | `*_config.json` 的 NetworkConfig → DAGBuilder |
| BN | 导出时已融进 Conv | 独立 `batch_norm` 或复合算子内嵌 BN |
| 后处理 | 仓库外 | `post_processor` + DetectHead 自带 DFL 解码 |

`CheckpointIO::load_onnx_into` 要求：节点数 = 算子数、`op_type` 一致、initializer 名为 `op_i_param_p` 且元素数与 Parameter 一致。官方文件不满足，必须 **NetworkConfig + 权重重排**。

---

## 2. 目录与文件

```
res/models/<model_name>/
  <model_name>.onnx            # 或 <model_name>_best.onnx（resolve: _best > 无后缀 > _final）
  <model_name>_config.json     # NetworkConfig；缺失时可回退 ONNX 内嵌 mylib_config
  class_name.txt               # 每行一类，顺序 = class id（官方转载为纯类名；T3 起本库训练产物可为扩展条目格式）
```

`ModelManager::load_class_names` 只认 **`class_name.txt`**。官方 `classes.txt` 须改名。T3 起本库训练写出的 class_name.txt 可能是扩展条目格式（`#mylib-class-entries v1` 头行 + `#kpt_shape` 元数据 + `protected`/`slot` 属性，见 [models/class_entries.md](./models/class_entries.md)）；类别数不要直接数文件行数，用 `load_class_names` 返回的类名数或 `load_class_entries` 的条目数。

---

## 3. 权重 → 本库算子

### 3.1 Conv

- 源：`[O, I, kH, kW]` row-major  
- 库：`weight` 为 `[O, I*kH*kW]`，im2col 行序 `(c*kH + kh)*kH… (c*kH + kh)*kW + kw`  
- **动作**：四维直接 ravel，不改通道/空间顺序；bias → `[O]`

### 3.2 BN：恒等层（因源已 fold）

官方导出无独立 BN 节点，卷积权重已含 BN。本库凡该有 BN 处一律写恒等，使  
`BN(Conv_folded(x)) = Conv_folded(x)`：

| 项 | 值 |
|----|-----|
| γ | `sqrt(1+ε)`，`ε=1e-5`（库 `batch_norm` 缺省） |
| β | `0` |
| running_mean | `0` |
| running_var | `1` |

`γ=1` 会引入 `1/√(1+ε)` 系统缩放，应用 `√(1+ε)` 做位级恒等。

嵌套 BN（C2f/SPPF/Detect 内）的 running 不进 ONNX（仅顶层 BN 写 `op_i_running_mean/_var`）；加载后 μ=0/σ²=1，γ/β 作 Parameter 回读，同一公式仍恒等。

### 3.3 复合算子参数序（与本库 `parameters()` 一致）

**C2f**（`hidden = out/2`，`shortcut` 由 config 决定残差）：

```
cv1.w/b, cv1_bn.γ/β,
for j in 0..n-1:
  m[j].cv1.w/b, m[j].bn1.γ/β, m[j].cv2.w/b, m[j].bn2.γ/β,
cv2.w/b, cv2_bn.γ/β
```

共 `8+8n` 张量。源命名：`model.{i}.cv1.*` / `model.{i}.m.{j}.*` / `model.{i}.cv2.*`。

**SPPF**（k=5，mid=in/2）：

```
cv1.w/b, cv1_bn.γ/β, cv2.w/b, cv2_bn.γ/β
```

源：`model.9.cv1/cv2`。

**DetectHead `branch_depth=3`**（每尺度：先 cls 后 reg）：

```
cls: cbs1(w,b,γ,β) + cbs2(w,b,γ,β) + tail(w,b)   ← 源 cv3.{s}.0/1/2
reg: rbs1(w,b,γ,β) + rbs2(w,b,γ,β) + tail(w,b)   ← 源 cv2.{s}.0/1/2
```

每尺度 20 张量。源命名：`cv2`=box/reg，`cv3`=cls；末层 `*.2.weight` 无 `.conv` 段（无 BN）。

### 3.4 Detect 分支中间通道

Ultralytics 导出权重里，三尺度共用同一中间宽（由 `ch[0]` 与 `nc` 决定），首层 `in_channels` 随尺度变。写入 config 时须**显式**给 `reg_branch_channels` / `cls_branch_channels`（三尺度同值），与权重 shape 对齐，例如 yolov8n + nc=80：

```
reg_branch_channels = [64, 64, 64]
cls_branch_channels = [80, 80, 80]
```

按本库「逐尺度 in_ch」缺省公式会得到不同宽度，与源权重不符。

### 3.5 DFL

`model.22.dfl.conv.weight` **不写入**。本库 `dfl_decode` 自带解码，与 `post_processor` 的「格数×stride」自洽。

### 3.6 结构参数

- 全部 stem 卷积 **`stride=2`**（误为 1 时特征图停在输入分辨率，单缓冲可至 ~400MB → OOM）。
- `operator_fusion` 与扁平 `conv2d+batch_norm+silu` 配置一致（转化路径用 `false`）。
- `shortcut`：与源 C2f 一致（backbone 通常 true，neck 通常 false）。

---

## 4. 连接：以本库 `get_dependencies` 约定为准

- 全部 `input_index` 写 **`-1`**。  
  `DAGBuilder::get_dependencies`：`-1` 排最后且 stable_sort ⇒ **实际输入序 = connections 列表出现序**。若给 skip 写正数，会排到主路之前，concat 通道序错乱，Detect 无输出。
- multi-input（concat / detect）各入边顺序必须与本库算子消费顺序、与源权重所在分支一致。

### 4.1 官方 bottom-up skip → 本库算子名

Ultralytics head 在 bottom-up 两处 concat 的第二入，与本库 `YOLOV8N_JSON` / 部分自训 config 的接法**可以不同**（本库是独立拓扑，注释仅为跑通做的部分对齐）。  
转载**官方预训练权重**时，若按本库默认 skip 源组装，权重与特征源不匹配，典型现象是：框大致准、分类分偏低、大目标易漏。

官方预训练权重对应的 skip 源（映射到本库算子名）：

| 本库 concat | 第二入（官方预训练语义） | 本库常见默认接法 |
|-------------|--------------------------|------------------|
| concat_3（P4 汇合） | top-down P4 = `c2f_5` | 部分配置为 backbone `c2f_3` |
| concat_4（P5 汇合） | SPPF = `sppf` | 部分配置为 backbone `c2f_4` |

通道数常为同维（128/256），接错**不会 shape 报错**，只表现为精度/置信度异常。  
**装载官方权重的 config 必须按左列接线**；本库自训模型按本库拓扑从零训练，与官方权重不可混用。

---

## 5. 预处理与后处理

| 项 | 约定 |
|----|------|
| letterbox | BGR→RGB、`/255`、灰底 `114/255`、等比缩放居中（`data/letterbox.cpp`） |
| 输入 | NCHW，画布边长与训练 `img_size` / demo `k_input_size` 一致（常 640） |
| conf / NMS | demo 缺省 0.25 / 0.45 |
| block_order | 库 Detect 与 PostProcessConfig 同缺省即可自洽 |
| 类别数 | `detect_head.num_classes` = `class_name.txt` 行数 |

---

## 6. 转化检查清单

1. config：stem stride=2；input_index 全 -1；官方权重 bottom-up skip 按 §4.1。  
2. shape：非 detect 参数与库内同结构参考一致；detect 按 nc 与 §3.4 显式通道表。  
3. 数值：抽样若干 `model.*` 与 `op_*_param_*` 逐位相等。  
4. BN：γ=`sqrt(1+1e-5)`，running 0/1。  
5. DFL 源张量未写入。  
6. `class_name.txt` 行数 = nc。  
7. 真机：出框、置信度正常、近距离大目标不漏。

---

## 7. 外部模型的配置约定

转化（或引入）外部官方模型时，config 的 `loss` 段有一组与库内预设不同的既成约定，**属外部约定不是缺陷**，排障时不要按预设口径误判：

| 项 | 约定 | 含义 |
|----|------|------|
| `loss.params` | 通常为空 `{}`（如 `examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json`） | `assigner_type` 与全部分配器键都落库默认；`behavior_rev` 因此缺省 = **"V1"**（转化时刻的库默认语义，见 [training/cqglw_taa_assigner.md](./training/cqglw_taa_assigner.md) §5.9） |
| `operator_fusion` | 例：`false`（预设不写、默认 true） | 外部拓扑保持原样，不做库内融合折叠 |
| `num_classes` / `dataset` | 例：`80` / 空 | 跟随外部模型自身口径，非预设的 `auto` |

**behavior_rev 与外部模型的关系**：

- **纯推理不受影响**：推理路径不构造 loss（`LossRegistry::create` 只有 `dag_trainer.cpp` / `trainer.cpp` 两个训练侧调用点，`src/AI/neural_network/inference/` 零命中），分配器根本不实例化 ⇒ 升级库不会改变纯推理结果。
- **续训/微调会受影响**：续训走训练路径构造 loss，空 `loss.params` 意味着全部键落**当下**库默认。`behavior_rev` 缺省 V1 把这个"当下"钉成"转化时刻的默认语义"，升级库不会让续训行为静默漂移。
- **复现某次历史续训**：在该模型 config 的 `loss.params` 里显式补 `"behavior_rev": "V1"`（或对应历史 rev），即可把"没说的地方用哪套默认"固定下来随模型走（config 会随 `*_config.json` 与 ONNX metadata `mylib_config` 两种落盘产物携带该键）。

---

## 8. 转化侧已踩坑（供复现排障）

| # | 症状 | 原因 | 处理 |
|---|------|------|------|
| 1 | DX12 `E_OUTOFMEMORY`，acquire 419430400B（=1×256×640×640×4） | 转化 config 里 stem stride 写成 1 | 全部 stride=2 |
| 2 | 能跑但不出框 | skip 的 `input_index` 写成正数，输入序被重排 | 全 -1，靠出现序 |
| 3 | 出框准但 conf≈0.26、大目标漏 | 按本库默认 skip 装了官方 bottom-up 权重 | 按 §4.1 改接 `c2f_5` / `sppf` |

---

## 9. 源码索引

| 主题 | 位置 |
|------|------|
| ONNX 读写 | `src/parser/onnx_parser.cpp` / `onnx_writer.cpp`（TensorProto：dims=1, data_type=2, name=8, raw=9） |
| load 契约 | `src/AI/neural_network/versioning/checkpoint_io.cpp` |
| 连接排序 | `src/AI/neural_network/runtime/dag_builder.cpp` `get_dependencies` |
| C2f / SPPF / Detect | `src/AI/neural_network/operators/{c2f,sppf,detect_head}_operator.cpp` |
| BN ε | `src/AI/neural_network/operators/batch_norm_operator.cpp` |
| 本库 YOLO 预设 | `include/AI/neural_network/config/yolov8_presets.h` |
| demo 加载 | `examples/yolov8_demo/run_yolov8.cpp` |
| 参考脚本 | 已不在源树，仅历史构建产物 `build/bin/**/yolov8_demo/res/models/yolov8n-office` 目录下留存副本 |
| **库内直读（识别器）** | `src/AI/neural_network/versioning/onnx/ultralytics_recognizer.cpp`；手册 [versioning/onnx/onnx_recognizer.md](./versioning/onnx/onnx_recognizer.md) |
| 映射表 / 恒等 BN / 卷积重排 / DFL 锚点 | `src/AI/neural_network/versioning/onnx/graph_ir.cpp`；手册 [versioning/onnx/onnx_export.md](./versioning/onnx/onnx_export.md) |

---

## 10. 库内直读（T3 识别器）

2026-11-01 起，**同样的产物可以不再经过 Python 脚本**：`versioning/onnx/ultralytics_recognizer`
直接读官方 `.onnx`，识别标准子图并还原成内部融合 DAG（`c2f`/`sppf`/`detect_head`/
`conv2d`+`batch_norm`+`silu`/`concat`/`upsample`），自动处理本手册 §3–§4 的全部手工约定。

```cpp
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"

using namespace AI::neural_network;                 // 命名空间：AI::neural_network::versioning::onnx

ensure_built_in_registered();                       // 建图前置
versioning::onnx::recognizer_report report;
auto rec = versioning::onnx::load_ultralytics_onnx("yolov8n.onnx", &report);
if (!rec.ok()) { /* report.unrecognized 逐节点给出 name/op_type/reason */ }

versioning::onnx::save_recognized_onnx(rec.value(), "yolov8n_mylib.onnx");
inference::InferenceEngine engine;
engine.build_dag(rec.value().config);               // 融合前结构：与脚本产物同构
engine.set_training(false);
engine.load("yolov8n_mylib.onnx");
```

### 10.1 自动完成的手工约定（与 §3/§4 逐条对应）

| 本手册章节 | 手工约定 | 识别器怎么自动做 |
|-----------|----------|------------------|
| §3.1 Conv | `[O,I,K,K]` → `[O, I*K*K]` | `graph_ir::conv_weight_from_onnx()`，同一套下标映射（与导出侧互逆） |
| §3.2 BN 恒等 | γ=√(1+ε)、β=0、μ=0、σ²=1 | 官方图里没有 BN 节点 ⇒ 识别时补一组恒等 BN（`detect.identity_bn_synthesized=true`）；若图里确有恒等 BN 走同一组参数、非恒等则如实搬运 |
| §3.3 复合算子参数序 | 递归序 | 直接产出与 `parameters()` 同序的权重；`apply_recognized_weights` 逐参数校验元数 |
| §3.4 分支中间通道 | 手工写 `cls/reg_branch_channels` | 由权重形状逐尺度反推 |
| §3.5 DFL 丢弃 | 不写 `model.22.dfl.conv.weight` | DFL 表达（Reshape/Transpose/Softmax/Conv(anchor)/Reshape）识别后丢弃，只留 raw 语义 |
| §3.6 结构参数 | stride=2 等 | 从 `strides/pads/kernel_shape` 属性取；非法组合直接报错 |
| §4 连接 | 全 `input_index=-1`，靠出现序 | 由**图边**还原跳连，`connections` 全 `-1`，顺序 = 图里的入边序 |
| §4.1 bottom-up skip | 手工接 `c2f_5`/`sppf` | 完全由图结构还原（不按名字、不抄参考拓扑） |

### 10.2 与离线脚本产物的对拍（实测）

同一个 `yolov8n.onnx`，两臂同输入（320×320）对拍（`test_ultralytics_recognizer`
的 `recognize_real_yolov8n_and_detect`，2026-11-01 Release）：

| 指标 | 结果 |
|------|------|
| 识别出的内部算子 | 37 个（`conv2d×7, batch_norm×7, silu×7, c2f×8, sppf×1, concat×4, upsample×2, detect_head×1`） |
| 丢弃的官方解码段 | 15 节点（DFL 之后的 dist2bbox×stride） |
| raw 输出 | 各 302,400 元素，**最大差 0** |
| 检测框 | 各 1 个，类别/坐标/分数**差 0**（最高分 0.123716） |

> 结论：库内直读与离线脚本产物**数值等价**（不是"看起来差不多"）。

### 10.3 何时仍需脚本

- 需要 `class_name.txt`（每行一类，`ModelManager::load_class_names` 只认它）与
  `<name>_config.json` 的部署目录清单——这两样属部署产物，不在识别器职责内；
- 需要把官方权重"固化"成一份可入库的库内产物（本仓 `res/` 不入库）；
- 做人工对照/排障时，脚本的显式映射表比识别器的结构还原更直观。

### 10.4 支持面提醒

识别器**只保证 yolov8 检测系列**（三尺度 8/16/32、C2f、SPPF、nearest×2）。yolov8-seg/pose、
其他 backbone、四尺度（P2）头、动态 batch、多输入/多输出图一律**确定性报错 + 未识别节点清单**，
不静默降级。完整规则、错误码与限制见 [versioning/onnx/onnx_recognizer.md](./versioning/onnx/onnx_recognizer.md)。
