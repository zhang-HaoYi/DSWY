// graph_ir.h - 标准算子图中间表示（IR）+ 内部算子 ⇄ 标准 ONNX 算子映射表
//
// 职责（T2）：
// - **中间图表示**：节点 / 边（由节点输入必然推出）/ 张量初始值 / 属性 / value_info，
//   全部与 `parser::onnx` 的 protobuf 结构解耦（不写 inline 数据，只持名字与 float 值），
//   便于「先建整图再校验再落盘」；
// - **内部算子 ⇄ 标准算子映射表**（`op_expand_table()`）：登记每个内部算子类型
//   （`OperatorBase::type()`）展开成哪些标准 ONNX 算子、展开形态、是否需要 config 上下文、
//   T3 是否计划反向识别；
// - **展开序列**（`expand_sequence()`）：给定内部算子与结构参数，产出该算子展开后的
//   **标准算子名有序序列**（拓扑序）。导出侧（T2）按它写节点，识别侧（T3）按它匹配节点
//   ——**两侧共用同一份规则，不得各写一套**（`test_onnx_standard_export` 的
//   `expand_sequence_matches_emitted_nodes` 用例逐算子比对「导出实际产出的节点序列」
//   与「本函数返回值」，漂移即红）；
// - **共享常量与换算**：BN 恒等化常量（γ=√(1+ε)、β=0、μ=0、σ²=1）、卷积权重的
//   库内布局 ⇄ 标准 OIHW 布局重排、DFL 锚点（arange 0..reg_max-1）、允许的标准算子集合。
//
// 设计约束（勿破）：
// - **零第三方依赖、不引入 onnxruntime**（方案 C6）：本模块只用 `parser::onnx` 的
//   数据结构与 `mylib::result`，标准图验收靠自家 parser 读回；
// - **不改任何算子/推理数值行为**（方案 C1）：本模块只读算子公开访问器 / `Parameter`
//   数据 / 子算子结构，不调用 `forward/backward`、不写算子成员；
// - **不许静默丢弃**：未登记类型 → `expand_form::unsupported` + 确定性错误
//   （消息含类型名与登记入口），绝不写出一张"少了一半算子"的标准图；
// - 只在**导出侧**生成标准图，融合图（库内自用）由 `checkpoint_io.cpp` 另行写出，
//   两形态互不改写。
//
// 与 T1 的关系：属性的**取值与语义**沿用 `onnx_selfdesc.h` 的属性映射表
// （`collect_attributes` 逐节点产出 attribute），本模块负责把这些属性承载到标准子图的
// 标准节点上（例如 Conv 的 `kernel_shape/strides/pads/dilations/group`）。
//
// 与 T3 的关系：`ultralytics_recognizer`（T3）反向识别时，用本文件的
// `expand_sequence()` / `op_expand_table()` / `bn_identity_*` / `conv_weight_from_onnx()` /
// `dfl_anchor()` / `std_attr` / 结构形状常量做「标准子图 → 内部算子」的还原，禁止在识别器里
// 另写一套展开规则；识别侧每次还原后还要经 `verify_sequence()` 与映射表逐项自证。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "mylib/result.hpp"
#include "parser/onnx/onnx_proto.h"
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"

