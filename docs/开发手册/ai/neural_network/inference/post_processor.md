# post_processor

> **模块文件**：`include/AI/neural_network/inference/post_processor.h` + `src/AI/neural_network/inference/post_processor.cpp`
> **职责**：推理后处理的抽象接口与注册表，内建 none / classify_softmax_topk / detect_dfl_nms 三种解码器（yolov8_decode 为检测解码器别名），把网络原始输出解码为 InferenceResult。
> **相关手册**：[inference_engine.md](./inference_engine.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

InferenceEngine 负责前向，post_processor 负责把原始张量翻译成业务结果。两者以 `PostProcessConfig` 和 `InferenceResult`（均定义在 [inference_engine.md §3](./inference_engine.md)）为界：引擎产出 raw 张量列表，解码器产出按样本分组的 Detection 列表。

解码器通过 `PostProcessorRegistry` 按名字创建，内建三种实现加一个别名：

| 类型名 | 作用 |
|--------|------|
| none | 原样返回 raw，不解码 |
| classify_softmax_topk | softmax + top-k 分类 |
| detect_dfl_nms | DFL 解码 + sigmoid 分类 + NMS |
| yolov8_decode | detect_dfl_nms 的别名，同一实现类 |

`fill_detect_config` 是配套工具：从 NetworkConfig 和运行时张量里探测检测头元数据，填好 PostProcessConfig 里那批检测专用字段，调用方只需要设置 decoder / 阈值类参数。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/inference/post_processor.h"
```

命名空间：`AI::neural_network::inference`。

| 依赖 | 用途 |
|------|------|
| `inference/inference_engine.h` | PostProcessConfig、InferenceResult、Detection、NetworkConfig |
| `core/tensor.h`、`core/operator.h` | Tensor、OperatorBase |
| `operators/detect_head_operator.h` | DetectHeadOperator::dfl_decode 与 nms（仅 cpp） |
| `mylib/result.hpp` | mylib::result |
| `<mutex>` | 注册表线程安全 |

内建解码器类定义在 cpp 的匿名命名空间里，外部无法直接命名，只能经注册表创建。四个静态中继对象在翻译单元加载时完成自注册。

## 3. 类型定义

### 3.1 TensorGetter

```cpp
using TensorGetter = std::function<bool(const std::string& name, Tensor& out)>;
```

按名称从运行时路由表取张量，成功返回 true 并写入 out。fill_detect_config 用它拿各尺度特征图。

### 3.2 PostProcessor 与工厂

```cpp
class PostProcessor {
public:
    virtual ~PostProcessor() = default;
    virtual mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& config) const = 0;
};

using PostProcessorFactory =
    std::function<std::unique_ptr<PostProcessor>(const PostProcessConfig&)>;
```

decode 是纯虚接口，实现必须 const、必须返回 result。

### 3.3 PostProcessorRegistry

单例注册表，`std::map<std::string, PostProcessorFactory>` 存工厂，mutex 保护。

### 3.4 解码器消费的 PostProcessConfig 字段

结构体完整定义见 [inference_engine.md §3.2](./inference_engine.md)，各解码器实际读取的字段：

| 字段 | 默认值 | 使用者 |
|------|--------|--------|
| decoder | "none" | 引擎选解码器，解码器自身不读 |
| conf_threshold | 0.25 | detect_dfl_nms |
| iou_threshold | 0.45 | detect_dfl_nms（NMS） |
| max_detections | 300 | detect_dfl_nms（截断） |
| top_k | 5 | classify_softmax_topk |
| num_classes / reg_max | 0 / 16 | detect_dfl_nms 必需 |
| feat_h_list / feat_w_list | 空 | detect_dfl_nms 必需 |
| input_h / input_w | 0 | detect_dfl_nms（stride 与归一化） |
| block_order | "cls_first" | detect_dfl_nms（cls/reg 块顺序） |
| batch_size | 1 | detect_dfl_nms（分样本） |

## 4. API 参考

### 4.1 fill_detect_config

```cpp
void fill_detect_config(
    inference::PostProcessConfig& cfg,
    const NetworkConfig& net_config,
    const std::vector<std::shared_ptr<OperatorBase>>& operators,
    const std::vector<std::string>& operator_names,
    TensorGetter get_tensor,
    const std::vector<Tensor>& inputs);
```

无返回值，探测失败的字段保持原值或清空。填充规则见 §5.2。

### 4.2 PostProcessorRegistry

```cpp
static PostProcessorRegistry& instance();
mylib::result<void> register_decoder(const std::string& type,
                                     PostProcessorFactory factory);
