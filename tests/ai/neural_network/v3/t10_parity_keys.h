// t10_parity_keys.h - T10.4 对拍测试与 T10.0 探针共享的 13 键清单（纯头文件，无项目依赖）
//
// 为什么单独成头文件（T10.4 修复轮问题②）：
//   此前 test_gpu_parity_ops.cpp 的 kExpected 与 probe/t10_gpu_probe.cpp 的 kKeys 是
//   两份手工逐字转写的字面量 ⇒ probe 单侧漂移（漏键/多键/改键名）不会被 ops 对拍测试
//   发现（只能靠人工核对）。现在两侧都从本文件取键，ops 侧在运行期把
//   「自侧 kExpected」「probe 键集」「注册表 operator_keys()」三者交叉核对并打印
//   `[KEYS] bind=header ... => SAME` / `[KEYS] bind=registry ... => SAME`。
//
// 键清单来源：src/AI/neural_network/v3/compile/lower.cpp 的注册（GPU 对拍子集 13 键，
//   升序；注册表全集现为 14 键，pose_head 属非 GPU 对拍排除集，见 kNonGpuParityKeys）。
//   语义（两侧一致，写在本文件便于对照）：
//   - concat / detect_head 只有 forward_multi_device（按输入数分流）；
//   - dfl_anchor 编译期常量折叠（无算子实例/无节点）⇒ N/A（只验证折叠位级）；
//   - conv_bn_silu 有 fp16 存储核（路线 A，无 native 源）⇒ 与其它键同口径实跑 fp16-A
//     （自 T6 起不再有「显式拒绝 fp16 ⇒ 轨道级 SKIP」的特例）。
//
// 约束：只放清单与访问点；不 include 任何项目头（不把测试逻辑/库依赖耦合进头文件）。
#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <vector>

namespace t10_parity {

// 13 键清单（顺序 = 注册表键升序；probe 的历史输出顺序与此一致）。
inline constexpr const char* kGpuParityKeys[] = {
    "activation", "batch_norm", "c2f",         "concat",      "conv2d",
    "conv_bn_silu", "dense",    "detect_head", "dfl_anchor",  "max_pool2d",
    "silu",       "sppf",       "upsample"};

inline constexpr std::size_t kGpuParityKeyCount =
    sizeof(kGpuParityKeys) / sizeof(kGpuParityKeys[0]);

// 非本对拍清单排除集（T9 修复轮；T2 修复轮更新语义）：注册表中存在、但不参与本
// 通用单输入算子对拍清单（kGpuParityKeys，probe/ops/fp16 共用）的算子键。
// 语义 = 不适用本清单的构造夹具（pose_head 是三输入复合头，无法套用单输入/单输出的
// 通用算子对拍夹具），不是「CPU-only」——T2 起 pose_head 已有 GPU 前向与反向入口，
// 其 CPU↔GPU 数值容差对拍与回退计数在 tests/ai/neural_network/v3/test_v3_pose_train.cpp
// 的 pose_decode_gpu_cpu_parity_fp32_fp16 / gpu_backward_failure_cpu_fallback 覆盖。
// 键集三方交叉核对的口径为：
//   注册表键集 − 本排除集 == kGpuParityKeys（GPU 对拍子集）。
inline constexpr const char* kNonGpuParityKeys[] = {"pose_head"};

inline constexpr std::size_t kNonGpuParityKeyCount =
    sizeof(kNonGpuParityKeys) / sizeof(kNonGpuParityKeys[0]);

// 访问点 1a：排除集（std::set 顺带去重，重复键由使用方与 probe_key_set 同口径核出）。
inline std::set<std::string> non_gpu_parity_key_set() {
    return std::set<std::string>(kNonGpuParityKeys,
                                 kNonGpuParityKeys + kNonGpuParityKeyCount);
}

// 访问点 1b：注册表键集剔除排除集后的 GPU 对拍子集（三方核对用）。
inline std::set<std::string> gpu_parity_subset(const std::set<std::string>& registry_keys) {
    std::set<std::string> out;
    const std::set<std::string> excl = non_gpu_parity_key_set();
    for (const std::string& k : registry_keys) {
        if (excl.count(k) == 0) out.insert(k);
    }
    return out;
}

// 访问点 1：键集合（覆盖断言用；std::set 顺带完成去重，重复键会被 probe_key_list_ok 抓出）。
inline std::set<std::string> probe_key_set() {
    return std::set<std::string>(kGpuParityKeys, kGpuParityKeys + kGpuParityKeyCount);
}

// 访问点 2：键顺序表（probe 按此顺序逐键跑子进程，保留清单顺序）。
inline std::vector<std::string> probe_key_vector() {
    return std::vector<std::string>(kGpuParityKeys, kGpuParityKeys + kGpuParityKeyCount);
}

inline bool probe_has_key(const std::string& key) {
    for (std::size_t i = 0; i < kGpuParityKeyCount; ++i) {
        if (key == kGpuParityKeys[i]) return true;
    }
    return false;
}

// 清单自身一致性：非空、无重复（两侧绑定前的自检）。
inline bool probe_key_list_ok() {
    const std::set<std::string> s = probe_key_set();
    return kGpuParityKeyCount > 0 && s.size() == kGpuParityKeyCount;
}

// 清单重复键数（打印诊断用；0 = 无重复）。
inline std::size_t probe_key_duplicates() {
    return kGpuParityKeyCount - probe_key_set().size();
}

}  // namespace t10_parity