namespace AI::neural_network::versioning::onnx {

// ==============================================================================
// 形态标识与 metadata 键
// ==============================================================================

// 标准算子图形态（写入 metadata `mylib_graph_form`；融合图为 onnx_selfdesc::kGraphFormFused）
inline constexpr const char* kGraphFormStandard = "standard";

// 融合图侧交叉引用键：值为标准形态产物文件名（T2 双形态并存的唯一凭证）
inline constexpr const char* kStdFormMetadataKey = "mylib_standard_form";

// 标准展开规则版本：任一「内部算子 → 标准算子序列」变化都必须递增（随 metadata 落盘）
inline constexpr int kStdExportSchemaVersion = 1;

// ==============================================================================
// 命名规范（导出写、测试定位、人工阅读共用；T3 **不**依赖名字，只依赖结构与映射表）
// ==============================================================================

// 张量/初始值命名：`<scope>.<role>` 或 `<scope>.<role><index>`
// scope 用点分层级（例：`c2f_1.cv1`、`detect.s0.cls`），role 取下列常量。
namespace std_naming {

inline constexpr const char* kWeight = "w";     // 卷积权重
inline constexpr const char* kBias = "b";       // 卷积偏置
inline constexpr const char* kScale = "scale";  // BN γ
inline constexpr const char* kShift = "beta";   // BN β
inline constexpr const char* kMean = "mean";    // BN running_mean
inline constexpr const char* kVar = "var";      // BN running_var
inline constexpr const char* kOut = "out";      // 节点输出张量
inline constexpr const char* kAct = "act";      // SiLU 的 Sigmoid 中间量
inline constexpr const char* kScaleIn = "scales";  // Resize 的 scales 初始值

// 拼名字：index == kNoIndex 时省略序号后缀
inline constexpr size_t kNoIndex = static_cast<size_t>(-1);
std::string tensor(const std::string& scope, const char* role, size_t index = kNoIndex);

} // namespace std_naming

// ==============================================================================
// 标准算子图中间表示
// ==============================================================================

// 标准图节点（一个标准 ONNX 算子）
struct std_node {
    std::string op_type;                  // 标准算子名（"Conv"/"BatchNormalization"/…）
    std::string name;                     // 节点名（可空；导出侧写成 "<scope>.<op_type>"）
    std::vector<std::string> inputs;      // 输入张量名（按标准算子入参顺序；"" = 该可选入参缺省）
    std::vector<std::string> outputs;     // 输出张量名（本轮全部单输出）
    std::vector<parser::onnx::attribute> attributes;

    // 溯源（导出侧填；T3 反向识别据此把标准子图归回内部算子）
    std::string origin_name;              // 产出该节点的内部算子名（"c2f_1" / "op_3"）
    std::string origin_type;              // 内部算子类型（"c2f" / "conv2d" / …）
};

// 标准图初始值。库内只有两类：**权重/统计/锚点**（float32）与 **形状/轴参数**
// （int64，Reshape 的 shape / Split 的 split 等标准算子入参）。
struct std_tensor {
    std::string name;
    std::vector<int64_t> dims;
    int32_t data_type = 1;             // 1 = FLOAT，7 = INT64（与 onnx.proto 一致）
    std::vector<float> values;         // data_type == 1
    std::vector<int64_t> int_values;   // data_type == 7

    size_t element_count() const {
        size_t n = 1;
        for (int64_t d : dims) {
            if (d < 0) return 0;
            n *= static_cast<size_t>(d);
        }
        return n;
    }
    size_t payload_size() const {
        return data_type == 7 ? int_values.size() : values.size();
    }
};

// 构造助手（导出写、T3 识别读同一套）
std_tensor make_float_tensor(const std::string& name, std::vector<int64_t> dims,
                             std::vector<float> values);
std_tensor make_int64_tensor(const std::string& name, std::vector<int64_t> dims,
                             std::vector<int64_t> values);

// 标准算子图
struct std_graph {
    std::string name = "standard";
    std::vector<std_node> nodes;                       // 必须拓扑有序
    std::vector<std_tensor> initializers;
    std::vector<parser::onnx::value_info> inputs;
    std::vector<parser::onnx::value_info> outputs;
    std::vector<std::pair<std::string, std::string>> metadata;

