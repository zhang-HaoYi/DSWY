#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file compute_shader.h
 * @brief 计算着色器调度器及模板代码
 *
 * 封装计算着色器的完整生命周期管理，包括着色器创建、描述符集绑定、
 * 参数设置、调度执行和结果获取。同时提供多个内置计算着色器模板
 * （数组运算、图像处理、粒子系统、后处理等）。
 */

#include "types.h"
#include "../debug/env.hpp"  // T3：统一 env 解析 dswy::debug::env_on
#include "device.h"
#include "resources.h"
#include "descriptor_set.h"
#include "command_queue.h"
#include "fp16_env.h"  // P6-B R1：name 提示（_fp16_native 标记传给 dx12_shader）
#include "debug/rhi_debug_config.h"  // DSWY_RHI_DEBUG_ENABLE：诊断日志的编译期门（关闭态零执行）
#include "../message/print.hpp"
#include <string>
#include <memory>
#include <vector>
#include <functional>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <mutex>
#include <glm/glm.hpp>
#include <unordered_map>
#include <unordered_set>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 RHI_DESC_CACHE_* 与 MYLIB_T15_PROF
namespace rhi {
namespace compat {
inline bool desc_cache_force_hash_collision_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_DESC_CACHE_FORCE_HASH_COLLISION,
                                      RHI_DESC_CACHE_FORCE_HASH_COLLISION);
}
inline bool desc_cache_skip_bucket_compare_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_DESC_CACHE_NO_BUCKET_COMPARE,
                                      RHI_DESC_CACHE_NO_BUCKET_COMPARE);
}
inline bool t15_cs_prof_env_enabled() {
    std::string v;
    if (dswy::debug::env_on(DSWY_RHI_T15_PROF, v)) return v == "1";
    if (dswy::debug::env_on(MYLIB_T15_PROF, v)) return v == "1";
    return false;
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    // ==================== V5 描述符缓存反证注入（进程级，默认关闭） ====================
    // FORCE：把全部描述符指纹强制为同一哈希——模拟「地址复用致指纹恒同」的最坏碰撞；
    //        正常路径下桶内完整键二次比对必须兜底（结果仍应全部正确）。
    // SKIP ：桶内不做完整键二次比对（反证臂）——与 FORCE 同开应能复现错命中。
    // 读环境变量（进程启动生效），也可运行时直接赋值（A/B 反证，模式同
    // gl_uav_barrier_all_bits / RHI_GL_LEGACY_ALL_BARRIERS）。
    inline bool desc_cache_force_hash_collision = ::rhi::compat::desc_cache_force_hash_collision_env();
    inline bool desc_cache_skip_bucket_compare = ::rhi::compat::desc_cache_skip_bucket_compare_env();

    // ==================== T15 CPU 侧录制成本打点（env DSWY_RHI_T15_PROF=1，兼容旧键 MYLIB_T15_PROF；默认关） ====================
    // 拆解 ensure_descriptor_set（排序/指纹/桶比对/未命中分配+写入+插键）、record_batch_dispatch
    // （逐 dispatch 录制）与描述符缓存命中率；仅精确 "1" 开启，关闭态只多一次 static bool 判断。
    // 每批开批尾（end_batch_submit_internal）向 stderr 打印一行增量 [t15-prof][cs_batch]。
    namespace t15_cs_prof {
        // T15 退出累计：std::atexit 显式登记（不再用带析构的 inline reporter——未被 ODR-use
        // 时析构不登记，且依赖静态析构次序有 UB 风险）。计数/打印互斥对象用 new 分配后
        // 不释放（故意泄漏），退出期不依赖任何静态对象的析构次序；只读 POD 原子量。
        inline void flush_at_exit();
        // 无缓存的环境判定（测试/诊断可反复求值）：规范键已设置时以其为准，否则旧键回退
        inline bool env_enabled() {
            return ::rhi::compat::t15_cs_prof_env_enabled();
        }
        inline bool enabled() {
            static const bool e = []() {
                const bool on = env_enabled();
                if (on) std::atexit(flush_at_exit);
                return on;
            }();
            return e;
        }
        inline uint64_t now_ns() {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        }
        struct counters {
            std::atomic<uint64_t> ensure_calls{0}, hits{0}, misses{0}, ensure_ns{0};
            std::atomic<uint64_t> probe_ns{0}, miss_alloc_ns{0}, miss_write_ns{0}, miss_insert_ns{0};
            std::atomic<uint64_t> record_calls{0}, record_ns{0}, dispatch_calls{0};
            std::atomic<uint64_t> cache_cur{0}, cache_peak{0}, gen{0};
            uint64_t p_hits=0, p_misses=0, p_ensure=0, p_probe=0, p_alloc=0, p_write=0,
                     p_insert=0, p_rec_calls=0, p_rec_ns=0, p_disp=0;
        };
        inline counters& c() { static counters* inst = new counters; return *inst; }
        inline std::mutex& print_mutex() {
            static std::mutex* m = new std::mutex;
            return *m;
        }
        inline void add(std::atomic<uint64_t>& a, uint64_t v) {
            a.fetch_add(v, std::memory_order_relaxed);
        }
        struct scope_timer {
            uint64_t t0 = 0;
            std::atomic<uint64_t>* dst;
            explicit scope_timer(std::atomic<uint64_t>* d) : dst(d) {
                if (enabled()) t0 = now_ns(); else dst = nullptr;
            }
            ~scope_timer() {
                if (dst) dst->fetch_add(now_ns() - t0, std::memory_order_relaxed);
            }
        };
        inline uint64_t take(std::atomic<uint64_t>& a, uint64_t& p) {
            const uint64_t v = a.load(std::memory_order_relaxed);
            const uint64_t r = v - p;
            p = v;
            return r;
        }
        inline void print_delta(const char* tag) {
            if (!enabled()) return;
            std::lock_guard<std::mutex> lk(print_mutex());
            auto& s = c();
            const unsigned long long hits=take(s.hits,s.p_hits), misses=take(s.misses,s.p_misses),
                ens=take(s.ensure_ns,s.p_ensure), prb=take(s.probe_ns,s.p_probe),
                alc=take(s.miss_alloc_ns,s.p_alloc), wri=take(s.miss_write_ns,s.p_write),
                ins=take(s.miss_insert_ns,s.p_insert), recs=take(s.record_calls,s.p_rec_calls),
                recn=take(s.record_ns,s.p_rec_ns), disp=take(s.dispatch_calls,s.p_disp);
            std::fprintf(stderr,
                "[t15-prof][%s] hits=%llu misses=%llu ensure_ns=%llu probe_ns=%llu "
                "miss(alloc_ns=%llu write_ns=%llu insert_ns=%llu) record=%llu rec_ns=%llu "
                "disp=%llu cache_cur=%llu cache_peak=%llu gen=%llu\n",
                tag, hits, misses, ens, prb, alc, wri, ins, recs, recn, disp,
                s.cache_cur.load(std::memory_order_relaxed),
                s.cache_peak.load(std::memory_order_relaxed),
                s.gen.load(std::memory_order_relaxed));
            std::fflush(stderr);
        }
        // 退出累计：直接读原子总量（不减 p_，与每批增量口径区分），格式与 print_delta 一致
        inline void print_total(const char* tag) {
            std::lock_guard<std::mutex> lk(print_mutex());
            auto& s = c();
            const unsigned long long hits=s.hits.load(std::memory_order_relaxed),
                misses=s.misses.load(std::memory_order_relaxed),
                ens=s.ensure_ns.load(std::memory_order_relaxed),
                prb=s.probe_ns.load(std::memory_order_relaxed),
                alc=s.miss_alloc_ns.load(std::memory_order_relaxed),
                wri=s.miss_write_ns.load(std::memory_order_relaxed),
                ins=s.miss_insert_ns.load(std::memory_order_relaxed),
                recs=s.record_calls.load(std::memory_order_relaxed),
                recn=s.record_ns.load(std::memory_order_relaxed),
                disp=s.dispatch_calls.load(std::memory_order_relaxed);
            std::fprintf(stderr,
                "[t15-prof][%s] hits=%llu misses=%llu ensure_ns=%llu probe_ns=%llu "
                "miss(alloc_ns=%llu write_ns=%llu insert_ns=%llu) record=%llu rec_ns=%llu "
                "disp=%llu cache_cur=%llu cache_peak=%llu gen=%llu\n",
                tag, hits, misses, ens, prb, alc, wri, ins, recs, recn, disp,
                s.cache_cur.load(std::memory_order_relaxed),
                s.cache_peak.load(std::memory_order_relaxed),
                s.gen.load(std::memory_order_relaxed));
            std::fflush(stderr);
        }
        inline void flush_at_exit() {
            if (!enabled()) return;
            print_total("cs_total");
        }
    }

    // 计算着色器调度维度
    struct compute_dispatch_dims {
        uint32_t group_count_x = 1;
        uint32_t group_count_y = 1;
        uint32_t group_count_z = 1;

        static compute_dispatch_dims from_global(uint32_t global_x, uint32_t local_size_x,
                                                  uint32_t global_y = 1, uint32_t local_size_y = 1,
                                                  uint32_t global_z = 1, uint32_t local_size_z = 1) {
            compute_dispatch_dims dims;
            dims.group_count_x = (global_x + local_size_x - 1) / local_size_x;
            dims.group_count_y = (global_y + local_size_y - 1) / local_size_y;
            dims.group_count_z = (global_z + local_size_z - 1) / local_size_z;
            return dims;
        }

        uint32_t total_groups() const {
            return group_count_x * group_count_y * group_count_z;
        }
    };

    // 计算着色器配置
    struct compute_shader_config {
        std::string shader_source;              // 着色器源代码
        std::string entry_point = "main";       // 入口点
        uint32_t local_size_x = 256;            // 本地工作组大小X
        uint32_t local_size_y = 1;              // 本地工作组大小Y
        uint32_t local_size_z = 1;              // 本地工作组大小Z
        std::string name;                       // 可选的着色器名称
        std::vector<uint32_t> push_constants;   // 推送常量（根常量，替代cbuffer）
    };

    // 计算着色器执行结果
    struct compute_result {
        bool success = false;
        std::string error_message;
        uint64_t elapsed_us = 0;                // 执行耗时（微秒）

        bool is_valid() const { return success; }
    };

    // T2-A：延迟提交结果（end_batch_submit_deferred 返回）
    // result 字段语义与 end_batch_submit 完全一致（成功/失败/错误信息）。
    // token：成功时为可等待句柄（经 wait_deferred 一次性消费）；
    //        失败时为 k_deferred_invalid_token（调用方无须、也不得再 wait）；
    //        无 GPU 工作（未开批/空批）时为 k_deferred_completed_token（wait = 无事可等，成功）。
    struct deferred_submit_result {
        compute_result result;
        uint64_t token = k_deferred_completed_token;
    };

    // 计算着色器辅助类
    // 封装计算着色器的创建、参数设置、调度和结果读取
    // 使用现有的 device/command_pool/command_buffer 基础设施
    class compute_shader_dispatcher {
    public:
        // T5：嵌套类型前置声明——签名（返回/参数按引用）先行，定义见下方私有区
        struct binding_state;
        struct frame_slot;

        compute_shader_dispatcher() = default;

        ~compute_shader_dispatcher() {
            // 析构路径：本线程 TLS 绑定表可能已销毁（MSVC 退出期主线程 thread_local 析构
            // 早于 atexit/静态析构，tls_order 实测）⇒ 不触碰它；跨线程 registry 清除照做。
            // 口径与依据见 shutdown() 的 clear_local_tls 注释。
            shutdown(false);
        }

        // 初始化调度器
        bool initialize(std::shared_ptr<device> dev) {
            if (!dev) {
                print(MES::_err, "<ComputeDispatcher> 设备为空");
                return false;
            }

            device_ = dev;
            command_pool_ = device_->create_command_pool();

            if (!command_pool_) {
                print(MES::_err, "<ComputeDispatcher> 创建命令池失败");
                return false;
            }

            descriptor_pool_create_info pool_info;
            pool_info.max_sets = 16;
            pool_info.pool_sizes = {
                {descriptor_type::uniform_buffer, 16},
                {descriptor_type::storage_buffer, 16},
                {descriptor_type::combined_image_sampler, 16},
                {descriptor_type::storage_image, 16}
            };
            descriptor_pool_ = device_->create_descriptor_pool(pool_info);

            if (!descriptor_pool_) {
                print(MES::_war, "<ComputeDispatcher> 创建描述符池失败，资源绑定功能受限");
            }

            initialized_ = true;
            return true;
        }

        // 关闭
        // @param clear_local_tls  true=显式运行期调用（本线程 TLS 绑定表尚存活）：保留既有
        //   语义——先 erase 本线程表，再跨线程 registry 清除（跳过本线程，已由前一步清过）。
        //   false=析构路径（~compute_shader_dispatcher，compute_context 单例在 atexit/静态
        //   析构期析构成员 dispatcher_，compute_context.h:522）：MSVC 退出期主线程
        //   thread_local 析构早于静态析构（tls_order 实测），本线程表此刻已销毁
        //   （buckets 释放置空）⇒ 访问即 AV（实测 0xC0000005：:181 erase 崩于
        //   读 [buckets+16*(hash&mask)+8]=0x8/0x48/0x78；:185 的 &local_binding_table()
        //   比较同属本线程 TLS 访问，一并跳过）。因此析构路径完全不取本线程 TLS。
        //   跨线程 registry 清除两条路径都照做（退出安全，见 registered_table 注释：必须
        //   赶在描述符池/设备释放前清掉其它线程的绑定态，否则线程退出期释放 ⇒ UB/挂起）：
        //   registry 与其锁是进程级「故意不销毁」对象，持锁 erase 与 ~registered_table
        //   互斥（对方先 unregister 再析构表，锁内表必活）；本线程表退出期已随 TLS 析构
        //   注销、天然不在 registry 内，无需访问；运行期析构时本线程表仍在 registry 内、
        //   由本循环一并清除（等价于原 :181 的本线程 erase，语义不变）。
        void shutdown(bool clear_local_tls = true) {
            // T5：多槽——逐槽兜底：延迟提交未 wait 即析构 → 先等 GPU 完成再释放资源
            // （否则 DX12 命令分配器/缓冲在 GPU 仍引用时销毁；退役账本一并补齐）。
            // 等待失败（极端超时）也继续析构并释放待等项，避免析构悬挂。
            ensure_slots();
            {
                std::lock_guard<std::mutex> slk(slots_mutex_);
                for (auto& sp : slots_) {
                    if (!sp) continue;
                    std::lock_guard<std::mutex> lk(sp->m);
                    if (sp->deferred_pending) {
                        wait_deferred_locked(*sp, sp->deferred_token);
                    }
                    sp->deferred_pending = false;
                    sp->deferred_token = k_deferred_invalid_token;
                    sp->deferred_cmd_buffer.reset();
                    sp->batch_active = false;
                    sp->recorder.reset();
                    sp->cmd_buffer.reset();
                    sp->ctx.reset();
                    sp->dirty.clear();
                }
            }
            {
                std::lock_guard<std::mutex> cklk(cache_mutex_);
                shader_cache_.clear();
                descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
            }
            // 本线程的绑定态（描述符集/管线裸指针）随之释放；其它线程的绑定态由
            // 跨线程 registry 清除（T5 退出安全：必须在描述符池/设备仍存活的此刻
            // 释放，不能拖到池 worker 线程退出期）
            if (clear_local_tls) local_binding_table().erase(this);
            {
                std::lock_guard<std::mutex> rlk(tls_registry_mutex());
                for (auto* t : tls_registry()) {
                    // 析构路径不取本线程 TLS（可能已销毁）：仍在 registry 内的本线程表
                    // （运行期析构、TLS 尚存活）与其它线程表一并清除；退出期本线程表已
                    // 注销 ⇒ 不在循环内，天然跳过。
                    if (clear_local_tls && t == &local_binding_table()) continue;
                    t->erase(this);
                }
            }
            command_pool_.reset();
            descriptor_pool_.reset();
            on_pool_advance_ = nullptr;
            on_pool_retire_all_ = nullptr;
            on_pool_retire_batch_ = nullptr;
            on_pool_generation_ = nullptr;
            device_.reset();
            initialized_ = false;
        }

        // 是否已初始化
        bool is_initialized() const { return initialized_; }

        // 调试日志开关（默认关：训练路径零日志；诊断排障时可打开）。
        // 实例级成员：恒 false 起步、无环境变量通道，运行期直接赋 true 才生效；
        // 旁路登记见 docs/开发手册/rhi/debug/README.md 统一映射表。
        bool enable_debug_log = false;

        // DX3：批内 UAV barrier 缩窄开关（默认开）。
        // 开 = 策略1+3：仅对「批内已写脏 ∩ 本 dispatch 绑定」的去重 buffer
        //              在 dispatch 前插 barrier；写过的集合进 dirty，批尾清。
        // 关 = 旧行为：本 dispatch 全部 bound storage（去重后）在 dispatch 后插 barrier。
        // 正确性优先：任一路径都不引入跨 dispatch 读写序错误；可运行时置 false 回退。
        bool enable_batch_uav_barrier_narrowing = true;

        // ==================== 命令批处理（Task 10） ====================
        // 将 GL compute dispatch 从「每算子提交+同步」改为「批次录制 + 批尾统一同步」：
        //   - begin_batch()：创建 command_recorder 进入批次录制模式
        //   - dispatch()    ：批内仅录制（bind/dispatch/uav_barrier 快照到批次），不 submit_and_wait
        //   - end_batch_submit()：提交批次到 command_queue，队列消费线程执行后批尾一次同步
        //                        （GL 后端 = 单次 glFinish），并触发缓冲池退役联动
        //   - flush_batch_if_active()：批内临时同步——提交并执行已录制命令后继续录制，
        //                        供「批内 CPU 读回」（download_tensor 等）强制在批次边界执行
        // 无 begin_batch 时 dispatch() 保持旧语义（立即执行 + submit_and_wait），
        // 兼容 UI/单算子路径。

        // 进入批次录制模式（创建 command_recorder；重复调用仅告警不重置）
        // T5：批状态按帧多槽——本线程当前槽（TLS，默认 0 号 = V1/训练旧单槽）。
        void begin_batch() {
            ensure_slots();
            frame_slot& s = *active_slot();
            std::lock_guard<std::mutex> lk(s.m);
            if (s.deferred_pending) {
                // T2-A 安全规则：延迟提交未 wait 前禁止开新批——待等项持有上一批的
                // 命令缓冲（DX12 分配器保活）与批尾退役/描述符缓存决策，新批录制会把
                // 两批的批尾账本拆到两个 wait 上（跨批流水语义留给 T13 专项分析后再放宽）
                print(MES::_err, "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝");
                return;
            }
            if (s.batch_active) {
                print(MES::_war, "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略");
                return;
            }
            if (!command_pool_) {
                print(MES::_err, "<ComputeDispatcher> 命令池未就绪，无法开始批次录制");
                return;
            }
            s.batch_active = true;
            // 新批起点：上一批（或批外单算子路径）已 submit_and_wait 全量同步，
            // 批内写脏集合从空开始，避免跨批陈旧 dirty 导致误判「已写」
            s.dirty.clear();
            // V4：上一批命令已全部消费（其 lambda 持 ctx 引用已释放），释放共享快照上下文
            s.ctx.reset();
            s.recorder.begin();
            s.cmd_buffer = command_pool_->create_command_buffer();
            // DX12: 命令缓冲区必须 begin() 进入录制状态才能记录 Dispatch 等命令；
            // GL: begin() 立即排空 GL 错误队列（触达 GL），故跨线程时投递到执行线程
            if (s.cmd_buffer) {
                command_buffer* cb = s.cmd_buffer.get();
                cb->run_on_submit_executor([cb] { cb->begin(); });
            }
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<ComputeDispatcher> 开始批次录制");
#endif
        }

        // 是否处于批次录制模式（读回类操作须先强制批次边界同步）
        // T5：读当前线程槽；无锁 bool 读（诊断/门禁用途，槽内状态变更由槽互斥保护）
        bool is_batching() const {
            ensure_slots();
            return active_slot()->batch_active.load(std::memory_order_acquire);
        }

        // 批内临时同步：提交并执行已录制命令（批尾一次同步），随后继续录制
        // 用于批内 CPU 读回需求（download_tensor/update_tensor 等）：读回前必须
        // 保证此前录制的 GPU 计算已执行完毕，否则读回数据为过期值
        void flush_batch_if_active() {
            if (!is_batching()) return;
            end_batch_submit_internal(true);
        }

        // 提交批次并统一等待（批尾一次同步 + 缓冲池退役）
        // 批内算子间依赖由 uav_barrier 解决，无 CPU 介入
        compute_result end_batch_submit() {
            return end_batch_submit_internal(false);
        }

        // ===== T2-A：批尾延迟等待（提交不等待 + 显式 wait）=====
        // 为 T5（批尾同步收窄）与 T13（亚批流水）铺路的基建 API；本轮不接线训练路径。
        //
        // end_batch_submit_deferred：提交本批但不阻塞等 GPU，返回可等待句柄。
        //   与 end_batch_submit 的差异仅在「等待时机」：命令执行、dirty 清理、批次状态
        //   复位、结果语义完全一致；唯独缓冲池退役与描述符缓存 clear/keep 决策推迟到
        //   wait_deferred（GPU 未确认完成前缓冲不得放行复用）。
        // wait_deferred(token)：阻塞至该提交完成，随后执行被推迟的批尾退役账本。
        //   token 于成功时一次性消费：成功后二次 wait / 未注册 token → 明确失败（不静默）；
        //   超时/失败不消费——待等项保留、可原 token 重试（两后端一致：GL 保留 sync
        //   对象、DX12 fence 值重复等待天然有效）。
        // 安全约束：延迟提交未 wait 前 begin_batch 被拒绝（见 begin_batch 内注释）；
        //   提交后未 wait 前不得读回本批输出（与旧批「end 返回即已同步」不同，调用方责任）。
        //   T15 修复：pending 期间 s.ctx 保活批内各 entry.set（shared_ptr）直至 wait 成功，
        //   描述符缓存按旧纪元/容量清空不会释放或复用这些 set 的共享 slab 槽位；非批单算子
        //   dispatch 仍允许（其 submit_and_wait 等待整个队列，P2-3），缓存清理只丢缓存引用。
        // 失败路径：end 返回失败时 token=k_deferred_invalid_token，内部已自动补齐等待
        //   （不留悬挂待等项），调用方拿到失败结果即可丢弃、无须 wait。
        deferred_submit_result end_batch_submit_deferred() {
            deferred_submit_result out;
            out.result = end_batch_submit_internal(false, &out.token);
            if (!out.result.success) {
                // 失败路径：不给调用方留下句柄契约（结果已失败 ⇒ 无须 wait）；
                // 若延迟分支已登记待等项则内部立即补齐等待，不留悬挂状态
                frame_slot& s = *active_slot();
                std::lock_guard<std::mutex> lk(s.m);
                if (s.deferred_pending) wait_deferred_locked(s, out.token);
                out.token = k_deferred_invalid_token;
            }
            return out;
        }

        // 阻塞等待延迟提交（token 见 end_batch_submit_deferred 契约）
        // T5：待等项按帧多槽——校验与等待都在当前线程槽上做
        compute_result wait_deferred(uint64_t token) {
            compute_result result;
            if (token == k_deferred_invalid_token) {
                result.error_message = "wait_deferred: 无效 token（0）——提交失败或未调用 end_batch_submit_deferred";
                print(MES::_err, "<ComputeDispatcher> {}", result.error_message);
                return result;
            }
            frame_slot& s = *active_slot();
            std::lock_guard<std::mutex> lk(s.m);
            if (!s.deferred_pending) {
                if (token == k_deferred_completed_token) {
                    result.success = true;  // 无 GPU 工作可等（未开批/空批/同步兜底）
                    return result;
                }
                result.error_message = "wait_deferred: token 未注册或已被消费（一次性句柄）";
                print(MES::_err, "<ComputeDispatcher> {}", result.error_message);
                return result;
            }
            if (token != s.deferred_token) {
                result.error_message = "wait_deferred: token 与当前待等项不匹配（过期或伪造句柄）";
                print(MES::_err, "<ComputeDispatcher> {}", result.error_message);
                return result;
            }
            result.success = wait_deferred_locked(s, token);
            if (!result.success) {
                result.error_message = "wait_deferred: 等待 GPU 完成失败";
            }
            return result;
        }

        // 是否存在未等待的延迟提交（begin_batch 会被拒绝；诊断/测试用）
        bool is_deferred_pending() const {
            ensure_slots();
            return active_slot()->deferred_pending.load(std::memory_order_acquire);
        }

        // 当前待等句柄（无待等项返回 k_deferred_completed_token）
        uint64_t deferred_token() const {
            ensure_slots();
            frame_slot& s = *active_slot();
            return s.deferred_pending.load(std::memory_order_acquire)
                ? s.deferred_token.load(std::memory_order_relaxed)
                : k_deferred_completed_token;
        }

        // 与显存缓冲池退役联动（由 AI 侧 dispatcher 在 initialize 时 wiring）：
        //   advance  : 每次 GPU 提交完成（单算子 submit_and_wait 或批尾同步）后推进提交序号
        //   retire_all : 单算子同步后退役全部（当前序号全量确认）
        //   retire_batch: 批尾同步后退役本批（序号-1 及以前）；返回本次实际退役数
        //                （0 = 无退役 ⇒ 池未放行复用、句柄未因本次 retire 失效 ⇒ P2-1 可保留描述符缓存）
        //   generation_query（可选，T7 P1-1）: 查询缓冲池纪元（rhi::buffer_pool::generation()），
        //                池每次物理驱逐（delete 空闲缓冲）递增；描述符缓存完整键与指纹
        //                混入该值 ⇒ 兄弟调度器共池时，任一端物理驱逐后另一端缓存条目
        //                一律 miss 重建，消除「缓存持悬垂资源地址、同址同桶复用假命中」
        //                窗口。未接线视作恒 0（旧行为：无按纪元失效）。
        void set_pool_linkage(std::function<void()> advance,
                              std::function<void()> retire_all,
                              std::function<size_t()> retire_batch,
                              std::function<uint64_t()> generation_query = {}) {
            on_pool_advance_ = std::move(advance);
            on_pool_retire_all_ = std::move(retire_all);
            on_pool_retire_batch_ = std::move(retire_batch);
            on_pool_generation_ = std::move(generation_query);
            // 每批提交推进提交序号（command_queue → buffer_pool 联动）。
            // T5：回调下发到全部槽（每槽独立 command_queue），后续新槽在
            // ensure_slots 创建时自动带上当前回调。
            ensure_slots();
            std::lock_guard<std::mutex> slk(slots_mutex_);
            for (auto& sp : slots_) {
                if (sp) sp->queue.set_batch_submit_callback(on_pool_advance_);
            }
        }

        // 设置计算着色器源码
        bool set_shader(const compute_shader_config& config) {
            if (!device_) {
                print(MES::_err, "<ComputeDispatcher> 设备未初始化");
                return false;
            }

            // T5：绑定态在本线程（bs()），共享着色器缓存整段串行化——多帧并发
            // set_shader 的「查缓存/编译/插入」必须原子，命中路径也不得与插入并发
            auto& B = bs();
            std::lock_guard<std::mutex> cache_lk(cache_mutex_);

            // V7：源码头固定长度栈缓冲（与旧 substr(0,32) 逐字节一致，零堆分配）
            char src_head[32];
            const size_t head_len = config.shader_source.size() < 32
                ? config.shader_source.size() : 32;
            std::memcpy(src_head, config.shader_source.data(), head_len);

            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] set_shader entry: name='{}', src_first32='{}'",
                      config.name.empty() ? "(unnamed)" : config.name,
                      std::string(src_head, head_len));
            }

            // ========== 着色器缓存检查（先查缓存，命中路径不全量复制 config） ==========
            std::string cache_key = config.name.empty()
                ? std::string(src_head, head_len)
                : config.name;
            auto it = shader_cache_.find(cache_key);
            if (it != shader_cache_.end() && it->second.is_valid) {
                // V7 热路径：只更新轻量字段（名/入口/本地组/推常量），跳过着色器源码
                // 的 KB 级全量复制；全量复制只发生在缓存未命中（编译新管线）时。
                // 成员 shader_config_.shader_source 不再被读取（描述符缓存键改由
                // shader_cache_key_ 承载），命中路径保持其旧值不影响语义。
                B.shader_config_.entry_point = config.entry_point;
                B.shader_config_.local_size_x = config.local_size_x;
                B.shader_config_.local_size_y = config.local_size_y;
                B.shader_config_.local_size_z = config.local_size_z;
                B.shader_config_.name = config.name;
                B.shader_config_.push_constants = config.push_constants;
                B.push_constant_data_ = config.push_constants;
                B.shader_cache_key_.assign(cache_key);
                // 缓存命中，直接使用缓存的管线（不移动所有权）
                B.shader_ = it->second.shader;
                // 临时借用指针用于后续操作
                B.layout_ptr_ = it->second.layout.get();
                B.pipeline_ptr_ = it->second.pipeline.get();
#if DSWY_RHI_DEBUG_ENABLE
                print(MES::_log, "<ComputeDispatcher> 着色器缓存命中: " + cache_key);
#endif
                return true;
            }

            // 缓存未命中：全量复制 config（含源码）并编译新管线
            B.shader_config_ = config;
            B.push_constant_data_ = config.push_constants;
            B.shader_cache_key_.assign(cache_key);
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key);
#endif

            // 创建着色器（unique_ptr -> shared_ptr）
            // 【P6-B R1】name 经 thread_local 提示传给后端（create_shader 公有虚接口
            // 不含 name）：dx12_shader 据 _fp16_native 标记选 DXC 分支；GL 后端忽略。
            // guard 保证异常路径也清空提示（不留跨着色器污染）。
            rhi::shader_name_hint_guard _name_hint(config.name);
            // 着色器编译触达后端（GL 编译/链接在执行线程上做）；name 提示为线程局部，
            // 跨线程投递后执行线程读不到——GL 后端本就忽略该提示，DX12 无执行线程概念
            std::unique_ptr<shader> shader_unique;
            device_->run_on_submit_executor([&] {
                shader_unique = device_->create_shader(config.shader_source, config.entry_point);
            });
            if (!shader_unique) {
#if DSWY_RHI_DEBUG_ENABLE
                print(MES::_err, "<ComputeDispatcher> 创建计算着色器失败");
#endif
                return false;
            }
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] create_shader OK, ptr={}",
                      reinterpret_cast<uintptr_t>(shader_unique.get()));
            }
            B.shader_ = unique_to_shared(std::move(shader_unique));

            // 创建管线布局
            B.layout_ = device_->create_pipeline_layout();
            if (!B.layout_) {
                print(MES::_err, "<ComputeDispatcher> 创建管线布局失败");
                return false;
            }
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] create_pipeline_layout OK, ptr={}",
                      reinterpret_cast<uintptr_t>(B.layout_.get()));
            }

            // 创建计算管线（触达后端：跨线程时投递到执行线程；结果回填本线程绑定态）
            std::unique_ptr<compute_pipeline> pipeline_unique;
            device_->run_on_submit_executor([&] {
                pipeline_unique = device_->create_compute_pipeline(B.shader_.get(), B.layout_.get());
            });
            B.pipeline_ = std::move(pipeline_unique);
            if (!B.pipeline_) {
                print(MES::_err, "<ComputeDispatcher> 创建计算管线失败");
                return false;
            }
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] create_compute_pipeline OK, ptr={}",
                      reinterpret_cast<uintptr_t>(B.pipeline_.get()));
            }

            // 存入缓存
            shader_cache_entry entry;
            entry.shader = B.shader_;
            entry.layout = std::move(B.layout_);
            entry.pipeline = std::move(B.pipeline_);
            entry.is_valid = true;
            shader_cache_[cache_key] = std::move(entry);

            // 设置指针（缓存已保存，这里用缓存的指针）
            B.layout_ptr_ = shader_cache_[cache_key].layout.get();
            B.pipeline_ptr_ = shader_cache_[cache_key].pipeline.get();

            return true;
        }

        // 设置计算着色器源码（便捷版本 - 字符串）
        bool set_shader_source(const std::string& source,
                                const std::string& entry_point = "main") {
            compute_shader_config config;
            config.shader_source = source;
            config.entry_point = entry_point;
            return set_shader(config);
        }

        // 绑定描述符集
        void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) {
            auto& B = bs();
            if (B.layout_) {
                B.layout_->bind_descriptor_set(set, set_index);
                if (enable_debug_log) {
                    print(MES::_log, "<ComputeDispatcher> 绑定描述符集: index=" + std::to_string(set_index));
                }
            }
        }

        // 创建并绑定描述符集
        // 【Task 9 优化】延迟分配：此处仅记录布局绑定，实际 set 的分配与逐 buffer write
        // 延迟到 dispatch 前的 ensure_descriptor_set() 执行——此时才能得知完整的资源指纹，
        // 相同 (shader 名 + 资源集合) 组合复用缓存 set，跳过逐 buffer write
        // T5：绑定态按线程（bs()），多帧并发各自的绑定序列互不干扰
        bool create_and_bind_descriptor_set(const std::vector<descriptor_binding>& bindings) {
            if (!descriptor_pool_) {
#if DSWY_RHI_DEBUG_ENABLE
                print(MES::_err, "<ComputeDispatcher> 描述符池未就绪");
#endif
                return false;
            }

            auto& B = bs();
            B.current_bindings_ = bindings;
            B.pending_writes_.clear();
            B.bound_storage_buffers_.clear();
            B.bound_storage_buffer_owners_.clear();
            B.descriptor_set_pending_ = true;
            return true;
        }

        // 绑定缓冲区到指定绑定点（unique_ptr 版本，独占所有权）
        // raw=true：DX12 建 raw UAV（RWByteAddressBuffer 字节寻址）；GL 忽略
        void bind_buffer(uint32_t binding, std::unique_ptr<buffer>* buffer,
                        descriptor_type type = descriptor_type::storage_buffer,
                        bool raw = false) {
            auto& B = bs();
            if (!B.descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区");
                return;
            }

            // 写入累积到 pending_writes_，dispatch 前统一写入（或命中缓存直接复用 set）
            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = buffer;
            write.raw = raw;
            B.pending_writes_.push_back(write);

            // 记录 storage buffer，dispatch 后需要 UAV barrier 保证写可见
            if (type == descriptor_type::storage_buffer && buffer && *buffer) {
                B.bound_storage_buffers_.push_back(buffer->get());
            }

            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> 绑定缓冲区: binding=" + std::to_string(binding));
            }
        }

        // 绑定缓冲区到指定绑定点（shared_ptr 版本，共享所有权）
        // 用于 forward/backward 共用 GPU buffer 的场景，避免 CPU↔GPU 双重传输
        // raw=true：DX12 建 raw UAV（RWByteAddressBuffer 字节寻址）；GL 忽略
        void bind_buffer(uint32_t binding, std::shared_ptr<buffer>* buffer,
                        descriptor_type type = descriptor_type::storage_buffer,
                        bool raw = false) {
            auto& B = bs();
            if (!B.descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区");
                return;
            }

            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = buffer;
            write.raw = raw;
            B.pending_writes_.push_back(write);

            // 记录 storage buffer，dispatch 后需要 UAV barrier 保证写可见
            if (type == descriptor_type::storage_buffer && buffer && *buffer) {
                B.bound_storage_buffers_.push_back(buffer->get());
                // 保活 shared 绑定：批处理延迟执行时该缓冲对象可能已被调用方释放
                B.bound_storage_buffer_owners_.push_back(*buffer);
            }

            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> 绑定缓冲区(shared): binding=" + std::to_string(binding));
            }
        }

        // 绑定纹理到指定绑定点
        void bind_texture(uint32_t binding, std::unique_ptr<texture>* texture,
                         std::unique_ptr<sampler>* sampler = nullptr,
                         descriptor_type type = descriptor_type::combined_image_sampler) {
            auto& B = bs();
            if (!B.descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理");
                return;
            }

            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = texture;
            B.pending_writes_.push_back(write);

            if (sampler && type == descriptor_type::combined_image_sampler) {
                descriptor_write sampler_write;
                sampler_write.type = descriptor_type::combined_image_sampler;
                sampler_write.binding = binding;
                sampler_write.array_element = 0;
                sampler_write.resource = sampler;
                B.pending_writes_.push_back(sampler_write);
            }

            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> 绑定纹理: binding=" + std::to_string(binding));
            }
        }

        // 绑定存储图像
        void bind_storage_image(uint32_t binding, std::unique_ptr<texture>* texture) {
            bind_texture(binding, texture, nullptr, descriptor_type::storage_image);
        }

        // 获取当前描述符集（T5：本线程绑定态）
        descriptor_set* get_descriptor_set() const {
            return bs().descriptor_set_.get();
        }

        // 设置 uniform 整数（用于 push constant 或直接设置到着色器）
        void set_uniform_int(const std::string& name, int value) {
            bs().uniform_ints_[name] = value;
        }

        // 设置 uniform 浮点数
        void set_uniform_float(const std::string& name, float value) {
            bs().uniform_floats_[name] = value;
        }

        // 设置 push constants（直接设置数据）
        void set_push_constants(const std::vector<uint32_t>& data) {
            bs().push_constant_data_ = data;
        }

        // 调度计算着色器
        compute_result dispatch(const compute_dispatch_dims& dims) {
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] entering dispatch: groups=({},{},{})",
                      dims.group_count_x, dims.group_count_y, dims.group_count_z);
            }
            compute_result result;

            // T5：绑定态取本线程（bs()）；管线/布局借用指针同前
            auto& B = bs();
            compute_pipeline* pipeline_to_use = B.pipeline_ptr_ ? B.pipeline_ptr_ : B.pipeline_.get();
            pipeline_layout* layout_to_use = B.layout_ptr_ ? B.layout_ptr_ : B.layout_.get();

            if (!initialized_ || !pipeline_to_use) {
                result.error_message = "调度器未就绪";
                return result;
            }

            // 延迟刷新描述符集：按 (shader 名 + 资源指纹) 查缓存，命中复用 set，未命中新建
            ensure_descriptor_set();
            if (!B.descriptor_set_) {
                result.error_message = "描述符集未就绪";
                return result;
            }

            // 诊断：检查 push constants 数量与根签名声明是否一致（仅调试日志开启时打印）
            if (enable_debug_log && !B.push_constant_data_.empty()) {
                std::string pc_vals;
                for (size_t i = 0; i < B.push_constant_data_.size(); ++i) {
                    if (i > 0) pc_vals += ",";
                    pc_vals += std::to_string(B.push_constant_data_[i]);
                }
                print(MES::_log, "<ComputeDispatcher> [" + B.shader_config_.name +
                      "] 推常量数=" + std::to_string(B.push_constant_data_.size()) +
                      " 值=[" + pc_vals + "]" +
                      " 本地组=(" + std::to_string(B.shader_config_.local_size_x) + "," +
                      std::to_string(B.shader_config_.local_size_y) + "," +
                      std::to_string(B.shader_config_.local_size_z) + ")" +
                      " 调度组=(" + std::to_string(dims.group_count_x) + "," +
                      std::to_string(dims.group_count_y) + "," +
                      std::to_string(dims.group_count_z) + ")");
            }

            try {
                // ========== 批次录制模式（Task 10）：仅录制，不执行/不同步 ==========
                // T5：批状态按帧多槽（active_slot()=本线程槽，默认 0 号即旧单槽语义）
                frame_slot& slot = *active_slot();
                if (t15_cs_prof::enabled()) t15_cs_prof::add(t15_cs_prof::c().dispatch_calls, 1);
                if (slot.batch_active.load(std::memory_order_acquire)) {
                    if (record_batch_dispatch(slot, pipeline_to_use, layout_to_use, dims)) {
                        result.success = true;
                        return result;
                    }
                    // 录制间隙批被结束（跨线程 flush/end）：落到非批路径重做，安全优先
                }

                auto cmd_buffer = command_pool_->create_command_buffer();
                if (enable_debug_log) {
                    print(MES::_log, "<ComputeDispatcher> [DIAG] create_command_buffer OK, ptr={}",
                          reinterpret_cast<uintptr_t>(cmd_buffer.get()));
                }
                if (!cmd_buffer) {
                    result.error_message = "创建命令缓冲区失败";
                    return result;
                }

                // ===== GL 唯一执行线程：发射段整体投递 =====
                // begin（排空 GL 错误队列）→ 绑定/发射 → end → 批尾提交 → 错误取走与
                // 池账本，全部触达 GL 或读发射线程的线程局部状态，整段在执行线程上执行：
                // 调用线程阻塞等待，闭包按引用捕获且等待期间不改动这些对象。
                // T2-A B2：跨线程时批尾提交改为「发射 + 登记 fence」不等待，等待与
                // 错误取走之后的 CPU 账本提升到投递方；执行线程不再被 glFinish 阻塞。
                const bool cross_thread = cmd_buffer->has_submit_executor() &&
                                          !cmd_buffer->is_executor_thread();
                uint64_t single_token = k_deferred_invalid_token;
                bool single_submitted = false;
                const bool issue_ok = cmd_buffer->run_on_submit_executor([&]() {
                    cmd_buffer->begin();
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK");
                    }

                    // 诊断：检查关键对象是否有效（仅调试日志开启时打印）
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] 开始记录命令");
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] pipeline_to_use=" + 
                              std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use)));
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] layout_to_use=" + 
                              std::to_string(reinterpret_cast<uintptr_t>(layout_to_use)));
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] descriptor_set_=" + 
                              std::to_string(reinterpret_cast<uintptr_t>(B.descriptor_set_.get())));
                    }

                    // 统一路径：通过基类虚方法绑定
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline");
                    }
                    cmd_buffer->bind_compute_pipeline(pipeline_to_use, layout_to_use);
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK");
                    }

                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set");
                    }
                    cmd_buffer->bind_compute_descriptor_set(B.descriptor_set_.get(), 0);
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK");
                    }

                    if (!B.push_constant_data_.empty()) {
                        if (enable_debug_log) {
                            print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 set_compute_root_constants, 索引=1, 数量=" + 
                                  std::to_string(B.push_constant_data_.size()));
                        }
                        cmd_buffer->set_compute_root_constants(
                            1,
                            static_cast<uint32_t>(B.push_constant_data_.size()),
                            B.push_constant_data_.data());
                        if (enable_debug_log) {
                            print(MES::_log, "<ComputeDispatcher> [DIAG] set_compute_root_constants OK");
                        }
                    } else if (enable_debug_log) {
                        print(MES::_war, "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!");
                    }

                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 dispatch, 组数=(" + 
                              std::to_string(dims.group_count_x) + "," + 
                              std::to_string(dims.group_count_y) + "," + 
                              std::to_string(dims.group_count_z) + ")");
                    }
                    cmd_buffer->dispatch(dims.group_count_x, dims.group_count_y, dims.group_count_z);
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] dispatch OK, groups=({},{},{})",
                              dims.group_count_x, dims.group_count_y, dims.group_count_z);
                    }

                    // 对 storage buffer 插入 UAV barrier，确保后续读回能看到写入结果
                    // 注意：必须在 end() 之前添加，否则 barrier 不会被录制到命令列表
                    for (auto* buf : B.bound_storage_buffers_) {
                        if (buf) {
                            cmd_buffer->uav_barrier(*buf);
                        }
                    }

                    cmd_buffer->end();
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK");
                    }

                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] calling submit_and_wait...");
                    }
                    // R5：单算子同步（非批录制路径的 submit_and_wait / 拆批）记 batch_tail
                    bool submitted_ok = false;
                    if (cross_thread) {
                        // 执行线程只登记 fence，等待提升到投递方
                        submitted_ok = cmd_buffer->submit_and_register_fence(single_token);
                    } else {
                        fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                        submitted_ok = cmd_buffer->submit_and_wait();
                    }
                    single_submitted = submitted_ok;
                    result.success = submitted_ok;
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}",
                              result.success ? "true" : "false");
                    }
                    if (!result.success) {
                        result.error_message = "GPU提交并等待失败";
                    } else {
                        // 取走后端（GL）记录的错误细节：dispatch 组数越界 / 描述符绑定失败等
                        // 在此回填到 result.error_message（后端无记录时保持原成功语义不变）
                        // T2-A B2：错误取走必须与发射同线程，故留在闭包内；跨线程时
                        // fence 等待与池账本提升到投递方（见下方 issue_ok 之后）。
                        std::string backend_error = cmd_buffer->take_last_error();
                        if (!backend_error.empty()) {
                            result.success = false;
                            result.error_message = backend_error;
                            print(MES::_err, "<ComputeDispatcher> " + result.error_message);
                        } else if (!cross_thread) {
                            // 同线程/无执行线程：旧路径原样在此完成池账本
                            if (on_pool_advance_) on_pool_advance_();
                            if (on_pool_retire_all_) on_pool_retire_all_();
                        }
                    }
                });
                if (!issue_ok) {
                    result.error_message = "命令发射失败（执行线程投递失败或任务异常）";
                    print(MES::_err, "<ComputeDispatcher> " + result.error_message);
                    return result;
                }
                if (cross_thread && single_submitted) {
                    // T2-A B2：投递方等 fence 完成；执行线程空闲轮询推进，不再被
                    // glFinish 阻塞。R5：批尾等待记 batch_tail。
                    fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                    const bool waited = cmd_buffer->wait_fence_token(single_token);
                    if (!waited) {
                        result.success = false;
                        result.error_message = "GPU fence 等待失败或超时";
                    } else if (result.success) {
                        // 同步完成后才推进提交序号并全量退役（与同线程路径同位）
                        if (on_pool_advance_) on_pool_advance_();
                        if (on_pool_retire_all_) on_pool_retire_all_();
                    }
                }

                // 单算子路径统一失效描述符集缓存：
                // 缓存 set 内保存的是资源裸指针（gl_buffer*），其持有者（GpuTensor/调用方）在本算子
                // 返回后即释放缓冲（glDeleteBuffers）。若不清除缓存，后续 dispatch 因分配器复用了相同
                // 对象地址而命中旧 set，glBindBufferBase 将绑定已销毁的缓冲对象 → GL_INVALID_OPERATION(0x1282)。
                // 与批处理路径（end_batch_submit 内 descriptor_set_cache_.clear()）的语义保持一致：
                // 在任何 CPU 可能释放被引用缓冲的同步点之后，缓存一律失效。
                {
                    std::lock_guard<std::mutex> cklk(cache_mutex_);
                    descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
                }
                // T5：本线程绑定态的缓冲强引用在「已提交+已等待」后即无须保活——
                // 立即清空，保证绑定态不把缓冲/缓冲池生存期拖到 thread_local 析构点。
                // （bound_storage_buffers_ 是裸指针集合、不延长生存期，保持不动以维持
                //   「不重复 create_and_bind 时屏障目标仍可见」的既有语义）
                B.bound_storage_buffer_owners_.clear();

            } catch (const std::exception& e) {
                result.error_message = std::string("调度异常: ") + e.what();
                print(MES::_err, "<ComputeDispatcher> " + result.error_message);
            }

            return result;
        }

        // 便捷调度（指定全局尺寸和本地工作组大小）
        compute_result dispatch_global(uint32_t global_x, uint32_t global_y = 1, uint32_t global_z = 1) {
            // 观测：累计 dispatch 调用次数（含失败，用于诊断 GPU 是否真实分发）
            dispatch_count_.fetch_add(1);
            auto dims = compute_dispatch_dims::from_global(
                global_x, bs().shader_config_.local_size_x,
                global_y, bs().shader_config_.local_size_y,
                global_z, bs().shader_config_.local_size_z
            );
            auto res = dispatch(dims);
            if (res.success) dispatch_success_.fetch_add(1);
            return res;
        }

        // 创建缓冲区（辅助方法）
        std::unique_ptr<buffer> create_buffer(size_t size, buffer_type type,
                                                buffer_usage usage, memory_property props) {
            if (!device_) return nullptr;
            std::unique_ptr<buffer> out;
            device_->run_on_submit_executor([&] {
                out = device_->create_buffer(size, type, usage, props);
            });
            return out;
        }

        // 创建纹理（辅助方法）
        std::unique_ptr<texture> create_texture(texture_type type, texture_format format,
                                                  extents3d extents, uint32_t mips = 1,
                                                  uint32_t layers = 1, texture_usage usage = texture_usage::storage) {
            if (!device_) return nullptr;
            std::unique_ptr<texture> out;
            device_->run_on_submit_executor([&] {
                out = device_->create_texture(type, format, extents, mips, layers, usage);
            });
            return out;
        }

        // 获取设备
        std::shared_ptr<device> get_device() const { return device_; }

        // 获取计算管线（T5：本线程绑定态）
        std::unique_ptr<compute_pipeline>& get_pipeline() { return bs().pipeline_; }

        // 获取管线布局
        std::unique_ptr<pipeline_layout>& get_layout() { return bs().layout_; }

        // 清理着色器缓存
        void clear_shader_cache() {
            std::lock_guard<std::mutex> cklk(cache_mutex_);
            shader_cache_.clear();
            // 着色器重建后旧描述符集可能指向旧管线资源，一并失效
            descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
            bs().descriptor_set_.reset();
        }

        // 获取缓存大小
        size_t get_shader_cache_size() const {
            std::lock_guard<std::mutex> cklk(cache_mutex_);
            return shader_cache_.size();
        }

    private:
        // 着色器缓存条目
        struct shader_cache_entry {
            std::shared_ptr<shader> shader;
            std::unique_ptr<pipeline_layout> layout;
            std::unique_ptr<compute_pipeline> pipeline;
            bool is_valid = false;
        };

        // 将 unique_ptr 转换为 shared_ptr 的辅助函数
        template<typename T>
        std::shared_ptr<T> unique_to_shared(std::unique_ptr<T>&& ptr) {
            return std::shared_ptr<T>(ptr.release());
        }

        class descriptor_set_layout_impl : public descriptor_set_layout {
        public:
            descriptor_set_layout_impl(const descriptor_set_layout_create_info& info)
                : m_info(info) {}
            const descriptor_set_layout_create_info& get_create_info() const override {
                return m_info;
            }
        private:
            descriptor_set_layout_create_info m_info;
        };

        // ==================== 描述符集缓存（Task 9 / V5 指纹化） ====================
        // 按 (shader 键 + 资源指纹 + 池纪元) 复用已创建的 descriptor_set：相同组合的
        // 后续 dispatch 直接复用 set（跳过逐 buffer write 与分配）。
        // 生命周期安全：缓存 set 内保存的是资源指针，仅在 dispatch 时被解引用——此时调用方
        // 必然持有对应 buffer/texture 的活引用（shared_ptr/unique_ptr 存活于调用栈），
        // 池化缓冲被回收复用（代次变化）后，GL 按对象句柄绑定，内容更新无需重建 set
        // （GL 池不推进纪元，generation 恒 0，行为与改前一致）；
        // 【T7 P1-1】DX12 池物理驱逐（LRU/总数超限/OOM 救援 delete）会推进池纪元：
        // 兄弟调度器（AI 兼容层 forward/backward 双调度器共池）的缓存条目可能持悬垂
        // 资源地址，同址同桶复用时假命中 ⇒ 绑定悬垂 VA。故完整键与指纹混入当前池
        // generation（经 set_pool_linkage 的 generation 回调查询），纪元不一致即 miss
        // 重建。缓存容量有上限，超限整体清空，避免无界增长。
        //
        // 【V5】查找分两层：
        //   1) 64 位 FNV-1a 指纹（按 binding 序 + 池纪元，零 string 构造）——unordered_map 桶定位；
        //   2) 桶内完整键二次比对——逐字段（含身份增强 discriminant + 池纪元）全等才允许复用。
        // 指纹混「地址级字段 + 池纪元」：地址复用场景下新旧资源指纹可能相同（正是旧
        // 裸指针键的错命中隐患），完整键的 discriminant（buffer 字节数 / texture
        // 原生句柄）+ 池纪元负责把它拦下（纪元入指纹只为快速 miss，完整键比对才是
        // 正确性兜底——FORCE 注入收敛同桶时仍按纪元拒绝）。反证注入：RHI_DESC_CACHE_FORCE_HASH_COLLISION=1
        // 强制全部指纹恒同 + RHI_DESC_CACHE_NO_BUCKET_COMPARE=1 跳过二次比对可复现错命中。
        struct descriptor_write_key {
            uint32_t binding = 0;
            descriptor_type type = descriptor_type::storage_buffer;
            uint32_t array_element = 0;
            bool raw = false;
            uintptr_t resource = 0;        // 指纹字段：资源对象地址
            uintptr_t discriminant = 0;    // 完整键字段（不入指纹）：buffer→字节数 / texture→原生句柄
        };
        struct descriptor_cache_key {
            std::string shader_id;                          // shader 缓存键（name 或源码头）
            std::vector<descriptor_binding> bindings;       // 布局绑定快照（按 binding 序）
            std::vector<descriptor_write_key> writes;       // 资源写入快照（按 binding 全序）
            uint64_t pool_generation = 0;                   // 池纪元快照（P1-1）：插入时池纪元，查找期不一致即 miss
        };
        struct descriptor_set_cache_entry {
            descriptor_cache_key key;                       // 完整键快照（插入时一次，V5 桶内二次比对）
            std::shared_ptr<descriptor_set_layout> layout;  // 布局对象需与 set 同生命周期（DX12 依赖布局计数）
            std::shared_ptr<descriptor_set> set;
        };
        // T15：描述符缓存容量——DSWY_RHI_DESC_CACHE_LARGE 缺省开（4096）；精确 "0" 回退旧 256。
        // 打点结论：训练每 epoch 有 ~900 个不重复 (shader, 绑定内容) 组合，旧容量 256 导致
        // 每 epoch 多次整表清空 + 重建（清空销毁 256 个 set/堆约 34ms，重建约 0.28ms/个）。
        size_t descriptor_cache_capacity() const {
            std::string v;
            const bool large = !(dswy::debug::env_on(DSWY_RHI_DESC_CACHE_LARGE, v) && v == "0");
            // 仅 DX12 启用大容量（GL 描述符集持有缓冲 shared_ptr，扩大保留会延长 GL 缓冲
            // 生命周期；GL 保持旧 256 容量不变）。
            if (large && device_ && device_->get_backend_type() == backend_type::directx12) return 4096u;
            return 256u;
        }
        // 指纹全序的栈上索引上限（典型 binding 数 ≤16；超限退堆，仅罕见路径分配）
        static constexpr size_t k_key_stack_items = 64;
        // 反证注入下的强制指纹值（FORCE=1 时所有键收敛到此桶）
        static constexpr uint64_t k_forced_fingerprint = 0xC0111510C0111510ull;

        // ==================== 命令批处理内部实现（Task 10） ====================

        // 【V4】每批一次分配的共享快照上下文：命令体只存「上下文句柄 + 条目索引」。
        // 旧实现把 pc/barrier 目标/保活 owners 各 vector 按值捕获进每条命令的
        // lambda（每 dispatch 至少 3 次 vector 深拷贝 + std::function 堆分配，
        // 出队还要整批深拷贝一次）；现改为录制时一次性 move 进 entries，
        // 后续命令零快照拷贝（shared_ptr 句柄按条引用同一批上下文保活）。
        struct batch_dispatch_entry {
            compute_pipeline* pipeline = nullptr;      // 管线裸指针（shader_cache_ 持活至调度器销毁）
            pipeline_layout* layout = nullptr;         // 布局裸指针（同上）
            std::shared_ptr<descriptor_set> set;       // 描述符集保活（批尾执行时绑定）
            std::vector<uint32_t> pc;                  // push constant 快照
            compute_dispatch_dims dims;                // 调度维度快照
            std::vector<buffer*> barrier_buffers;      // 已去重的屏障目标（录制序去重，T1 同思路）
            std::vector<std::shared_ptr<buffer>> barrier_owners; // 生命周期保活至本批执行完
            bool narrow = true;                        // 屏障缩窄开关快照（回退语义不变）
        };
        struct batch_dispatch_context {
            std::vector<batch_dispatch_entry> entries; // 每批（每录制段）一次分配
        };

        // 批内录制单次 dispatch：快照管线/布局/描述符集/推常量/调度维度/屏障目标，
        // 以 command_recorder 的 custom 命令入队（lambda 持有资源快照，执行延迟到批尾）。
        // 执行时与单算子路径一致（bind pipeline → bind set → 常量 → dispatch → barrier
        // 或缩窄时 barrier 在 dispatch 前），仅少一次 submit_and_wait；批尾统一同步一次。
        // 注意：描述符集在录制时创建/复用（缓冲指针快照进 set），批尾执行时绑定——
        // 池化缓冲退役规则保证批内不复用未执行缓冲，set 内快照的 GL 句柄始终有效。
        //
        // DX3 缩窄（策略1 dirty + 策略3 去重，安全第一）：
        //   · RHI 的 storage_buffer 绑定无 READ_ONLY/UAV 区分（descriptor_type 仅
        //     storage_buffer / uniform_buffer；uniform 本就不进 bound 列表）⇒ 策略2
        //     不可用：不能按 descriptor flags 只 barrier UAV 路径。
        //   · 保守近似「凡 bound storage 皆可能写」⇒ 录制时维护 dirty_buffers_；
        //     本步只对 dirty∩current（按 buffer* 去重）插 barrier——「批内已写、
        //     本步又要读/写」才需要序同步。首用（批前仅 CPU 上传）无需批内 UAV
        //     barrier（上传/上一批 end 已全量同步）。批尾 flush/end 后清 dirty。
        //   · barrier 在 lambda 内 dispatch 之前：与旧「写后 barrier」等价——上一写者
        //     的 barrier 从其 lambda 尾移到本读者 lambda 首，仍夹在写与读之间。
        //   · 回退：enable_batch_uav_barrier_narrowing=false → 旧「全部 bound、
        //     dispatch 后」语义（仍做同 buffer 去重，避免无意义的连续重复 barrier）。
        // T5 多槽版：录制目标为显式传入的帧槽（s.m 内做，帧内多线程录制串行化），
        // 绑定态取本线程 bs()，执行闭包按帧绑定 s.cmd_buffer（不再读 this 单槽）。
        // @return false = 录制间隙批被跨线程结束（调用方回落非批路径，安全优先）
        bool record_batch_dispatch(frame_slot& s,
                                   compute_pipeline* pipeline_to_use,
                                   pipeline_layout* layout_to_use,
                                   const compute_dispatch_dims& dims) {
            t15_cs_prof::scope_timer __t15_rec(t15_cs_prof::enabled() ? &t15_cs_prof::c().record_ns : nullptr);
            if (t15_cs_prof::enabled()) t15_cs_prof::add(t15_cs_prof::c().record_calls, 1);
            std::lock_guard<std::mutex> lk(s.m);
            if (!s.batch_active.load(std::memory_order_acquire)) return false;
            auto& B = bs();
            // 资源快照：描述符集共享指针保活（后续 dispatch 可能替换 descriptor_set_）；
            // 管线/布局为裸指针——shader_cache_ 持有其所有权直至调度器销毁，批内安全
            std::shared_ptr<descriptor_set> set_snapshot = B.descriptor_set_;
            // 必须在录制时快照 bound_storage_buffers_：命令执行时绑定态
            // 已被后续 dispatch 的 set_buffer() 覆盖（set_buffer 先 clear 再 push_back），
            // 不快照会导致所有 dispatch 的 UAV 屏障都指向最后一个 dispatch 的 buffer。
            // 录制序 = 批尾执行序；dirty（按帧槽）在槽互斥内更新，与命令内快照一致。
            const bool narrow = enable_batch_uav_barrier_narrowing;
            std::vector<buffer*> barrier_buffers_snapshot;
            {
                // 同一 buffer* 可能因多 binding / 同 buffer 作 in-out 重复登记 → 先去重
                std::unordered_set<buffer*> seen;
                barrier_buffers_snapshot.reserve(B.bound_storage_buffers_.size());
                for (auto* buf : B.bound_storage_buffers_) {
                    if (!buf || !seen.insert(buf).second) continue;
                    if (!narrow || s.dirty.count(buf) > 0) {
                        barrier_buffers_snapshot.push_back(buf);
                    }
                }
            }
            // 写脏登记：本 dispatch 绑定的 storage 皆可能写（RHI 无只读 storage 语义），
            // 供后续 dispatch 的 dirty∩ 查询；begin_batch / 批尾 submit_and_wait / shutdown 清。
            for (auto* buf : B.bound_storage_buffers_) {
                if (buf) s.dirty.insert(buf);
            }
            // 强引用快照：批尾执行前调用方可能已释放缓冲对象（非池化路径尤甚），
            // 存入条目保活至本批执行结束，避免 uav_barrier 在悬垂对象上 dynamic_cast。
            // barrier 目标 ⊆ 本步 bound ⇒ 本步 owners 覆盖 shared_ptr 绑定者。

            // 【V4】快照一次性 move 进共享上下文条目；命令只捕获 ctx 句柄 + 索引
            if (!s.ctx) {
                s.ctx = std::make_shared<batch_dispatch_context>();
            }
            batch_dispatch_entry entry;
            entry.pipeline = pipeline_to_use;
            entry.layout = layout_to_use;
            entry.set = std::move(set_snapshot);
            entry.pc = B.push_constant_data_;
            entry.dims = dims;
            entry.barrier_buffers = std::move(barrier_buffers_snapshot);
            entry.barrier_owners = B.bound_storage_buffer_owners_;  // 拷贝保活（绑定态须留给后续 dispatch）
            entry.narrow = narrow;
            s.ctx->entries.push_back(std::move(entry));
            const uint32_t entry_index = static_cast<uint32_t>(s.ctx->entries.size() - 1);
            auto ctx = s.ctx;
            frame_slot* s_ptr = &s;
            // T5：本步保活引用已拷进 entry.barrier_owners ⇒ 线程绑定态立即清空，
            // 绑定态在任意线程退出时不再持有缓冲（避免缓冲/池的生存期越过上下文
            // 止于 thread_local 析构点；批内保活由 entry 承担，语义不变）
            B.bound_storage_buffer_owners_.clear();

            auto exec = [this, s_ptr, ctx, entry_index]() {
                if (!s_ptr->cmd_buffer) return;
                auto* cb = s_ptr->cmd_buffer.get();
                const auto& e = ctx->entries[entry_index];
                // DX12: uav_barrier 插入真实 D3D12_RESOURCE_BARRIER_TYPE_UAV 屏障
                //       （V6：同录制段内聚合去重，批内多 buffer 合并为一次 ResourceBarrier(N)）。
                // GL: uav_barrier 立即发射窄化 glMemoryBarrier
                //     （GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT，
                //      gl_uav_barrier_all_bits=true 可回退 GL_ALL_BARRIER_BITS 旧行为）；
                //     同一 dispatch 内多 buffer 的重复调用在 gl_command_buffer 内去重，
                //     合并为一次 glMemoryBarrier。
                auto emit_barriers = [&]() {
                    for (auto* buf : e.barrier_buffers) {
                        if (buf) {
                            cb->uav_barrier(*buf);
                            uav_barrier_count_.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                };
                // 缩窄：barrier 在本 dispatch 前（同步「批内先前写者 → 本读者」）；
                // 关闭：barrier 保持在 dispatch 后（旧行为，供回退对照）。
                if (e.narrow) emit_barriers();
                cb->bind_compute_pipeline(e.pipeline, e.layout);
                cb->bind_compute_descriptor_set(e.set.get(), 0);
                if (!e.pc.empty()) {
                    cb->set_compute_root_constants(1, static_cast<uint32_t>(e.pc.size()),
                                                   e.pc.data());
                }
                cb->dispatch(e.dims.group_count_x, e.dims.group_count_y, e.dims.group_count_z);
                if (!e.narrow) emit_barriers();
                // e.barrier_owners 仅作生命周期保活（见上），执行本身不使用
            };
#ifndef NDEBUG
            s.recorder.record_custom(
                B.shader_config_.name.empty() ? "compute_dispatch" : B.shader_config_.name,
                std::move(exec));
#else
            s.recorder.record_custom("", std::move(exec));  // Release 不拷调试名
#endif
            return true;
        }

        // 批尾统一提交：空批次直接结束（免费）；否则入队 → 队列消费线程执行 →
        // 批尾一次 submit_and_wait（GL = glFinish）→ 缓冲池退役（本批释放的缓冲可复用）。
        // keep_recording=true 时提交后继续录制（flush_batch 语义），false 时退出批次模式
        // T2-A：deferred_token 非空 = 延迟模式（仅 keep_recording=false 的 end_batch_submit_deferred
        //   走此入口）——submit 改走 submit_deferred（不阻塞），退役/描述符缓存账本推迟到
        //   submit 改走 submit_deferred（不阻塞），退役/描述符缓存账本推迟到
        //   wait_deferred_locked；空批/失败路径 token=completed/invalid，与同步路径行为对齐。
        //   deferred_token==nullptr（同步路径）时逐位保持原语义：下方全部 deferred 分支不激活。
        //   延迟分支的待等项登记见下方 deferred 注释与 wait_deferred_locked（T5 起按帧槽）。
        compute_result end_batch_submit_internal(bool keep_recording, uint64_t* deferred_token = nullptr) {
            compute_result result;
            const bool deferred_mode = deferred_token != nullptr;
            if (deferred_mode) *deferred_token = k_deferred_completed_token;  // 默认：无 GPU 工作可等
            // T5：批状态按帧多槽；本函数全程持本槽互斥（与录制/flush/延迟 wait 互斥）
            frame_slot& s = *active_slot();
            std::lock_guard<std::mutex> lk(s.m);
            if (!s.batch_active.load(std::memory_order_acquire)) return result;
            if (t15_cs_prof::enabled()) t15_cs_prof::print_delta("cs_batch");

            s.recorder.end();
            if (s.recorder.get_command_count() == 0) {
                // 空批次：无 GPU 命令，跳过提交/同步/退役（免费批次）。
                // 注意：keep_recording（flush）场景必须重建 recorder，否则 is_recording_
                // 停在 false，后续 record_custom 被丢弃（SPPF 连续多次 download 触发
                // 多次 flush，第二次起即为空批次——若不复位，之后所有 dispatch 静默丢失）。
                // DX3：空批无未执行写命令 ⇒ dirty 与批尾同步语义一并清空。
                s.dirty.clear();
                if (!keep_recording) {
                    s.batch_active.store(false, std::memory_order_release);
                } else {
                    s.recorder.begin();
                }
                result.success = true;
                return result;  // deferred_token 保持 completed：空批无 GPU 工作可等
            }

            command_batch batch;
            batch.commands = s.recorder.extract_commands();
            batch.label = "compute_batch";
            const size_t batch_command_count = batch.get_command_count();
            // V4：move 提交——避免 command_batch 按值形参再深拷贝一次（commands 内
            // 每条含 string/lambda，旧路径提交点即两份全量拷贝）
            if (!s.queue.submit(std::move(batch))) {
                result.error_message = "批次提交失败";
                // 提交失败未执行/未同步：命令已 extract，dirty 无后续读者语义可依赖 ⇒ 清
                s.dirty.clear();
                if (!keep_recording) s.batch_active.store(false, std::memory_order_release);
                return result;  // deferred_token 保持 completed：未入队即无 GPU 工作可等
            }

            // 队列消费（同步训练模型：调用线程即队列消费线程），批尾统一同步一次；
            // consume_batch 会取走批内各 dispatch/绑定阶段记录的后端错误细节
            bool executed = true;
            std::string batch_error;
            while (auto b = s.queue.try_dequeue()) {
                std::string error_detail;
                if (!consume_batch(s, *b, &error_detail, deferred_mode ? deferred_token : nullptr)) {
                    executed = false;
                    if (batch_error.empty()) batch_error = error_detail;
                }
            }
            if (!executed) {
                result.error_message = batch_error.empty() ? "批次执行失败" : batch_error;
            }

            if (deferred_mode && !keep_recording &&
                *deferred_token != k_deferred_invalid_token &&
                *deferred_token != k_deferred_completed_token) {
                // T2-A 延迟分支：批次已提交、GPU 未确认完成 ⇒ 批尾退役与描述符缓存
                // 决策推迟到 wait_deferred_locked（完成前缓冲不得放行复用）；
                // 命令缓冲 move 进本槽待等项保活（DX12 命令分配器在 GPU 完成前不得销毁）
                s.deferred_pending.store(true, std::memory_order_release);
                s.deferred_token.store(*deferred_token, std::memory_order_relaxed);
                s.deferred_cmd_buffer = std::move(s.cmd_buffer);
            } else {
            // 批尾退役联动：本批释放的缓冲（提交序号-1 及以前）已确认完成，可安全复用
            // （延迟模式走到此处 = 同步兜底已完成 GPU 工作（GL glFinish 兜底）或提交失败，
            //   与同步路径同位立即执行账本）
            size_t retired_this_batch = 0;
            if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_();
            // 【T-P2 / P2-1】描述符缓存按「本批是否发生池退役」条件失效：
            //   · 有池联动且 retired==0 ⇒ 池未把任何 pending 放回 free，句柄/对象地址
            //     未因本次 retire 失效 ⇒ 保留缓存（避免每批无条件重建 set）。
            //   · retired>0 ⇒ 与旧安全注释对齐：退役后缓冲可被复用/销毁（GL 句柄或
            //     对象地址变化），缓存 set 绑定旧句柄会读到已释放 buffer ⇒ 必须清。
            //   · 无池联动（回调为空）⇒ 无法证明句柄稳定（非池化缓冲可随调用方析构
            //     失效）⇒ 保守清空（与改前无条件 clear 行为一致，不放宽安全性）。
            // 批内快照保活不回池，批内复用仍安全（见 record_batch_dispatch 注释）。
            //
            // 【R5 目标2 评估结论】批尾 submit_and_wait 不改为「只等本批 fence 值」：
            // 现行 wait_for_queue 每次 fetch_add 新 fence 值 + Signal + Wait，语义上
            // 已是「Signal 当前值并只等该值」；进一步收窄需拆分队列内历史提交的
            // fence 账本，风险（漏等已提交命令 / 与 transfer_fence 交叉）高于收益。
            // 本项只做目标1（分项计数），评估记录于此。
            {
                std::lock_guard<std::mutex> cklk(cache_mutex_);
                // T2：DX12 下池联动时不再因「本批有退役」无条件清空描述符缓存。
                // 依据：缓存完整键与指纹均混入池纪元（pool_generation），只有物理
                // 驱逐（delete 资源）才推进纪元，届时旧键自然 miss；pending→free 的
                // 退役复用不改变资源地址。GL 的描述符集持有 buffer 的 shared_ptr
                // 保活（gl_descriptor_set::captured_buffer），保留缓存会延长缓冲
                // 生命周期、使池无法按用例预期退役复用，故 GL 仍按旧口径清空。
                const bool keep_on_retire =
                    on_pool_retire_batch_ && device_ &&
                    device_->get_backend_type() == backend_type::directx12;
                if (!on_pool_retire_batch_ || (retired_this_batch > 0 && !keep_on_retire)) {
                    descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
                    desc_cache_clear_count_.fetch_add(1, std::memory_order_relaxed);
                } else {
                    desc_cache_keep_count_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            }  // end 非延迟（或同步兜底）批尾账本

            result.success = executed;
            // 本段已 submit_and_wait 全量同步：批内「可能写」对后续读皆已可见 ⇒ 清 dirty
            // （含 flush keep_recording=true：下一段录制不依赖上一段的 dirty）
            // T2-A 延迟模式同位清 dirty 安全：dirty 仅被批内录制（record_batch_dispatch）
            // 读取，而延迟未 wait 前 begin_batch 被拒 ⇒ 无读者可误判
            s.dirty.clear();
            // V4：本段命令已全部消费并销毁（lambda 持 ctx 引用已释放），释放共享快照
            // 上下文——下一段录制从空 entries 重建，索引从 0 重新开始。
            // T15 deferred 修复：延迟提交（pending）期间不释放 s.ctx——ctx 的 entries
            // 持有批内 set 的 shared_ptr，钉住描述符集及其共享 slab 槽位直到 GPU 完成；
            // 否则 pending 期间缓存按旧纪元/容量清空会释放 set，新 set 复用同一 slab 槽位，
            // 覆盖仍在命令列表执行中的描述符。释放统一推迟到 wait_deferred_locked 成功处。
            if (!(deferred_mode && s.deferred_pending.load(std::memory_order_acquire))) {
                s.ctx.reset();
            }
            if (!keep_recording) {
                s.batch_active.store(false, std::memory_order_release);
                s.recorder.reset();
            } else {
                // 继续录制（flush 语义）：重建 recorder + 命令缓冲区
                s.recorder.begin();
                // DX12: 需要新的命令缓冲区并 begin() 进入录制状态
                // GL: create_command_buffer/begin 是空操作
                s.cmd_buffer = command_pool_->create_command_buffer();
                if (s.cmd_buffer) {
                    s.cmd_buffer->begin();
                }
            }
            if (deferred_mode && s.deferred_pending.load(std::memory_order_acquire)) {
#if DSWY_RHI_DEBUG_ENABLE
                print(MES::_log, "<ComputeDispatcher> 批次延迟提交完成(未等待), 命令数={}, token={}",
                      batch_command_count, s.deferred_token.load(std::memory_order_relaxed));
#endif
            } else {
#if DSWY_RHI_DEBUG_ENABLE
                print(MES::_log, "<ComputeDispatcher> 批次提交完成, 命令数={}, keep={}",
                      batch_command_count, keep_recording);
#endif
            }
            return result;
        }

        // T5：延迟等待公共收口（public wait_deferred / 提交失败兜底 / shutdown 兜底三处共用）。
        // 前置：调用方已持有 s.m，且 s.deferred_pending 且 token 与 s.deferred_token 匹配。
        // 成功：消费待等项 + 执行推迟的批尾账本（退役/描述符缓存，逻辑与同步路径逐字同源）。
        // 失败（超时/设备异常）：保留待等项不退役（GPU 可能仍在执行，在用缓冲放行不安全），
        //   可原 token 重试；shutdown 兜底再试一次。
        //   两后端重试语义一致（本注释为权威表述）：DX12 等 fence 值——重复等待同值天然有效；
        //   GL gl_command.h::wait_deferred 成功才 glDeleteSync，超时/失败保留 sync 对象
        //   （句柄随 m_pending_sync_ 保活，析构兜底删除），重试不会打在已删句柄上。
        bool wait_deferred_locked(frame_slot& s, uint64_t token) {
            bool ok = true;
            if (s.deferred_cmd_buffer) {
                // R5 观测：延迟到此处才真正阻塞的批尾 wait 同样记 batch_tail
                fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                ok = s.deferred_cmd_buffer->wait_deferred(token);
            }
            if (!ok) {
                print(MES::_err, "<ComputeDispatcher> 延迟提交等待失败, 待等项保留可重试, token={}", token);
                return false;
            }
            s.deferred_cmd_buffer.reset();
            s.deferred_pending.store(false, std::memory_order_release);
            s.deferred_token.store(k_deferred_invalid_token, std::memory_order_relaxed);

            // —— 以下为同步路径批尾退役/描述符缓存账本的平移（判定条件逐字一致）——
            // 批尾退役联动：本批释放的缓冲（提交序号-1 及以前）已确认完成，可安全复用
            size_t retired_this_batch = 0;
            if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_();
            // 【T-P2 / P2-1】描述符缓存按「本批是否发生池退役」条件失效（同同步路径：
            // retired>0 或无池联动 ⇒ 清；有池联动且 retired==0 ⇒ 保留）
            {
                std::lock_guard<std::mutex> cklk(cache_mutex_);
                const bool keep_on_retire =
                    on_pool_retire_batch_ && device_ &&
                    device_->get_backend_type() == backend_type::directx12;
                if (!on_pool_retire_batch_ || (retired_this_batch > 0 && !keep_on_retire)) {
                    descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
                    desc_cache_clear_count_.fetch_add(1, std::memory_order_relaxed);
                } else {
                    desc_cache_keep_count_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            // T15 deferred 修复：GPU 已确认完成且批尾账本已补齐（与同步路径同位：ctx 在
            // 退役/缓存账本之后释放），释放 pending 期间保活的批快照上下文，归还批内
            // 描述符集引用（共享 slab 槽位随 set 析构回到空闲表，可被后续 set 复用）。
            s.ctx.reset();
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<ComputeDispatcher> 延迟提交等待完成, token={}", token);
#endif
            return true;
        }

        // 队列消费线程执行批次：逐条执行 custom 命令（GL 立即模式，实际调用即执行），
        // 批尾调用 submit_and_wait 统一同步（GL 后端 = 一次 glFinish）
        // error_out 非空时取走后端（GL）记录的错误细节（多个 dispatch 的记录分号拼接累积）
        // T2-A：defer_token 非空 = 批尾改走 submit_deferred（提交不等待，句柄回填 defer_token）
        // T5：命令缓冲取本帧槽 s.cmd_buffer（调用方持 s.m；闭包亦按帧绑定同一槽）
        bool consume_batch_inline(frame_slot& s, const command_batch& batch, std::string* error_out = nullptr,
                                  uint64_t* defer_token = nullptr) {
            if (!s.cmd_buffer) return false;
            for (const auto& cmd : batch.commands) {
                if (cmd.type == command_type::custom && cmd.custom_executor) {
                    cmd.custom_executor();
                }
            }
            // DX12: 录制完毕必须 end() 关闭命令列表才能提交；
            // GL: end() 是空操作（立即模式无录制状态）
            s.cmd_buffer->end();
            bool ok = false;
            if (defer_token) {
                // T2-A 延迟提交：不在此阻塞（DX12=Execute+Signal 登记值 / GL=glFenceSync），
                // 实际等待移至 wait_deferred_locked（届时套 batch_tail 观测 guard）
                ok = s.cmd_buffer->submit_deferred(*defer_token);
            } else {
                // 批尾一次同步：GL 后端 glFinish / DX12 fence 等待
                // R5：end_batch_submit / flush_batch 的批尾 wait 记 batch_tail
                fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                ok = s.cmd_buffer->submit_and_wait();
            }
            // 批尾取走后端错误细节：非空说明批内存在 GL 错误，判定本批失败
            // （GL 错误在 end() 段末探测时已滞留线程局部，与提交是否等待无关）
            if (error_out) {
                *error_out = s.cmd_buffer->take_last_error();
            }
            return ok && (!error_out || error_out->empty());
        }

        // 批尾执行入口：跨线程提交时把整段发射投递到后端唯一执行线程执行。
        // 错误细节（take_last_error）存于发射线程的线程局部状态，必须与发射同线程
        // 取走，故闭包执行、批尾提交与错误取走一并投递；调用线程阻塞等待结果。
        // T2-A B2：同步批尾的 fence 等待提升到投递方——闭包内只做发射 + 登记 fence，
        // 返回后投递方在 wait_fence_token 上阻塞；不变式「返回时 GPU 工作已完成」保持。
        // 后端无执行线程（DX12/VK/WebUI）或当前即执行线程时原地执行，行为不变。
        bool consume_batch(frame_slot& s, const command_batch& batch, std::string* error_out = nullptr,
                           uint64_t* defer_token = nullptr) {
            command_buffer* cb = s.cmd_buffer.get();
            if (!cb || !cb->has_submit_executor() || cb->is_executor_thread()) {
                return consume_batch_inline(s, batch, error_out, defer_token);
            }
            bool ok = false;
            std::string err;
            uint64_t token = k_deferred_completed_token;
            // 同步批尾（defer_token==nullptr）走拆分路径：发射段内登记 fence，
            // 等待提升到投递方；延迟批尾（defer_token!=nullptr）保持原样（本就不等）。
            const bool split_fence = (defer_token == nullptr);
            const bool posted = cb->run_on_submit_executor([&] {
                if (split_fence) {
                    for (const auto& cmd : batch.commands) {
                        if (cmd.type == command_type::custom && cmd.custom_executor) {
                            cmd.custom_executor();
                        }
                    }
                    s.cmd_buffer->end();
                    ok = s.cmd_buffer->submit_and_register_fence(token);
                    err = s.cmd_buffer->take_last_error();  // 与发射同线程取走
                } else {
                    ok = consume_batch_inline(s, batch, &err, &token);
                }
            });
            if (!posted) return false;
            if (split_fence && ok && token != k_deferred_invalid_token) {
                // R5：批尾等待记 batch_tail；投递方阻塞，执行线程空闲轮询推进
                fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                if (!cb->wait_fence_token(token)) {
                    ok = false;
                    if (err.empty()) err = "批尾 fence 等待失败或超时";
                }
            }
            if (error_out) *error_out = err;
            if (defer_token) *defer_token = token;
            return ok && (!error_out || error_out->empty());
        }

        // 当前池纪元（P1-1）：generation 回调未接线视作恒 0（旧行为，无按纪元失效）
        uint64_t pool_generation_now() const {
            return on_pool_generation_ ? on_pool_generation_() : 0ull;
        }

        // dispatch 前确保描述符集就绪：缓存命中复用，未命中分配 + 写入全部 pending 绑定
        // 【V5】查找零 string 构造：小 N 索引插入排序（栈上）→ 64 位 FNV-1a 指纹 →
        //       桶内完整键二次比对（跳过 vector 全拷贝与十余次 to_string 拼接）；
        //       指纹与完整键均含池纪元（P1-1：物理驱逐后跨调度器缓存一律 miss 重建）
        void ensure_descriptor_set() {
            auto& B = bs();
            if (!B.descriptor_set_pending_) return;
            const bool __t15_on = t15_cs_prof::enabled();
            const uint64_t __t15_e0 = __t15_on ? t15_cs_prof::now_ns() : 0;
            t15_cs_prof::scope_timer __t15_ens(__t15_on ? &t15_cs_prof::c().ensure_ns : nullptr);
            if (__t15_on) t15_cs_prof::add(t15_cs_prof::c().ensure_calls, 1);
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set");
            }
            B.descriptor_set_pending_ = false;
            if (!descriptor_pool_) {
                print(MES::_err, "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集");
                return;
            }

            // T5：共享描述符缓存/池的「查找-复用-分配-插入」全程串行（多帧并发 dispatch）；
            // 绑定材料（bindings/writes/set）取本线程 bs()
            std::lock_guard<std::mutex> cklk(cache_mutex_);

            // ---- 指纹序材料：索引插入排序（替代旧「vector 全拷贝 + std::sort」） ----
            const size_t nb = B.current_bindings_.size();
            const size_t nw = B.pending_writes_.size();
            uint32_t stack_bi[k_key_stack_items];
            uint32_t stack_wi[k_key_stack_items];
            std::unique_ptr<uint32_t[]> heap_bi, heap_wi;
            if (nb > k_key_stack_items) heap_bi.reset(new uint32_t[nb]);
            if (nw > k_key_stack_items) heap_wi.reset(new uint32_t[nw]);
            uint32_t* bi = heap_bi ? heap_bi.get() : stack_bi;
            uint32_t* wi = heap_wi ? heap_wi.get() : stack_wi;
            sort_binding_indices(B.current_bindings_, bi, nb);
            sort_write_indices(B.pending_writes_, wi, nw);

            // ---- 池纪元（P1-1）：本 dispatch 时刻的池纪元，入指纹与完整键 ----
            const uint64_t pool_gen = pool_generation_now();
            if (__t15_on) t15_cs_prof::c().gen.store(pool_gen, std::memory_order_relaxed);

            // T15：池纪元变化 ⇒ 旧纪元条目的完整键已不可能命中（key_matches 要求相等），
            // 主动清理避免死条目累积到容量上限后一次性清空（实测一次 ~53ms 的尖峰）。
            if (pool_gen != last_purged_generation_) {
                last_purged_generation_ = pool_gen;
                size_t removed = 0;
                for (auto it = descriptor_set_cache_.begin(); it != descriptor_set_cache_.end();) {
                    auto& bucket = it->second;
                    const size_t before = bucket.size();
                    bucket.erase(std::remove_if(bucket.begin(), bucket.end(),
                        [&](const auto& e) { return e.key.pool_generation != pool_gen; }),
                        bucket.end());
                    removed += before - bucket.size();
                    if (bucket.empty()) it = descriptor_set_cache_.erase(it);
                    else ++it;
                }
                if (removed > 0) {
                    descriptor_cache_entries_ = (descriptor_cache_entries_ > removed)
                        ? (descriptor_cache_entries_ - removed) : 0;
                    if (__t15_on) {
                        t15_cs_prof::c().cache_cur.store(descriptor_cache_entries_, std::memory_order_relaxed);
                    }
                }
            }

            // ---- 1) 64 位指纹定位桶（FORCE 注入时全部收敛同桶，模拟地址复用恒同指纹） ----
            uint64_t fp = compute_fingerprint(B.shader_cache_key_, B.current_bindings_, bi, nb,
                                              B.pending_writes_, wi, nw);
            fp = fnv1a_mix(fp, pool_gen);  // 池纪元入指纹：物理驱逐后整体 miss（快速路径）
            if (desc_cache_force_hash_collision) fp = k_forced_fingerprint;

            // ---- 2) 桶内完整键二次比对（SKIP 注入时跳过＝反证臂，应能复现错命中） ----
            descriptor_set_cache_entry* hit = nullptr;
            auto bucket_it = descriptor_set_cache_.find(fp);
            if (bucket_it != descriptor_set_cache_.end()) {
                for (auto& cand : bucket_it->second) {
                    if (!cand.set) continue;
                    if (desc_cache_skip_bucket_compare) {  // 反证注入：不比对直接命中
                        hit = &cand;
                        break;
                    }
                    if (key_matches(cand.key, B.shader_cache_key_, B.current_bindings_, bi, nb,
                                    B.pending_writes_, wi, nw, pool_gen)) {
                        hit = &cand;
                        break;
                    }
                    // 指纹相同但完整键不同（真碰撞 / 地址复用 / 池纪元漂移）——拒绝复用，重建
#if DSWY_RHI_DEBUG_ENABLE
                    print(MES::_log,
                          "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set");
#endif
                }
            }
            if (hit) {
                // 缓存命中：复用已创建的 set，跳过逐 buffer write
                B.descriptor_set_ = hit->set;
                if (__t15_on) t15_cs_prof::add(t15_cs_prof::c().hits, 1);
                return;
            }
            if (__t15_on) {
                t15_cs_prof::add(t15_cs_prof::c().misses, 1);
                t15_cs_prof::add(t15_cs_prof::c().probe_ns, t15_cs_prof::now_ns() - __t15_e0);
            }

            // 缓存未命中：创建布局 + 分配 set + 写入全部 pending 绑定
            if (descriptor_cache_entry_count() >= descriptor_cache_capacity()) {
                descriptor_set_cache_.clear();
                descriptor_cache_entries_ = 0;
                if (t15_cs_prof::enabled()) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
                if (__t15_on) t15_cs_prof::c().cache_cur.store(0, std::memory_order_relaxed);
            }
            const uint64_t __t15_a0 = __t15_on ? t15_cs_prof::now_ns() : 0;
            descriptor_set_layout_create_info layout_info;
            layout_info.set_index = 0;
            layout_info.bindings = B.current_bindings_;
            auto layout = std::make_shared<descriptor_set_layout_impl>(layout_info);
            auto set = descriptor_pool_->allocate(layout.get());
            if (!set) {
                print(MES::_err, "<ComputeDispatcher> 分配描述符集失败");
                return;
            }
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK");
            }
            const uint64_t __t15_a1 = __t15_on ? t15_cs_prof::now_ns() : 0;
            if (__t15_on) t15_cs_prof::add(t15_cs_prof::c().miss_alloc_ns, __t15_a1 - __t15_a0);
            if (!B.pending_writes_.empty()) {
                set->write(B.pending_writes_);
            }
            const uint64_t __t15_a2 = __t15_on ? t15_cs_prof::now_ns() : 0;
            if (__t15_on) t15_cs_prof::add(t15_cs_prof::c().miss_write_ns, __t15_a2 - __t15_a1);
            if (enable_debug_log) {
                print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor set written");
            }
            // 插入完整键快照（冷路径：仅新键时拷贝一次，查找期不再构造任何键串）。
            // bindings 按指纹同序（bi 排序序）写入，与查找期 key_matches 的比对序严格一致
            descriptor_set_cache_entry entry;
            entry.key.shader_id = B.shader_cache_key_;
            entry.key.pool_generation = pool_gen;  // 池纪元快照（P1-1：查找期不一致即 miss）
            entry.key.bindings.reserve(nb);
            for (size_t i = 0; i < nb; ++i) {
                entry.key.bindings.push_back(B.current_bindings_[bi[i]]);
            }
            entry.key.writes.reserve(nw);
            for (size_t i = 0; i < nw; ++i) {
                entry.key.writes.push_back(make_write_key(B.pending_writes_[wi[i]]));
            }
            entry.layout = layout;
            entry.set = std::shared_ptr<descriptor_set>(set.release());
            auto& bucket = descriptor_set_cache_[fp];
            bucket.push_back(std::move(entry));
            ++descriptor_cache_entries_;
            B.descriptor_set_ = bucket.back().set;

            // 登记到管线布局（与原 create_and_bind 行为一致，保持布局注册表同步）
            bind_descriptor_set(B.descriptor_set_.get(), 0);
            if (__t15_on) {
                const uint64_t __t15_a3 = t15_cs_prof::now_ns();
                t15_cs_prof::add(t15_cs_prof::c().miss_insert_ns, __t15_a3 - __t15_a2);
                const uint64_t cur = t15_cs_prof::c().cache_cur.fetch_add(1, std::memory_order_relaxed) + 1;
                uint64_t peak = t15_cs_prof::c().cache_peak.load(std::memory_order_relaxed);
                while (cur > peak && !t15_cs_prof::c().cache_peak.compare_exchange_weak(peak, cur)) {}
            }
        }

        // ==================== V5 指纹 / 完整键工具（查找热路径零分配） ====================

        // FNV-1a 64 位逐字节混合
        static uint64_t fnv1a_mix(uint64_t h, uint64_t v) {
            for (int i = 0; i < 8; ++i) {
                h ^= (v >> (i * 8)) & 0xFFull;
                h *= 1099511628211ull;
            }
            return h;
        }

        // 布局绑定按 binding 升序（同 binding 按 type）的插入排序索引——小 N 栈上，
        // 替代旧 current_bindings_ 全拷贝 + std::sort；等键用稳定插入保持确定性
        static void sort_binding_indices(const std::vector<descriptor_binding>& v,
                                          uint32_t* idx, size_t n) {
            for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i);
            for (size_t i = 1; i < n; ++i) {
                const uint32_t key = idx[i];
                size_t j = i;
                while (j > 0) {
                    const descriptor_binding& a = v[idx[j - 1]];
                    const descriptor_binding& b = v[key];
                    const bool after = (a.binding > b.binding) ||
                                       (a.binding == b.binding && a.type > b.type);
                    if (!after) break;
                    idx[j] = idx[j - 1];
                    --j;
                }
                idx[j] = key;
            }
        }

        // 资源写入全序比较：(binding, type, array_element, raw, 资源地址)。
        // 全序 ⇒ 与调用方 push 顺序无关，键确定性与旧「std::sort by binding」语义对齐
        static bool write_key_less(const descriptor_write& a, const descriptor_write& b) {
            if (a.binding != b.binding) return a.binding < b.binding;
            if (a.type != b.type) return a.type < b.type;
            if (a.array_element != b.array_element) return a.array_element < b.array_element;
            if (a.raw != b.raw) return a.raw < b.raw;
            return write_resource_ptr(a) < write_resource_ptr(b);
        }

        // pending_writes_ 按全序的插入排序索引（同上，无 vector 全拷贝）
        static void sort_write_indices(const std::vector<descriptor_write>& v,
                                        uint32_t* idx, size_t n) {
            for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i);
            for (size_t i = 1; i < n; ++i) {
                const uint32_t key = idx[i];
                size_t j = i;
                while (j > 0 && write_key_less(v[idx[j - 1]], v[key])) {
                    idx[j] = idx[j - 1];
                    --j;
                }
                idx[j] = key;
            }
        }

        // 单条写入的键材料：指纹字段（地址）+ 完整键字段（身份增强 discriminant）
        static descriptor_write_key make_write_key(const descriptor_write& w) {
            descriptor_write_key k;
            k.binding = w.binding;
            k.type = w.type;
            k.array_element = w.array_element;
            k.raw = w.raw;
            k.resource = write_resource_ptr(w);
            k.discriminant = write_resource_discriminant(w);
            return k;
        }

        // 身份增强（仅入完整键，不入指纹）：同地址新对象 ⇒ 字节数 / 原生句柄不同，
        // 这是「地址复用错命中」在本层可鉴别到的最强信号（buffer 基类无原生句柄接口）
        static uintptr_t write_resource_discriminant(const descriptor_write& w) {
            if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) {
                auto* p = std::get<std::unique_ptr<buffer>*>(w.resource);
                return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0;
            }
            if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) {
                auto* p = std::get<std::shared_ptr<buffer>*>(w.resource);
                return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0;
            }
            if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) {
                auto* p = std::get<std::unique_ptr<texture>*>(w.resource);
                return (p && *p) ? reinterpret_cast<uintptr_t>((*p)->get_native_handle()) : 0;
            }
            return 0;  // sampler / 空：无鉴别信息
        }

        // 64 位 FNV-1a 指纹：shader 键 + 布局绑定 + 资源写入的地址级字段，按 binding 序。
        // 不含 discriminant（见上：地址复用时指纹可能恒同，由桶内完整键兜底）
        static uint64_t compute_fingerprint(const std::string& shader_id,
                                            const std::vector<descriptor_binding>& bindings,
                                            const uint32_t* bi, size_t nb,
                                            const std::vector<descriptor_write>& writes,
                                            const uint32_t* wi, size_t nw) {
            uint64_t h = 14695981039346656037ull;
            for (unsigned char c : shader_id) {
                h ^= c;
                h *= 1099511628211ull;
            }
            for (size_t i = 0; i < nb; ++i) {
                const descriptor_binding& b = bindings[bi[i]];
                h = fnv1a_mix(h, b.binding);
                h = fnv1a_mix(h, static_cast<uint64_t>(b.type));
                h = fnv1a_mix(h, b.count);
            }
            for (size_t i = 0; i < nw; ++i) {
                const descriptor_write_key k = make_write_key(writes[wi[i]]);
                h = fnv1a_mix(h, k.binding);
                h = fnv1a_mix(h, static_cast<uint64_t>(k.type));
                h = fnv1a_mix(h, k.array_element);
                h = fnv1a_mix(h, k.raw ? 1u : 0u);
                h = fnv1a_mix(h, k.resource);
            }
            return h;
        }

        // 桶内完整键二次比对：shader 键 + 布局绑定 + 写入（含 discriminant）+ 池纪元
        // 逐字段全等（池纪元：物理驱逐后不一致即拒——P1-1 跨调度器悬垂防线，
        // FORCE 收敛同桶时该比对是唯一正确性兜底）
        static bool key_matches(const descriptor_cache_key& key,
                                const std::string& shader_id,
                                const std::vector<descriptor_binding>& bindings,
                                const uint32_t* bi, size_t nb,
                                const std::vector<descriptor_write>& writes,
                                const uint32_t* wi, size_t nw,
                                uint64_t pool_gen) {
            if (key.shader_id != shader_id ||
                key.pool_generation != pool_gen ||
                key.bindings.size() != nb || key.writes.size() != nw) {
                return false;
            }
            for (size_t i = 0; i < nb; ++i) {
                const descriptor_binding& a = key.bindings[i];
                const descriptor_binding& b = bindings[bi[i]];
                if (a.binding != b.binding || a.type != b.type || a.count != b.count) {
                    return false;
                }
            }
            for (size_t i = 0; i < nw; ++i) {
                const descriptor_write_key& a = key.writes[i];
                const descriptor_write_key b = make_write_key(writes[wi[i]]);
                if (a.binding != b.binding || a.type != b.type ||
                    a.array_element != b.array_element || a.raw != b.raw ||
                    a.resource != b.resource || a.discriminant != b.discriminant) {
                    return false;
                }
            }
            return true;
        }

        // 缓存总条目数（T15：O(1) 计数，调用方已持 cache_mutex_）
        size_t descriptor_cache_entry_count() const {
            return descriptor_cache_entries_;
        }

        // 提取 descriptor_write 中资源的实际对象指针（用于指纹；无资源返回 0）
        static uintptr_t write_resource_ptr(const descriptor_write& w) {
            if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) {
                auto* p = std::get<std::unique_ptr<buffer>*>(w.resource);
                return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0;
            }
            if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) {
                auto* p = std::get<std::shared_ptr<buffer>*>(w.resource);
                return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0;
            }
            if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) {
                auto* p = std::get<std::unique_ptr<texture>*>(w.resource);
                return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0;
            }
            if (std::holds_alternative<std::unique_ptr<sampler>*>(w.resource)) {
                auto* p = std::get<std::unique_ptr<sampler>*>(w.resource);
                return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0;
            }
            return 0;
        }

        bool initialized_ = false;
        std::shared_ptr<device> device_;
        std::unique_ptr<command_pool> command_pool_;
        std::unique_ptr<descriptor_pool> descriptor_pool_;

        // ==================== T5：每线程绑定态（多帧并发的绑定序列隔离） ====================
        // set_shader → create_and_bind_descriptor_set → bind_* → dispatch 的绑定序列
        // 恒发生在同一线程的同一调用栈内（各 GPU 算子 forward_device 内联完成），故把
        // 绑定态整体收敛到线程局部：多帧 / 帧内 inter-op 各线程只读写自己的绑定态，
        // 互不踩踏；共享缓存（shader_cache_ / descriptor_set_cache_ / 描述符池分配）由
        // cache_mutex_ 串行化。单线程路径（V1 / 训练 / 批外）只有一份绑定态 ⇒ 行为与
        // 旧实现逐字一致（C1「V1/训练行为不变」的落地依据）。
        struct binding_state {
            std::shared_ptr<descriptor_set> descriptor_set_;  ///< ensure 后本线程的 set
            std::shared_ptr<shader> shader_;
            std::unique_ptr<pipeline_layout> layout_;
            std::unique_ptr<compute_pipeline> pipeline_;
            compute_shader_config shader_config_;
            // V5/V7：最近一次 set_shader 的缓存键（name 或源码头）——描述符缓存的 shader_id
            std::string shader_cache_key_;
            std::vector<uint32_t> push_constant_data_;
            std::unordered_map<std::string, int> uniform_ints_;
            std::unordered_map<std::string, float> uniform_floats_;
            std::vector<buffer*> bound_storage_buffers_;
            std::vector<std::shared_ptr<buffer>> bound_storage_buffer_owners_;
            std::vector<descriptor_binding> current_bindings_;
            std::vector<descriptor_write> pending_writes_;
            bool descriptor_set_pending_ = false;
            pipeline_layout* layout_ptr_ = nullptr;   ///< shader_cache_ 条目内的借用指针
            compute_pipeline* pipeline_ptr_ = nullptr;
        };

        // 线程局部表：按调度器实例分份（同线程上的多个 dispatcher 各自独立绑定态）。
        // 【T5 退出安全】全部线程的表登记进进程级 registry：dispatcher::shutdown 时
        // 跨线程清除本实例的条目——否则池 worker 的 thread_local 绑定态会活到线程
        // 退出（进程退出期），在描述符池/设备已销毁后释放 descriptor_set/shader ⇒ UB
        // （实测：DX12 + runtime 线程池同进程时退出挂起；GL/无池对照均正常退出）。
        using binding_table = std::unordered_map<const compute_shader_dispatcher*,
                                                 std::unique_ptr<binding_state>>;
        struct registered_table {
            binding_table table;
            registered_table() {
                std::lock_guard<std::mutex> lk(tls_registry_mutex());
                tls_registry().push_back(&table);
            }
            ~registered_table() {
                std::lock_guard<std::mutex> lk(tls_registry_mutex());
                auto& v = tls_registry();
                for (auto it = v.begin(); it != v.end(); ++it) {
                    if (*it == &table) { v.erase(it); break; }
                }
            }
        };
        // 进程级登记表：故意不销毁（new 不 delete）——线程退出与静态析构的先后无序，
        // 晚退线程的 registered_table 析构不得触碰已销毁的静态对象
        static std::mutex& tls_registry_mutex() {
            static std::mutex* m = new std::mutex;
            return *m;
        }
        static std::vector<binding_table*>& tls_registry() {
            static std::vector<binding_table*>* v = new std::vector<binding_table*>;
            return *v;
        }
        static binding_table& local_binding_table() {
            static thread_local registered_table reg;
            return reg.table;
        }
        // 本线程在本调度器上的绑定态（懒创建；const 方法亦可用——只触 thread_local 表）
        binding_state& bs() const {
            auto& table = local_binding_table();
            auto it = table.find(this);
            if (it == table.end()) {
                it = table.emplace(this, std::make_unique<binding_state>()).first;
            }
            return *it->second;
        }

        // （T5 收敛：bound 绑定列表 → binding_state 每线程；dirty 脏集合 → frame_slot 每帧槽。
        //   原注释：批处理延迟执行期间调用方可能已析构缓冲对象，bound owners 快照进批
        //   lambda 保活；dirty 为 DX3 屏障缩窄集合，begin_batch / 批尾 / shutdown 清空。）

        // DX3 观测：批内实际发射的 uav_barrier 次数（缩窄 A/B 对照）
        std::atomic<unsigned long long> uav_barrier_count_{0};

        // 着色器管线缓存（共享；T5 起读写由 cache_mutex_ 串行化）
        std::unordered_map<std::string, shader_cache_entry> shader_cache_;

        // 描述符集缓存：key = 64 位 FNV-1a 指纹（V5），桶内 vector 存完整键快照
        // 做二次比对（消除哈希碰撞 / 地址复用致指纹恒同的错命中），复用已创建的 set
        std::unordered_map<uint64_t, std::vector<descriptor_set_cache_entry>> descriptor_set_cache_;
        // T15：缓存条目计数（O(1) 判满）。旧 descriptor_cache_entry_count() 每次 miss 遍历全表，
        // 大容量缓存下每 epoch 约 900 miss × 数千条 ⇒ 每 epoch 约 18ms CPU（打点实测未计入分项）。
        size_t descriptor_cache_entries_ = 0;
        // T15：最近一次按池纪元清理旧条目时看到的纪元（初值 0 与未接线池纪元一致，不误清）
        uint64_t last_purged_generation_ = 0;
        // T5：共享缓存（shader_cache_ / descriptor_set_cache_ / 描述符池分配 / 布局登记）
        // 的互斥。锁序（全局唯一，不许反向）：frame_slot::m → cache_mutex_；
        // 单独持 cache_mutex_ 不得再取任何 frame_slot::m。
        mutable std::mutex cache_mutex_;

        // （T5 收敛：延迟刷新状态 current_bindings_ / pending_writes_ /
        //  descriptor_set_pending_ → binding_state 每线程）

        // ==================== T5：命令批处理状态 —— 按帧多槽 ====================
        // 每帧一槽：独立 recorder / 批状态 / 批队列 / 命令缓冲 / dirty / 延迟待等项。
        // 槽下标由线程局部 current_slot() 选定（V2 帧入口 acquire + set；V1/训练不设 ⇒
        // 恒 0 号槽 = 旧单槽语义，行为不变）。槽互斥 s.m 保护本槽状态迁移与录制
        // （同一帧的驱动线程与池任务并发录制时串行化）；跨槽互不影响。
        struct frame_slot {
            std::atomic<bool> batch_active{false};          ///< 是否处于批次录制模式
            command_recorder recorder;                      ///< 批次命令录制器（批内 dispatch 快照）
            // 【V4】每录制段一次分配的共享快照上下文：命令只存 ctx 句柄 + 条目索引
            std::shared_ptr<batch_dispatch_context> ctx;
            command_queue queue;                            ///< 批次提交队列（消费线程执行）
            std::unique_ptr<command_buffer> cmd_buffer;     ///< 批尾执行用的命令缓冲
            // DX3：批内「可能被 dispatch 写过」的 storage buffer（仅录制线程在 s.m 内维护）；
            // 缩窄时 barrier 目标 = dirty ∩ 本步 bound（去重）；begin_batch / 批尾 /
            // shutdown 清空。指针仅作集合键——实际 barrier 时对象由 owners/调用方保活。
            std::unordered_set<buffer*> dirty;
            // ===== T2-A：本槽延迟提交待等项（每槽最多同时一个：延迟提交后本槽
            // begin_batch 被拒 ⇒ 无第二个批可产生新待等项；wait 成功消费 / 提交失败
            // 兜底时清空，shutdown 未 wait 时兜底强等一次）=====
            //
            // 【P2-3 契约】pending 期间允许单算子 dispatch（非批路径 dispatch() 不检查
            // deferred_pending，仅 begin_batch 被拒）。T15 起 pending 期间 s.ctx 保活批内
            // set：单算子路径的缓存清空/旧纪元清理只丢缓存引用，不会释放/复用这些 set 的
            // slab 槽位（GPU 命令列表仍引用）。该路径成功后会调 on_pool_retire_all_
            // 「全量退役」，可能确认到待等批 stamp 的缓冲（同步路径账本与同步同位，无此窗口）。
            // 为何可接受：单算子路径的 submit_and_wait 是全队列同步（GL=glFinish 等全上下文
            // 全部命令 / DX12=wait_for_gpu 信号并等待队列 fence，队列按序 ⇒ 待等批早于它完成），
            // 返回成功即证明待等批的 GPU 工作确已结束——retire_all 此时放行的缓冲在 GPU 上
            // 已无引用；随后 wait_deferred 只是二次确认并补批尾账本。T5 后池联动已接线
            // （compute_context_vram），退役水位由 buffer_pool 在途帧 epoch 封顶
            //（见 rhi/buffer_pool.h retire_watermark），该窗口按 epoch 水位收口。
            std::atomic<bool> deferred_pending{false};
            std::atomic<uint64_t> deferred_token{k_deferred_invalid_token};
            // 待等期间保活批命令缓冲：DX12 命令分配器在 GPU 完成前不得销毁
            std::unique_ptr<command_buffer> deferred_cmd_buffer;
            bool in_use = false;                            ///< acquire_frame_slot 占用标记
            mutable std::mutex m;                           ///< 本槽状态与录制互斥
            std::condition_variable cv;                     //（预留：槽占用唤醒走 slots_cv_）
        };

        static constexpr size_t k_frame_slots = 8;   ///< 槽位总数（≥ V2 max_inflight 常用档）
        static constexpr int k_legacy_slot = 0;      ///< V1/训练缺省槽（= 旧单槽语义）

    public:
        // 线程当前槽下标（默认 0；V2 帧入口/池任务内 set，析构还原）
        static int current_slot() {
            return t_frame_slot_;
        }
        static void set_current_slot(int idx) {
            t_frame_slot_ = (idx < 0) ? k_legacy_slot : idx;
        }
        inline static thread_local int t_frame_slot_ = k_legacy_slot;

    private:

        // 槽集合惰性创建（k_frame_slots 个，一次性；创建后 slots_ 不再改动 ⇒
        // 所有访问点先经 ensure_slots()（call_once 同步）再读，无数据竞争）
        void ensure_slots() const {
            std::call_once(slots_once_, [this]() {
                slots_.reserve(k_frame_slots);
                for (size_t i = 0; i < k_frame_slots; ++i) {
                    slots_.push_back(std::make_unique<frame_slot>());
                }
                const std::function<void()> cb = on_pool_advance_;
                if (cb) {
                    for (auto& sp : slots_) sp->queue.set_batch_submit_callback(cb);
                }
            });
        }

        // 本线程当前槽（懒建 + 越界回退 0 号）
        frame_slot* active_slot() const {
            ensure_slots();
            size_t idx = static_cast<size_t>(current_slot());
            if (idx >= slots_.size()) idx = 0;
            return slots_[idx].get();
        }

    public:
        // V2 帧入口：占用一个空闲槽（全部占用时阻塞等待——引擎帧并发门保证有帧会释放）
        int acquire_frame_slot() {
            ensure_slots();
            std::unique_lock<std::mutex> lk(slots_mutex_);
            slots_cv_.wait(lk, [this]() {
                for (auto& sp : slots_) {
                    if (sp && !sp->in_use) return true;
                }
                return false;
            });
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (!slots_[i]->in_use) {
                    slots_[i]->in_use = true;
                    return static_cast<int>(i);
                }
            }
            return k_legacy_slot;  // 不可达（谓词已保证有空槽）
        }

        // V2 帧出口：释放槽（调用方须已结束本批/待等项）
        void release_frame_slot(int idx) {
            if (idx < 0) return;
            ensure_slots();
            std::lock_guard<std::mutex> lk(slots_mutex_);
            if (static_cast<size_t>(idx) < slots_.size() &&
                slots_[static_cast<size_t>(idx)]->in_use) {
                slots_[static_cast<size_t>(idx)]->in_use = false;
            }
            slots_cv_.notify_all();
        }

    private:
        mutable std::vector<std::unique_ptr<frame_slot>> slots_;   ///< 槽集合（ensure_slots 后只读）
        mutable std::once_flag slots_once_;
        std::mutex slots_mutex_;                           ///< 仅保护 in_use / 新建
        std::condition_variable slots_cv_;

        // 显存缓冲池退役联动回调（AI 侧 wiring）：推进序号 / 全量退役 / 批次退役（返回退役数）
        std::function<void()> on_pool_advance_;
        std::function<void()> on_pool_retire_all_;
        std::function<size_t()> on_pool_retire_batch_;
        // 池纪元查询回调（P1-1，可选）：未接线视作恒 0
        std::function<uint64_t()> on_pool_generation_;

        // 【T-P2/P2-1 观测】批尾描述符缓存 clear/keep 次数（有池联动且无退役时 keep）
        // T5：多槽并发批尾会同时更新 ⇒ 原子计数
        std::atomic<size_t> desc_cache_clear_count_{0};
        std::atomic<size_t> desc_cache_keep_count_{0};

        // ==================== Dispatch 观测计数（诊断用） ====================
        // 记录 dispatch_global 调用次数与成功次数，供验证 GPU 算子是否真实分发成功（非 CPU 回退）。
        std::atomic<unsigned long long> dispatch_count_{0};
        std::atomic<unsigned long long> dispatch_success_{0};
    public:
        // 累计的真实 GPU dispatch 次数（并发安全）
        unsigned long long dispatch_count() const { return dispatch_count_.load(); }
        unsigned long long dispatch_success() const { return dispatch_success_.load(); }
        void reset_dispatch_count() { dispatch_count_.store(0); dispatch_success_.store(0); }

        // 【T-P2/P2-1 观测】批尾描述符缓存 clear / keep 次数
        size_t descriptor_cache_clear_count() const { return desc_cache_clear_count_.load(std::memory_order_relaxed); }
        size_t descriptor_cache_keep_count() const { return desc_cache_keep_count_.load(std::memory_order_relaxed); }

        // 【DX3 观测】批内累计发射的 uav_barrier 次数（与 enable_batch_uav_barrier_narrowing
        // 开/关 A/B 对照；含关闭时的旧路径）
        unsigned long long uav_barrier_count() const {
            return uav_barrier_count_.load(std::memory_order_relaxed);
        }
        void reset_uav_barrier_count() {
            uav_barrier_count_.store(0, std::memory_order_relaxed);
        }
    };

    // 内置计算着色器代码模板

    // 简单的数组加法计算着色器
    inline const char* compute_add_template = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform uint element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

    // 简单的数组乘法（逐元素）计算着色器
    inline const char* compute_multiply_template = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform uint element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

    // 图像处理：灰度转换计算着色器
    inline const char* compute_grayscale_template = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

