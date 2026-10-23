#pragma once

// ==============================================================================
// engine/ecs/system.h —— 系统元数据与系统表：注册 / 稳定排序 / 串行执行（r5.3）
//
// 模块用途（计划 §2.1 系统节）：
//   · systemInfo：系统执行元数据——world 内唯一的 name + 执行序 order。当前
//     **串行执行**；read/write 组件签名集为未来并行调度**预留（注释占位，
//     本轮不消费）**：并行调度轮次据此做冲突分组（计划 §2.1 系统节原文）。
//   · systemTable：系统表（非模板）——注册（重名 already_exists）、稳定排序
//     （order 小者先；同 order 按注册序）、按序串行执行、has 查询。
//   · 头源分离（仓库硬口径）：本头仅元数据与表声明、无模板，全部实现落
//     src/engine/ecs/system.cpp；「公共头变更须至少一个真实 TU 包含编译」
//     经 world.h 引入本头由 test_ecs 保障。
//
// ── 排序口径（稳定序，写死并保持一致）───────────────────────────────────────
//   · 执行序 = order 升序；**同 order 按注册序（先注册先执行）**。实现经
//     upper_bound 定位插入（落到「第一个 order 更大者」之前 ⇒ 同 order 组内
//     恒按注册序追加），entries_ 自身恒为执行序——插入即排序，运行期无需
//     每帧排序，顺序不随注册/执行次数漂移。
//
// ── 执行口径（串行；本轮无并行 system 调度）─────────────────────────────────
//   · run() 逐个按序调用 fn(world&, frame_index)，全程**串行**；并行 system
//     调度不在 r5 范围（读写声明仅预留元数据，计划 §2.1/§2.4）。
//   · 系统函数异常**不在本层捕获**：直接调用时向上传播给调用方；经
//     world::bind_loop 挂 engineLoop 时沿 future 收齐传播为本帧失败——
//     对齐 engineLoop::update「回调异常经 future 传播」的既有口径。
//   · 线程口径（硬约束）：world 的变更**外部串行**（见 world.h）——engineLoop
//     每回调是独立并行 task，多个回调同触一个 world 时由调用方保证串行；
//     本表不加锁（同 engineLoop/start 口径，保持轻量）。
//   · 运行期注册禁令：系统执行期间（run 遍历 entries_ 中）**禁止
//     register_system**——entries_ 为 std::vector，插入会使遍历迭代器失效。
//   · loop 绑定口径（经 world::bind_loop）：回调捕获 world 的 this ⇒ **world
//     必须比 loop 长寿**；**每个 world 至多绑定一次**（重复绑定会每帧执行两遍
//     且并行 task 并发触达 world，违反外部串行）。
// ==============================================================================

#include "../../mylib/result.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine::ecs {

class world;

/// 系统执行元数据（当前串行执行，读写声明为未来并行调度预留）
struct systemInfo {
    std::string name;   ///< 系统名（world 内唯一，重名 already_exists）
    int order = 0;      ///< 执行序（小者先；同 order 按注册序，稳定）
    // 【预留】read/write 组件签名集：并行调度轮次据此冲突分组，本轮不消费
};

// ==============================================================================
// systemTable —— 系统表（world 持有；非拷贝，成员见下）
// ==============================================================================
class systemTable {
public:
    systemTable() = default;
    systemTable(const systemTable&) = delete;
    systemTable& operator=(const systemTable&) = delete;

    /// 注册：name 重复 → already_exists（不改表）；空 fn → invalid_argument
    /// （对齐 engineLoop::register_update 空回调口径）。order 不校验（任意
    /// int 合法）。按稳定序插入（见文件头注「排序口径」）。
    /// 内存分配失败（entries_ 扩容）沿既有 ECS 口径传播 bad_alloc。
    mylib::result<void> add(std::string name,
                            std::function<void(world&, uint64_t)> fn,
                            int order);

    /// 按序**串行**执行全部系统（空表成功空转，返回 success）。系统 fn 的
    /// 异常不在本层捕获（口径见文件头注「执行口径」）。
    mylib::result<void> run(world& w, uint64_t frame_index);

    /// 谓词：系统名是否已注册（裸 bool；注册序无关）
    bool has(const std::string& name) const;

private:
    /// 表项：元数据 + 执行体（systemInfo 的预留说明随元数据注释保存）
    struct systemEntry {
        systemInfo info;
        std::function<void(world&, uint64_t)> fn;
    };

    std::vector<systemEntry> entries_;  ///< 恒为执行序（order 升序、同 order 注册序）
};

} // namespace engine::ecs
