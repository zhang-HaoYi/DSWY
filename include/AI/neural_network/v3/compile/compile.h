// compile.h - V3 编译器入口：IR → ExecPlan（8 段 pass 链）
//
// pass 链（方案 §6 T2，顺序固定且每步确定性）：
//   1) 常量折叠   —— 仅参数可判定、与权重无关（恒等 BN 消除 / DFL anchor 参数内联）
//   2) 权重重排   —— 编译期按算子声明布局完成（bind_weights 阶段按 weight_axis_perm 逐位置换）
//   3) 规则化融合 —— 只消费注册表 FusionRule（快照枚举 + find_fusion），零硬编码
//   4) 显式 bridge —— 只物化 IR 声明的桥，编译器无任何隐式插适配器分支（C8）
//   5) 位图派生   —— 整数成本模型 + 线程预算 → blocks/space/version（C10）
//   6) 调度计划   —— 每节点宽度/块数写进 plan，运行期零启发式
//   7) 内存计划   —— 生命周期分析 → arena 槽/别名/峰值（全整数）
//   8) train|infer 变体字段（C11）
// 之后：规范化 Kahn 节点序 + keyed factory 实例化算子（零 dynamic_cast，决策 19）
//       + 前置 validate / 后置结构校验（C5）+ plan_hash / 缓存键（C12）。
//
// 红线：不引用 v1 图构建器 / 算子内调度器（C4/C5）；执行期不做图变换

#pragma once

#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::compile {

// 错误码表（确定性前缀；与 compile.cpp 头注释、compile.md §5 同源）：
//   1001 IR 校验失败   1002 拓扑环   1003 创建算子失败   1004 setup 失败
//   1005 桥未注册      1006 输出端口数 != 1   1007 节点无输入端口
//   1008 无节点/outputs 未知/过滤后为空   1009 后置拓扑失败   1010 算子数与节点数不等
//   1011 参数非有限或 IR 序列化失败   1012 unit 名与 value 名冲突
//   1014 融合 validate 拒绝   1015 weight_transform 失败   1016 权重轴置换非法
//   1017 位图版本自校验失败   1018 BN running 统计注入失败
//   T3 前端码位（前端模块使用，沿用 V3C 前缀；见 frontend/frontend.h）：
//   1019 JSON 前端解析/搬运失败   1020 ONNX 文件解析失败
//   1021 ONNX 识别失败（不支持形态/图输入形态/未识别节点清单）
//   1022 前端 IR 规范化失败 / 注册表缺 onnx_expand 规则
//   1023 任务配置 JSON 解析/应用失败（frontend/json/task_config.cpp）
//   1024 shared_state 契约缺失（声明 true 但无 shared_state_contract）
//   1025 activation 参数契约非法（type 未知 / negative_slope 只配 leaky_relu）
//   T5 导出码位：1030 支持面外节点/含 bridge/图输入数≠1/无法 canonicalize/无输出
//                1031 形状推导失败  1032 缺权重包或权重不符  1033 写盘失败
//   T5 多任务码位（V3T）：1001 参数缺失/类型错  1002 类别→物种映射非法
//                1003 作物声明关键点  1004 kpt 任务无关键点通道
//                1005 分支节点缺失/种类不符  1006 num_classes/reg_max/embed_dim 非法

struct CompileOptions {
    PlanVariant variant = PlanVariant::infer;  // 第 8 段：编译变体
    // 线程预算：0 = std::thread::hardware_concurrency()（clamp 到 [1,64]）。
    // 跨进程 plan_hash 取证必须显式给定，避免硬件差异参与（本机同机也建议显式）
    int thread_budget = 0;
    // 前置校验：validate(ir, reg) 非 ok ⇒ 编译失败并携带完整诊断（C5）
    bool run_ir_validation = true;
    // 权重重排声明：op_key → 轴置换（空/缺省 = 恒等）。v1 原生布局为恒等置换；
    // 非恒等规则只允许经本表声明（编译期权重重排 pass 的唯一入口）
    std::map<std::string, std::vector<int>> weight_axis_perm;
    // T9 前置 D：规则化融合开关，**缺省 true**（T9 翻转，原缺省 false）。
    // true  ⇒ 按注册表 FusionRule 折叠（如 CBS 37→23），并在 plan.fusions 记录
    //         融合溯源，供 bind_frontend_weights 做三源权重合成；
    // false ⇒ 不跑 P3 融合 pass：既有未融合 plan 形态与 plan_hash 口径逐字节不变
    //         （T2 基线 test_plan_repro 的 plan_hash 不受本能力影响），
    //         这是显式退回未融合形态的唯一入口（可逆性）。
    // 融合规则本身仍只由注册表声明（C6），本开关只决定是否执行该 pass：
    // 注册表未声明融合规则时（如 ensure_builtin_registered 的缺省集），本开关
    // 开与不开的产物逐字节相同。
    bool enable_fusion = true;
};

// IR → ExecPlan。失败给确定性错误码前缀 V3C<code>（见 compile.cpp 注释表）。
// 成功时 plan.ir_hash = 输入 IR 的 ir_hash；plan.operators 已按 keyed factory
// 实例化（权重为空，等待 bind_weights 回填）。
mylib::result<ExecPlan> compile(const Ir& ir,
                                const registry::Registry& reg,
                                const CompileOptions& opts = {});

}  // namespace AI::neural_network::v3::compile