void main() {
    ivec2 pixel_coord = ivec2(gl_GlobalInvocationID.xy);
    vec4 color = imageLoad(input_image, pixel_coord);
    float gray = dot(color.rgb, vec3(0.299, 0.587, 0.114));
    imageStore(output_image, pixel_coord, vec4(vec3(gray), color.a));
}
)";

    // 粒子系统更新计算着色器模板
    inline const char* compute_particle_update_template = R"(
#version 430
layout(local_size_x = 256) in;

struct particle {
    vec3 position;
    vec3 velocity;
    float lifetime;
    float age;
};

layout(std430, binding = 0) buffer ParticleBuffer { particle particles[]; };

uniform float delta_time;
uniform uint particle_count;
uniform vec3 gravity;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= particle_count) return;

    particle p = particles[idx];

    if (p.age >= p.lifetime) {
        // 重置粒子
        p.position = vec3(0.0);
        p.velocity = vec3(
            sin(float(idx) * 1.7) * 2.0,
            cos(float(idx) * 2.3) * 3.0 + 5.0,
            cos(float(idx) * 0.7) * 2.0
        );
        p.age = 0.0;
    } else {
        p.velocity += gravity * delta_time;
        p.position += p.velocity * delta_time;
        p.age += delta_time;
    }

    particles[idx] = p;
}
)";

    // 后处理：亮度提取（用于Bloom效果）
    inline const char* compute_brightness_extract_template = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba16f, binding = 0) uniform readonly image2D input_image;
layout(rgba16f, binding = 1) uniform writeonly image2D output_image;

uniform float threshold;
uniform float intensity;

void main() {
    ivec2 pixel_coord = ivec2(gl_GlobalInvocationID.xy);
    vec4 color = imageLoad(input_image, pixel_coord);

    float brightness = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));

    if (brightness > threshold) {
        imageStore(output_image, pixel_coord, color * intensity);
    } else {
        imageStore(output_image, pixel_coord, vec4(0.0));
    }
}
)";

} // namespace rhi
