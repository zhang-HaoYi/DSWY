// pipeline.h - V3 T6 七步管线（注册化处理器链的唯一执行入口）
//
// 方案 §6 T6：decoder/processor 注册化 + 安全区几何 + 结构化候选输出。
// T6 第二阶段：第 6 步时序已实现（状态由调用方持有的 StreamStateStore 承载）。
//
// 定序（照抄 Python 工程采纳口径，控制接口文档.md §5A.2）：顺序唯一、不可调换：
//   NMS → 类别条件 gather（含类别门）→ 框滤关键点（含 low_kp_conf）→
//   保护区作物安全区（d / in_zone）→ allowed_offset（含 too_close）→
//   时序（按 stream 隔离的状态处理器）→ 风险分级（priority + vision_pass + veto_reasons）
//
// 为什么顺序不可换（逐条对应 postprocess.py 模块 docstring）：
// - NMS 先于 gather：否则要为几万个低分 anchor 取关键点；
// - gather 先于框滤：不先定位到本类那一个 slot，框滤会拿别的草种的点判本类框内/框外（§5A.3）；
// - 框滤先于安全区：不在自己框里的点没有几何可信度；
// - 安全区先于 allowed_offset：d 就是安全区几何给出的距离；
// - allowed_offset 先于时序：时序不该复活已被几何否掉的目标；
// - 风险分级最后：它汇总前面全部结论（含时序写入的豁免标记 → priority floor）。
//
// 执行方式：管线**不**对处理器做分支决策，只按 ProcessorChain 的顺序调用
// `entry(ctx)`；新增处理器只需「注册 + 声明进 task」（C6，见 test_postprocess_veto.cpp
// 的 custom_processor_zero_code 对照用例）。
//
// 有状态处理器（stateful=true）的上下文门（V3P1008 / V3P1009）：
//   链里只要有一个 stateful 处理器，run_postprocess 就要求 ①非空 store、②非空 stream 键，
//   否则**确定性失败**（不给任何「无状态误用」的静默路径）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/processor.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// 第 7 步定档规则（**越小越危险**；单独暴露便于用例逐档断言）：
//   is_target == false          → -1（作物证据记录专用档）
//   有任意 veto                  → -2
//   risk_flag == high_risk       →  0（below_min_tol_action = high_risk 的唯一档）
//   allowed_offset == nullopt    →  len(tiers)+1（= 4）
//   allowed_offset < tiers[i]    →  i+1
//   否则                          →  len(tiers)+1（= 4）
// 之后：penalize_in_other_box && kp_in_other_box ⇒ priority += in_other_box_penalty；
//       单帧豁免 floor（第 6 步写入 temporal_single_frame_exempt 后施加，**在所有
//       优先级 > -1 的档上生效**，含 high_risk 的 0 档 —— 与 Python _grade_priority 等价）；
//       最后 min_priority / max_priority 钳制。
int grade_priority(const Record& rec, const PostprocessConfig& cfg);

// 有状态处理器的上下文门（run 期，确定性错误）：
//   - 链里存在 stateful 处理器且 store == nullptr        ⇒ V3P1008
//   - 链里存在 stateful 处理器且 stream_id 为空           ⇒ V3P1009
// 无状态链（第 1–5、7 步）不要求 store（可并行的前提）。
mylib::result<void> require_stateful_context(const ProcessorChain& chain,
                                             const StreamStateStore* store,
                                             std::string_view stream_id);

// 执行一帧后处理（**唯一入口**）：
//   raw / head / cfg：模型输出布局、类别-关键点绑定、阈值；
//   meta：帧元信息（frame_id / timestamp / frame_index / imgsz）；★ frame_index 驱动
//         时序的有序推进（多帧在途必须按 frame_index 递增提交）；
//   chain：已解析的处理器链（resolve_processor_chain / resolve_task_processor_chain）；
//   store / stream_id：**由调用方持有并显式传入**的 per-stream 状态存储与 stream 键
//         （有状态处理器必需；状态不进算子缓存、不做全局单例/线程局部）。
// 返回一帧结构化候选 FrameDocument（含派生计数字段以外的全部记录与逐步诊断）。
// 失败给确定性错误（V3P1001/1002/1004/1006/1008/1009/1010/1011/1012），不做部分输出。
mylib::result<FrameDocument> run_postprocess(const RawPrediction& raw,
                                             const FrameMeta& meta,
                                             const PostprocessConfig& cfg,
                                             const HeadBinding& head,
                                             const ProcessorChain& chain,
                                             StreamStateStore* store = nullptr,
                                             std::string stream_id = std::string());

}  // namespace AI::neural_network::v3::run::processors