mylib::result<std::unique_ptr<PostProcessor>> create(
    const std::string& type,
    const PostProcessConfig& config) const;
std::vector<std::string> registered_types() const;
bool is_registered(const std::string& type) const;
```

| 方法 | 行为 |
|------|------|
| instance | 返回全局单例 |
| register_decoder | 注册工厂；工厂为空或类型名已存在则失败 |
| create | 按类型名建解码器，config 原样传给工厂 |
| registered_types | 已注册类型名列表（map 序，字典序） |
| is_registered | 查询类型名是否已注册 |

| 失败分支 | error_code | message |
|----------|-----------|---------|
| register_decoder 工厂为空 | invalid_argument | "PostProcessorRegistry::register_decoder: 工厂函数不能为空" |
| register_decoder 重名 | already_exists | "PostProcessorRegistry: 解码器已注册: <type>" |
| create 未注册 | not_found | "PostProcessorRegistry: 未知解码器类型: <type>" |
| create 工厂返回空 | internal_error | "PostProcessorRegistry: 工厂函数返回空指针: <type>" |

## 5. 行为详解

### 5.1 错误码对照（decode 出口）

| 解码器 | 失败条件 | error_code | message |
|--------|---------|-----------|---------|
| detect_dfl_nms / yolov8_decode | num_classes <= 0 或 reg_max <= 0 | invalid_argument | "DetectDflNmsDecoder: num_classes 或 reg_max 未配置" |
| detect_dfl_nms / yolov8_decode | feat_h_list 或 feat_w_list 为空 | invalid_argument | "DetectDflNmsDecoder: 特征图尺寸信息未配置" |
| none / classify_softmax_topk | 无失败分支 | 恒 success | |

detect 解码器失败时除了 result 失败，还同步写 `InferenceResult::ok=false` 与 `error` 字段。

### 5.2 fill_detect_config 的探测规则

遍历 operators，`dynamic_cast` 找第一个 DetectHeadOperator，只取它的元数据后 break：

| 填充项 | 来源 |
|--------|------|
| num_classes / reg_max | DetectHeadOperator::num_classes() / reg_max() |
| feat_h_list / feat_w_list | net_config.connections 中 to==head_name 的连接按 input_index 升序（-1 排最后），用 TensorGetter 取 from 张量，仅收 4 维（dim(2)=H、dim(3)=W） |
| input_h / input_w | inputs[0] 的 dim(1)/dim(2)（NCHW）；inputs 空或不足 3 维记 0 |
| batch_size | inputs[0].dim(0)；inputs 空记 1 |
| block_order | 默认取 head 的 type()；若 net_config.operators 里该 head 的 params 有字符串 "block_order" 则覆盖 |

网络里没有检测头时函数什么都不填。特征图拿不到（get_tensor 失败或非 4 维）时该尺度被跳过，列表可能比实际尺度数少。

### 5.3 none 解码器

outputs 原样拷贝 raw，`detections.resize(1)` 后不填任何框，ok=true。⚠️ 批量输入时也只返回 1 个样本槽位，批量场景请用 detect 解码器或自己组结果。

### 5.4 classify_softmax_topk

只处理 raw[0]：

1. 取 values 全量做数值稳定 softmax（减最大值，double 累加分母）；
2. `k = min(top_k, probs.size())`，索引按概率降序 partial_sort；
3. detections[0] 填 k 个 Detection：l/t/r/b 全 0，class_id 存类别索引，confidence 存概率。

raw 为空或 values 为空时返回空结果（detections 不扩容）且 success。⚠️ top_k 请传正数；负值会让 `indices.begin() + k` 越界。

### 5.5 detect_dfl_nms / yolov8_decode

两个类型名创建的是同一个 DetectDflNmsDecoder。流程：

1. 校验 num_classes、reg_max、特征图尺寸（见 §5.1）；
2. `detections.resize(batch_size)`，每个 raw 张量内按 样本 → 尺度 → anchor 三级循环推进 flat_offset；
3. 每个尺度块大小：`cls_size = num_classes * H * W`，`reg_size = reg_max * 4 * H * W`。block_order="reg_first" 时 reg 块在前，否则 cls 块在前；
4. 分类：每个 anchor 扫全部类别做 sigmoid（logit 先钳到 ±100），只保留最高分的类别，低于 conf_threshold 丢弃；
5. 回归：按 `[channel][H*W]` 布局取 reg_max*4 个通道值，调 `DetectHeadOperator::dfl_decode(dist, reg_max)` 得到格单位 ltrb；
6. 坐标合成：锚点取网格中心 `(col+0.5)*stride`，`stride_h = input_h / H`，输出 `l = (acx - bbox[0]*stride_w) / input_w`，其余同理，得到画布系归一化 ltrb；
7. 每个样本独立做 `DetectHeadOperator::nms(dets, iou_threshold)`，超过 max_detections 截断。

| 细节 | 行为 |
|------|------|
| 多标签 | 训练用 sigmoid 多标签，解码只取每 anchor 最佳一类 |
| flat 长度不足 | 当前尺度块放不下就 break，剩余尺度跳过 |
| 多 raw 张量 | 每个张量独立从 offset 0 解析，检测结果累加进相同样本槽 |
| 空 raw | 直接跳过该张量 |

⚠️ 类别越界时最佳类仍可能是越界 id（评分循环只比较分数不校验 id 范围，id 本身来自循环上界，实际不会越界，但下游用 class_id 索引类别名时要自行核对 num_classes）。

### 5.6 自注册与线程安全

四个中继对象（NoneDecoderRelay、ClassifySoftmaxTopkRelay、DetectDflNmsRelay、Yolov8DecodeRelay）在静态初始化期向单例注册。注册表所有公开方法都持 mutex，注册与创建可以跨线程调用。静态初始化顺序上单例用函数内 static 保证首次使用时构造，中继注册不受初始化顺序影响。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 用注册表创建检测解码器

```cpp
#include "AI/neural_network/inference/post_processor.h"

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