    const std_tensor* find_initializer(const std::string& name) const;
    // 全部 initializer 的元素数合计（参数量对拍的唯一口径）
    size_t initializer_element_count() const;
    // 标准算子类型直方图（算子名 → 节点数）
    std::map<std::string, size_t> op_histogram() const;
};

// 图级自证：① 每条边的源节点先于汇节点；② 每个张量单产者；
// ③ 节点引用的张量必须由图输入 / 初始值 / 某节点输出提供；④ 输出张量唯一。
mylib::result<void> validate_standard_graph(const std_graph& g);

// 转 `parser::onnx::model`（opset 13 / ir_version 7 / 纯标准域）
parser::onnx::model to_onnx_model(const std_graph& g);

// 落盘（复用 parser::onnx::to_file）
mylib::result<void> write_standard_graph(const std_graph& g, const std::string& path);

// ==============================================================================
// 内部算子 ⇄ 标准算子映射表
// ==============================================================================

// 展开形态（决定标准子图骨架；T3 按同一枚举反向匹配）
enum class expand_form {
    direct,             // 一对一：内部算子 → 单个标准算子（属性直译）
    silu_pair,          // x·σ(x)：Sigmoid + Mul
    conv_bn_silu,       // Conv → BatchNormalization → Sigmoid → Mul
    c2f,                // cv1 CBS → Split → n×Bottleneck CBS(+Add) → Concat → cv2 CBS
    sppf,               // cv1 CBS → MaxPool×3 串 → Concat(4) → cv2 CBS
    detect_head,        // 三尺度 cls/reg 分支 + DFL 表达 + 三次 Concat
    internal_primitive, // 内部原语直译（`_elementwise_add` → Add）
    unsupported,        // 明确报错（不静默丢弃）
};

// 展开所需的 **config 字段需求**（导出侧声明、T3 识别侧消费）。
// 活算子没有访问器的字段只能由同名 OperatorConfig 提供；本枚举就是把这个事实写成声明。
// 不能用 bool：`activation` 只有 leaky_relu 一种需要 `negative_slope`，其余三种激活
// 不需要 config —— 布尔值会把「按种类区分」压成「整类需要/整类不需要」，T3 按字段驱动
// 识别时就会判错。
enum class config_requirement {
    never,             // 展开所需字段全部能从活算子读出，config 可有可无
    always,            // 任何结构下缺同名 OperatorConfig 都拒绝展开（c2f.shortcut）
    activation_leaky,  // 仅当 activation 的具体种类是 leaky_relu 时需要
                       // （negative_slope）；relu / sigmoid / tanh 不需要
};

// 枚举名（落日志 / 断言消息用）
const char* config_requirement_name(config_requirement r);

// 一条映射表登记项
struct op_expand_rule {
    const char* op_type;      // 内部算子类型（OperatorBase::type()）
    expand_form form;         // 展开形态
    const char* std_ops;      // 展开涉及的标准算子（逗号分隔；与 expand_sequence 同源，文档同步）
    config_requirement required_config;  // 见 config_requirement；**不是布尔**
    bool recognisable;        // T3 是否计划反向识别该形态（导出侧声明，T3 消费）
    const char* note;         // 展开规则的结构说明（手册同源）
};

// 全量映射表（覆盖 onnx_selfdesc::op_attr_table() 的全部内部算子类型）
const std::vector<op_expand_rule>& op_expand_table();

// 按内部类型查表；未登记返回 nullptr（调用方必须当错误处理，不得当"无展开"）
const op_expand_rule* find_op_expand_rule(const std::string& op_type);

// 展开所需的结构参数（均由活算子派生 / config 补齐）
struct expand_shape {
    size_t blocks = 0;        // c2f 的 bottleneck 数 n
    bool shortcut = false;    // c2f 的 bottleneck 残差开关
    int branch_depth = 0;     // detect_head 的分支深度（1 / 3）
    size_t scales = 0;        // detect_head 的尺度数
    int activation = 0;       // activation 算子的具体种类（见 activation_kind）
};

// activation 算子的具体种类（与 operators::ActivationType 一一对应，避免 IR 层依赖算子头）
enum class activation_kind : int {
    none = 0,
    relu = 1,
    sigmoid = 2,
    tanh = 3,
    leaky_relu = 4,
};

// 把表里的 `required_config` 声明与 activation 的具体种类结合 →
// 该类型在当前结构下是否**必须**读到同名 OperatorConfig 的字段。
// - `always`            → 恒 true（c2f.shortcut）
// - `activation_leaky`  → 仅 `kind == leaky_relu` 为 true（negative_slope）
// - `never`             → 恒 false
// 导出侧按表实现；T3 识别侧按本函数判定，不要自己按 form / 类型名猜。
bool expand_needs_config(const op_expand_rule& rule,
                         activation_kind kind = activation_kind::none);

// 按内部类型查表后的同义判定；未登记类型返回 false（「未登记」由 find_op_expand_rule 负责报错）
bool expand_needs_config(const std::string& op_type,
                         activation_kind kind = activation_kind::none);

// 该 activation 种类对应的标准算子名（未登记种类返回 nullptr）
const char* std_op_of_activation(activation_kind kind);

// 给定内部算子与结构参数 → 展开后的标准算子名有序序列（拓扑序）。
// 导出侧按它写节点；识别侧按它匹配标准节点序列（同一套规则，不得各写一套）。
// 失败：内部类型未登记 / 形态为 unsupported（消息含类型与原因）/ 结构参数不足。
mylib::result<std::vector<std::string>>
expand_sequence(const std::string& op_type, const expand_shape& shape);

// 「允许的标准算子集合」：标准图里允许出现的全部标准算子名。
// 依据（两源交集口径，见 onnx_export.md §3.4）：
//   ① 标准 ONNX opset 13 算子表（本模块展开只用了其中这些）；
//   ② 仓内真实 `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 实测直方图
//      （262 节点：Conv/Mul/Sigmoid/Constant/Concat/Add/Reshape/Split/MaxPool/Div/
//      Resize/Slice/Sub/Transpose/Gather/Shape/Softmax）。
// 判据：导出/实测直方图的键必须 ⊆ 本集合；不在集合内的算子 → 断言失败并打印键名。
const std::vector<std::string>& allowed_std_ops();

// 是否属于允许集合
bool is_allowed_std_op(const std::string& op_type);

// ==============================================================================
// 共享常量与换算（导出写、T3 识别读，同一套）
// ==============================================================================

// 库内 BatchNorm 的缺省 eps（BatchNormOperator::eps_），BN 恒等化公式按它取
inline constexpr float kBnIdentityEps = 1e-5f;

// 恒等 BN 的 γ = √(1+ε)：y = γ·(x−0)/√(1+ε) = x（位级恒等）
float bn_identity_gamma(float eps = kBnIdentityEps);

// 恒等 BN 四元组（长度 c）：γ=√(1+ε) / β=0 / μ=0 / σ²=1
std::vector<float> bn_identity_scale(size_t c, float eps = kBnIdentityEps);
std::vector<float> bn_zeros(size_t c);
std::vector<float> bn_ones(size_t c);

// 判定一组 BN 参数是否构成恒等 BN（容差 tol）：
// |γ−√(1+ε)| ≤ tol、β=μ=0、σ²=1。T3 识别「官方导出已熔融 BN」的判据。
bool is_identity_bn(const std::vector<float>& scale, const std::vector<float>& shift,
                    const std::vector<float>& mean, const std::vector<float>& var,
                    float eps = kBnIdentityEps, float tol = 1e-6f);

// 卷积权重布局重排（元素数 O·I·K·K，纯 reshape 语义：库内 im2col 行序
//   `(c*K + kh)*K + kw` 与标准 ONNX OIHW 连续序一致，故为重排而非置换）。
// - conv_weight_to_onnx：库内 `[O, I*K*K]` → 标准 `[O, I, K, K]`
// - conv_weight_from_onnx：标准 `[O, I, K, K]` → 库内 `[O, I*K*K]`（T3 反向用）
mylib::result<std::vector<float>> conv_weight_to_onnx(const std::vector<float>& lib_vals,
                                                      size_t out_c, size_t in_c, size_t k);
mylib::result<std::vector<float>> conv_weight_from_onnx(const std::vector<float>& onnx_vals,
                                                        size_t out_c, size_t in_c, size_t k);

// DFL 锚点：arange(0, reg_max)，即官方 `Detect.dfl.conv.weight`（形状 [1, reg_max, 1, 1]）
std::vector<float> dfl_anchor(size_t reg_max);

// Reg_max 分配：detect_head 的 reg 分支输出通道数 = 4 * reg_max
inline constexpr size_t kDflSides = 4;

// ==============================================================================
// 识别方向（T3）：与导出侧共用的属性名、结构形状与序列自证
// ==============================================================================
//
// 为什么放在这里：导出（`standard_exporter`）与识别（`ultralytics_recognizer`）读写的
// 是**同一份协议**——属性名、DFL 表达的形状常量、展开序列。任何一侧另写一份字面量都会
// 让两侧悄悄漂移（导出改成 `axis=-1`、识别仍认 `axis=2` 之类）。所以：
// - 属性名集中成 `std_attr`，导出写、识别读都用这里的常量；
// - `detect_head` 的 DFL 表达形状集中成下面四个函数，导出按此写、识别按此匹配；
// - 识别侧把「实际观察到的标准算子序列」交给 `verify_sequence()`，由 `expand_sequence()`
//   逐项比对（同一张表），不一致即确定性失败——与 T2 的导出侧序列自证同一条判据。

namespace std_attr {

inline constexpr const char* kKernelShape = "kernel_shape";
inline constexpr const char* kStrides = "strides";
inline constexpr const char* kPads = "pads";
inline constexpr const char* kDilations = "dilations";
inline constexpr const char* kGroup = "group";
inline constexpr const char* kCeilMode = "ceil_mode";
inline constexpr const char* kCountIncludePad = "count_include_pad";
inline constexpr const char* kAxis = "axis";
inline constexpr const char* kSplit = "split";
inline constexpr const char* kPerm = "perm";
inline constexpr const char* kEpsilon = "epsilon";
inline constexpr const char* kMomentum = "momentum";
inline constexpr const char* kMode = "mode";
inline constexpr const char* kCoordTransform = "coordinate_transformation_mode";
inline constexpr const char* kNearestMode = "nearest_mode";
inline constexpr const char* kAlpha = "alpha";
inline constexpr const char* kBeta = "beta";
inline constexpr const char* kTransB = "transB";
inline constexpr const char* kValue = "value";   // Constant 节点的张量属性名

} // namespace std_attr

// detect_head 逐尺度展平目标形状（`{0, 4*reg_max, -1}` / `{0, nc, -1}`）
std::vector<int64_t> detect_reg_flat_shape(size_t reg_max);
std::vector<int64_t> detect_cls_flat_shape(size_t num_classes);

// DFL 表达的形状：入口 `{0, 4, reg_max, -1}`、出口 `{0, 4, -1}`
std::vector<int64_t> dfl_reshape_in_shape(size_t reg_max);
std::vector<int64_t> dfl_reshape_out_shape();

// Resize 的 scales 初始值（NCHW：`{1,1,f,f}`）
std::vector<int64_t> upsample_scales(size_t factor);

// pose_head 标准域分解的共享形状与解码常量（导出写、识别读同一套）：
// - 逐尺度展平目标形状 {0, 3K, -1}（kpt_channels = 3K）；
// - 展开 Reshape 目标形状 {0, K, 3, -1}（K = kpt_points）；
// - xy 切片 [0:2] 与 vis 切片 [2:3]（均沿 axis=2），坐标中心缩放系数 2.0；
// - 锚点网格 [2, A]（前 A 项 x 索引，后 A 项 y 索引，逐尺度 (h,w) 行优先）；
// - 逐锚点 stride 值 [A]（逐尺度重复该尺度 stride）。
std::vector<int64_t> pose_kpt_flat_shape(size_t kpt_channels);
std::vector<int64_t> pose_kpt_mid_shape(size_t kpt_points);
struct pose_kpt_slice_spec {
    std::vector<int64_t> starts;
    std::vector<int64_t> ends;
    std::vector<int64_t> axes;
    std::vector<int64_t> steps;
};
pose_kpt_slice_spec pose_kpt_xy_slice();
pose_kpt_slice_spec pose_kpt_vis_slice();
inline constexpr float kPoseKptCenterScale = 2.0f;
std::vector<float> pose_anchor_grid(
    const std::vector<std::pair<size_t, size_t>>& scale_hw);
std::vector<float> pose_stride_values(
    const std::vector<int>& strides,
    const std::vector<std::pair<size_t, size_t>>& scale_hw);

// 识别侧序列自证：observed 为识别器认定的「该内部算子展开后的标准算子名有序序列」
// （拓扑序，与导出侧发射顺序同口径）。内部转调 `expand_sequence(op_type, shape)`，
// 不一致返回 serialization_error（消息含两串），把导出与识别钉成同一份规则。
// 失败：op_type 未登记 / 形态 unsupported / 序列不一致。
mylib::result<void> verify_sequence(const std::vector<std::string>& observed,
                                    const std::string& op_type,
                                    const expand_shape& shape);

// 标准算子序列拼接（报错/日志用，逗号分隔）
std::string join_op_sequence(const std::vector<std::string>& ops);

} // namespace AI::neural_network::versioning::onnx