InferenceResult decode_raw(const std::vector<Tensor>& raw,
                           const PostProcessConfig& cfg) {
    InferenceResult fallback;
    fallback.ok = false;

    if (!PostProcessorRegistry::instance().is_registered("yolov8_decode")) {
        return fallback;
    }
    auto dec = PostProcessorRegistry::instance().create("yolov8_decode", cfg);
    if (!dec.ok()) return fallback;

    auto res = dec.value()->decode(raw, cfg);
    return res.ok() ? std::move(res.value()) : fallback;
}
```

### 6.2 手动填检测元数据后解码

```cpp
#include "AI/neural_network/inference/post_processor.h"

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

void run_detect(const std::vector<Tensor>& raw,
                const std::vector<Tensor>& inputs) {
    PostProcessConfig cfg;
    cfg.decoder = "detect_dfl_nms";
    cfg.conf_threshold = 0.25f;
    cfg.iou_threshold = 0.45f;
    cfg.max_detections = 300;
    // 手动设置（等价于 fill_detect_config 的输出）
    cfg.num_classes = 80;
    cfg.reg_max = 16;
    cfg.feat_h_list = {80, 40, 20};
    cfg.feat_w_list = {80, 40, 20};
    cfg.input_h = 640;
    cfg.input_w = 640;

    auto dec = PostProcessorRegistry::instance().create(cfg.decoder, cfg);
    if (!dec.ok()) return;
    auto res = dec.value()->decode(raw, cfg);
    if (!res.ok()) return;
    // res.value().detections[n] 是第 n 张图的画布系归一化 ltrb 框
}
```

## 7. 常见问题

**Q：yolov8_decode 和 detect_dfl_nms 有什么区别？**
A：没有区别，两个类型名创建同一个 DetectDflNmsDecoder。yolov8_decode 是面向 YOLOv8 语义的新名字，保留旧名兼容既有调用（dag_trainer 的推理可视化走 yolov8_decode）。

**Q：Detection 的坐标是什么口径？**
A：画布系归一化 ltrb（0~1），与训练侧 GT、letterbox 后的输入图像同坐标系。还原原图坐标要走 letterbox 逆映射。

**Q：为什么解码只保留一个类别？**
A：训练用 sigmoid 多标签，推理时每个 anchor 取最高分的类做单标签输出，配合 NMS 压掉重叠框。需要多标签输出的场景要自定义解码器。

**Q：怎么加自己的解码器？**
A：继承 PostProcessor 实现 decode，然后 `PostProcessorRegistry::instance().register_decoder("my_type", factory)`。重名注册会失败，先用 is_registered 查询或允许失败。

**Q：fill_detect_config 不是必须的吗？**
A：不是。它只是从网络配置和运行时张量里替你探测 num_classes、reg_max、特征图尺寸这些元数据。元数据来源明确时手动填 PostProcessConfig 效果一样。

**Q：注册表线程安全吗？**
A：是。register_decoder、create、registered_types、is_registered 全部持锁。解码器实例本身的 const decode 也允许多线程并发调用（内建实现不写成员状态）。
