// compute_context.h - 神经网络分支 GPU 计算上下文（单例）
//
// 职责：
// - 初始化 GPU 上下文（后端选择与回退由 RHI context_factory::create_with_fallback 承担）
// - 持有 rhi::device 与 compute_shader_dispatcher，供各 GPU 算子分发
// - 统一封装 GPU 缓冲分配与上传/读回
// - 显存预算检查（大图保护，见方案 1.4）
// - GPU/CPU 对拍调试开关（旧框架思路，便于算子数值验证）
//
// 设计约束：
// - 静默回退：初始化失败 / 后端不可用 → available()==false，算子自动走 CPU
// - 不注入算子抽象层；由 GPU 算子 / 执行框架按需调用
// - 实现内联于头，避免新增 .cpp 改动；重 RHI 头仅在需要 GPU 的翻译单元 include

#pragma once

#include <memory>
#include <string>
#include <vector>
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "rhi/compute_shader.h"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
// T16：设备发布时机。RHI 的服务定位器入口（set_active_device / get_active_device），
// 方向恒为 AI -> rhi（C6 反向依赖为零：该头不含任何 AI 类型）。
#include "rhi/active_device.h"
#include "../../../message/print.hpp"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/compute/dispatcher_slot_scope.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
// T3：worker 纯投递后本身无 GL 上下文；GPU 缓冲分配经 gl_post 落到唯一执行线程，
// 避免缓冲池内的裸 GL 调用（glGetError / vram 采样）在 worker 线程上出现。
// gl_post.h 只含 gl_submit_executor.h，不引入 GL 头，不影响 glew 包含顺序。
#include "rhi/opengl/gl_post.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
// P2 边界转换收口：host fp32 ↔ GPU packed fp16 打包/解包单源（core/fp16.h）
#include "AI/neural_network/core/fp16.h"

// R2：缓冲池仅需前向声明（完整类型只在 GPU 专属 TU 中使用）
namespace rhi { class buffer_pool; }

namespace AI::neural_network::compute {

// T10.2：设备选择日志用的后端可读名（rhi::context_factory::backend_name 为私有）
inline const char* backend_label(rhi::backend_type bt) {
    switch (bt) {
        case rhi::backend_type::opengl:    return "opengl";
        case rhi::backend_type::vulkan:    return "vulkan";
        case rhi::backend_type::directx12: return "directx12";
        case rhi::backend_type::metal:     return "metal";
        case rhi::backend_type::webui:     return "webui";
        default:                           return "none";
    }
}

// precision_scope 前置声明（RAII 精度状态，类定义在 compute_context 之后；
// friend 使其可置位/复位私有成员 fp16_storage_）
class precision_scope;

// 计算上下文（单例）
class compute_context {
public:
    // 获取单例
    static compute_context& instance() {
        static compute_context ctx;
        return ctx;
    }

    // 初始化：统一走 RHI select_with_report / create_with_fallback
    // （指定后端失败时自动回退 / auto 按平台优先级）
    // 已初始化则忽略；全败时 available()==false，算子自动走 CPU
    // T10.2（C9/G4）：
    //   · AI compute 的候选链**显式排除 vulkan**（vk 有 9 处 not_implemented，
    //     只保留图形能力；日志打 vk=placeholder）。GL 记为「能力不足、暂不接」
    //     （T10 不扩 GL），日志打 gl=deferred(capability)。
    //   · 已注册后端 initialize 失败不再抛穿：RHI 逐候选记录原因并继续，
    //     全部失败才由本函数兜底降级为 available()==false（异常也在本边界捕获）。
    // @return true 成功且 GPU 可用；false 初始化失败（算子应回退 CPU）
    bool initialize(rhi::backend_type preferred = rhi::backend_type::none) {
        if (initialized_) return true;

        // AI compute 候选链排除 vk（占位），其余后端按 RHI 平台优先级/回退语义
        const std::vector<rhi::backend_type> excluded = { rhi::backend_type::vulkan };

        // RHI 层负责：注册检查 / create 异常捕获 / initialize 失败回退
        // （Win auto: dx12→gl，vk 被排除；preferred=directx12: dx12→gl）
        rhi::backend_selection selection;
        try {
            selection = rhi::context_factory::select_with_report(preferred, excluded);
        } catch (const std::exception& e) {
            // C9 边界：任何选择期异常都在此降级，不穿出到调用方
            last_error_ = std::string("设备选择异常: ") + e.what();
            return false;
        } catch (...) {
            last_error_ = "设备选择异常: 未知异常";
            return false;
        }

        context_ = std::move(selection.ctx);
        if (!context_) {
            last_error_ = (preferred != rhi::backend_type::none)
                ? "指定后端不可用（含回退）"
                : "自动后端均不可用（含回退）";
            for (const auto& a : selection.attempts) {
                last_error_ += "; ";
                last_error_ += a.name;
                last_error_ += "=";
                last_error_ += a.reason.empty() ? "ok" : a.reason;
            }
            print(MES::_war, "<NN_Compute> 设备选择日志: backend=none vk=placeholder(excluded) "
                             "gl=deferred(capability) reason={}", last_error_);
            return false;
        }

        backend_ = context_->get_backend_type();
        // 成功日志：只打印与实际选中后端不矛盾的状态。无 DX12 的机器上会实际选中 GL
        // （v1/v2 GL 路径仍走 compute_context），此时再打 gl=deferred(capability)
        // 会与「backend=OpenGL」自相矛盾 ⇒ GL 入选时不打该段。
        std::string selection_status = "vk=placeholder(excluded)";
        if (backend_ != rhi::backend_type::opengl) {
            selection_status += " gl=deferred(capability)";
        }
        print(MES::_inf, "<NN_Compute> 设备选择日志: backend={} {}",
              backend_label(backend_), selection_status);
        auto raw = context_->get_device();
        if (!raw) {
            last_error_ = "创建设备失败";
            return false;
        }
        device_ = std::shared_ptr<rhi::device>(raw.release());

        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_)) {
            last_error_ = "计算着色器调度器初始化失败";
            return false;
        }

        // R2：创建后端缓冲池并接入 dispatcher 池联动（实现见 compute_context_vram.cpp）
        // —— 池联动后 end_batch_submit 才能在 retired==0 时保留描述符缓存
        // 【R2 反例开关】把 #if 1 改为 #if 0 可停用池联动（无 on_pool_retire_batch_ ⇒ 保守全 clear）
#if 1  // 反例实验时改为 0
        setup_buffer_pool();
#else
        print(MES::_war, "<NN_Compute> R2 反例：池联动已禁用（描述符缓存将全程 clear）");
#endif

        // 显存预算：尽力从 device_info 读取，读取失败用默认上限
        try {
            limits_ = device_->get_device_info();
        } catch (...) {
            // 忽略：维持默认预算与兜底限制
        }

        initialized_ = true;
        // T16：设备发布时机 —— 初始化成功出口把本上下文设备登记为进程级活跃设备。
        // 放在 initialized_=true 之后：只有设备、调度器、缓冲池、显存限制全部就绪
        // （= available() 为真的形态）才对外发布，中途失败不留半成品指针。
        publish_active_device();
        // T7-fusion-evidence（阻塞2）：重建成功 ⇒ 世代 +1（与 shutdown 各推一次，
        // 一次完整 shutdown→initialize 恰好跨两个世代）。放最后：只有设备真正
        // 可用才推进，初始化失败不虚增世代（失败路径的缓存无设备驻留可言）。
        ++generation_;
        return true;
    }

    // 关闭并释放 GPU 资源（进程退出/显式调用）
    void shutdown() {
        // T16：先撤销设备发布再销毁设备 —— 顺序不可颠倒，否则进程级活跃设备在
        // 这两行之间指向已释放对象（悬垂）。撤销只回收本对象自己发布的那一次。
        withdraw_active_device();
        dispatcher_.reset();   // 先断池联动回调（捕获 buffer_pool_ 的 shared_ptr）
        release_buffer_pool(); // 池内缓冲须在 GL/DX 上下文销毁前物理回收
        device_.reset();
        release_vram_monitor();
        if (context_) context_->shutdown();
        context_.reset();
        initialized_ = false;
        // T7-fusion-evidence（阻塞2）：上下文生命周期边界 ⇒ 世代 +1。
        // 关闭后旧世代的算子级缓存键（含本世代号）不再可能命中。
        ++generation_;
    }

    // GPU 是否可用（初始化成功且符合大图预算前置）
    bool available() const { return initialized_ && device_ && dispatcher_; }

    // 当前后端类型
    rhi::backend_type backend() const { return backend_; }

    // 将 GPU 上下文 make_current 到当前线程（GL 线程亲和；DX12 基类默认 no-op true）。
    // 跨线程消费 GPU（如 AsyncInferenceEngine worker）前在目标线程调用一次。
    // 未初始化或切绑失败返回 false。
    bool make_current_on_thread() {
        return context_ && context_->make_current_on_thread();
    }

    // 访问设备与调度器
    std::shared_ptr<rhi::device> device() const { return device_; }
    rhi::compute_shader_dispatcher* dispatcher() const { return dispatcher_.get(); }

    // T3：为推理 worker 分配独立帧槽（worker 与 GL 执行线程分槽，避开持槽锁等待死锁）。
    // 返回 RAII scope：构造 acquire_frame_slot + set_current_slot，析构还原 + release。
    // 未初始化 / 无 dispatcher 时返回空 unique_ptr（no-op，纯 CPU 路径零开销）。
    std::unique_ptr<frame_slot_scope> acquire_worker_slot_scope() {
        if (!dispatcher_) return nullptr;
        return std::make_unique<frame_slot_scope>(dispatcher_.get());
    }

    // ── T5：帧数配置（DX12 帧槽数从硬编码 2 改可配，应 ≥ V2 max_inflight）──
    // 后端不支持（GL 等返回 false）/ 时机不合适（交换链已建）时返回 false，
    // 调用方按旧值（2）继续，不视为错误。
    bool request_frame_count(unsigned n) {
        return context_ && context_->set_frame_count(n);
    }
    unsigned frame_count() const { return context_ ? context_->frame_count() : 0u; }

    // 缓冲池公开访问器（逐 epoch 显存水位探针读 stats_summary 用）：
    // 池未接入时为空 shared_ptr；只返回副本不暴露可变引用（buffer_pool 前向声明，
    // 调用方要触成员函数须自含 rhi/buffer_pool.h 完整类型）。
    std::shared_ptr<rhi::buffer_pool> buffer_pool() const { return buffer_pool_; }

    // T2：设置后端缓冲池「每桶空闲驻留字节预算」（DX12 缺省 64MB；GL 无此调优面）。
    // 仅影响之后 retire_until 的 LRU 驱逐判定，不改变缓冲对象复用与描述符缓存语义。
    // 未接入池或后端不支持时返回 false（no-op）；成功返回 true。
    // 训练会话用它提高驻留预算，避免复合算子节点内多中间缓冲在批尾被按 64MB 上限
    // 驱逐、下一节点重新创建造成的池抖动（只影响显存驻留，不改数值/控制流）。
    bool set_buffer_pool_bucket_budget(size_t bytes);

    // ── 混合精度状态（P0 管道；方案 §2.2）──
    // fp16 存储激活标志：缺省 false = OFF 轨（autocast=0）与现状位级一致（C1）。
    // 由 compute::precision_scope 置位/恢复（T13 起嵌套安全：析构恢复进入前状态）；
    // v1 DAGTrainer::run 与 v3::train::Trainer（T13）整 run 持有；v3 推理（GpuExecSession）
    // 自身按节点构造 scope，不构造 scope 时单例恒 false，推理零影响。
    bool fp16_storage() const { return fp16_storage_; }

    // P2：当前精度状态下「链路入口」应分配的存储精度。
    // OFF（fp16_storage_==false）恒返回 fp32 ⇒ 全部显式下传该值的调用点与缺省
    // fp32 逐位一致（C1 铁律）；ON 返回 fp16，由入口上传点（Prologue 源输入/
    // from_cpu 自传/终端梯度预传）显式下传给 allocate_gpu_tensor。
    // 算子内部的中间缓冲一律「随输入 dtype」（不走本函数），保证混合链自洽。
    gpu::GpuDType active_dtype() const {
        return fp16_storage_ ? gpu::GpuDType::fp16 : gpu::GpuDType::fp32;
    }

    // T7-fusion-evidence（阻塞2 补证据）：上下文世代标识。
    // shutdown() 与成功 initialize() 都使世代 +1 ⇒ 世代在「上下文关闭→重建」边界
    // 必然变化。持有跨世代驻留 GPU 资源的算子级缓存（如 ConvBnSiLUOperator 的
    // fold_cache_，键含后端/dtype/layout 但不含设备世代）以此字段入键或据此失效，
    // 杜绝「同后端 shutdown→initialize 后命中上一世代的已销毁设备驻留 buffer」。
    // 纯追加：uint64_t 单调计数，初始 0（未 shutdown 未重建 = 第 0 世代，与改前
    // 语义一致）；不改任何既有成员语义与调用点。
    std::uint64_t generation() const { return generation_; }

    // 手动推进世代（等价构造用）：仅测试/显式重建边界调用。语义 = 「一次上下文
    // 生命周期边界的完整穿越」（shutdown→initialize 恰好推进两次：关闭 +1、重建 +1；
    // 本钩子推进一次），供测试设施在无法物理重建设备时模拟世代失效。
    // 生产路径不调用（世代推进只由 shutdown()/initialize() 承担）。
    // 消费方：算子级跨世代 GPU 驻留缓存（ConvBnSiLUOperator::fold_cache_ 的键；
    // invalidate_fold_cache 注释同记）。
    std::uint64_t advance_generation_for_test() { return ++generation_; }

    // 最近一次错误信息
    const std::string& last_error() const { return last_error_; }

    // ── 设备限制（大图切分保护，方案 A）──
    // 初始化时缓存的后端设备限制；后端未上报的字段为 0（调用方兜底）
    const rhi::device_info& device_limits() const { return limits_; }

    // 切分预算（float 元素数）：单个 storage buffer 上限换算；
    // 后端未上报（0）或异常小时用 16M 兜底
    size_t max_tile_elements() const {
        constexpr size_t k_fallback = 16 * 1024 * 1024;
        if (limits_.max_storage_buffer_size == 0) return k_fallback;
        size_t by_ssbo = limits_.max_storage_buffer_size / sizeof(float);
        return std::min(k_fallback, by_ssbo);
    }

    // ── 显存监控（自旧分支 gpu 路径迁移；实现见 compute_context_vram.cpp）──
    struct vram_info {
        size_t total_bytes = 0;
        size_t used_bytes = 0;
        int usage_pct = -1;  // 0-100 percentage; -1 if unavailable
    };
    // 查询当前显存使用；仅 GL 后端可用（NVX 扩展 → DXGI 回退），失败返回 false
    bool query_vram(vram_info& out);

private:
    // 释放显存监控器（GL 上下文关闭前调用，shutdown() 转发）
    void release_vram_monitor();
    // R2：创建后端缓冲池 + dispatcher set_pool_linkage（compute_context_vram.cpp）
    void setup_buffer_pool();
    // R2：退役并释放缓冲池（shutdown 在上下文销毁前调用）
    void release_buffer_pool();

    // ── T16：设备发布（RHI 服务定位器）────────────────────────────────────
    // 目的：让「惰性解析进程级活跃设备」的消费者在生产调用链上真能解析到设备。
    // 典型消费者是 DX12 的 perf_timeline 后端（src/rhi_dx12/dx12_backend_register.cpp
    // 的 resolve_active_dx12_target 走 rhi::get_active_device()）：v3 纯 compute 路径
    // 与 bench 此前从不调 set_active_device ⇒ 时间轴恒不可用、timeline 恒为空。
    //
    // 边界与安全，逐条：
    //   1) 方向 AI -> rhi，合规；rhi 侧的解析契约与 dx12_backend_register.cpp 一字未改。
    //   2) 幂等：同一设备重复发布不产生副作用（RHI 侧该函数就是一次指针赋值，天然后写
    //      覆盖前写）；因此宿主（UI/CV）已发布过的情形再被发布一次，行为等价。
    //   3) 契约保护：本对象只覆盖「本就为空、或正是自己发布的那个设备」的槽位。
    //      槽位被别的宿主占着（例如 UI 适配器发布的另一个设备）时不抢占 —— 那会把
    //      既有宿主路径的活设备换掉，属于改变既有行为，不做。
    //   4) 生命周期：shutdown 出口先撤销再销毁设备（顺序见 shutdown 首行），故关闭后
    //      get_active_device() 不会返回悬垂指针；撤销同样只回收自己发布的那一次。
    //   5) GL 后端不发布：GL 的 UI 资源路径把「无活跃设备」当作安全降级信号
    //      （src/UI/rhi/glyph_atlas.cpp 无设备即报错返回、src/UI/rhi/rhi_ui_font_impl.cpp
    //      按活跃设备后端分支处理 legacy GL 纹理），而这类界面控件的 GL 上下文与
    //      compute 上下文并不保证同线程 current。发布 GL 设备会把这条既有的安全降级
    //      翻成「拿到设备后去创建纹理」，属改变既有 UI 宿主行为，故不做；时间轴的唯一
    //      消费方（DX12 惰性解析）也不认 GL。代价：GL 机型上时间轴保持不可用（本来
    //      也没有 GL 时间戳实现），不伪造。
    void publish_active_device() {
        if (!device_) return;
        if (backend_ == rhi::backend_type::opengl) return;
        rhi::device* cur = rhi::get_active_device();
        if (cur != nullptr && cur != device_.get()) {
            // 槽位被其它宿主占有：不抢占、不记录（withdraw 时也不会误清别人的）。
            return;
        }
        rhi::set_active_device(device_.get());
        published_device_ = device_.get();
    }

    void withdraw_active_device() {
        if (published_device_ == nullptr) return;
        if (rhi::get_active_device() == published_device_) {
            rhi::set_active_device(nullptr);
        }
        published_device_ = nullptr;
    }

public:
    // ── 显存预算（大图保护，方案 1.4）──
    // 设置显存预算上限（字节）；<=0 表示不限制
    void set_memory_limit(size_t bytes) { memory_limit_ = bytes; }
    size_t memory_limit() const { return memory_limit_; }

    // 估算本轮所需总字节，并判定是否超预算（超预算 → 该算子改走 CPU）
    bool exceeds_budget(size_t estimated_bytes) const {
        if (memory_limit_ == 0) return false;
        return estimated_bytes > memory_limit_;
    }

    // ── GPU 缓冲分配（R2：优先走后端缓冲池 acquire，shared_ptr 删除器归还池）──
    // @return 分配失败（显存不足）返回空 shared_ptr，调用方应回退 CPU
    // 实现迁至 compute_context_vram.cpp（需池完整类型；池未接入时回退直接创建）
    std::shared_ptr<rhi::buffer> create_gpu_buffer(size_t size_bytes);

    // 为主要单元分配 GPU 张量缓冲 + 布局标记
    // dtype 缺省显式 fp32（P0 铁律：OFF 轨所有调用走缺省分支零变化；
    // ON 轨 fp16 由 P2 起在调用点显式下传——届时再评估是否改为跟随精度状态）
    // @return 成功 true；失败（未初始化/显存不足）false，buf 保持空
    bool allocate_gpu_tensor(gpu::GpuTensor& gt, size_t element_count,
                             LayoutKind layout = LayoutKind::image,
                             gpu::GpuDType dtype = gpu::GpuDType::fp32) {
        if (!available()) return false;
        if (element_count == 0) return false;
        // 分配字节随 dtype（fp32 = element_count*4，与旧公式逐位相同；
        // fp16 = ceil(element_count/2)*4 —— 按 word 取整，奇数长度末字半空仍占
        // 整字，否则写端按 word 落盘越界，见 GpuTensor::size_bytes 注释）
        const size_t total_bytes = [&]() -> size_t {
            if (dtype == gpu::GpuDType::fp16) {
                return ((element_count + 1) / 2) * sizeof(uint32_t);
            }
            return element_count * sizeof(float);
        }();
        if (exceeds_budget(total_bytes)) return false;
        // T3：worker 纯投递后无 GL 上下文，缓冲分配整段投递到 GL 执行线程，
        // 避开缓冲池内裸 GL 调用（glGetError / vram 采样）在非上下文线程上执行。
        // 仅当「开启且有执行线程且本线程非执行线程」时投递；DX12 / 关闭态 / 无执行线程
        // 一律原地执行，与既有路径逐位一致（gl_post 在无 owner 时不执行 fn，故须显式分流）。
        std::shared_ptr<rhi::buffer> buf;
        auto& ex = rhi::opengl::gl_submit_executor::instance();
        if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
            rhi::opengl::gl_post([&] { buf = create_gpu_buffer(total_bytes); });
        } else {
            buf = create_gpu_buffer(total_bytes);
        }
        if (!buf) {
            last_error_ = "GPU 缓冲分配失败（显存不足）";
            // 大图切分保护诊断：失败时输出当前显存水位
            vram_info vi;
            if (query_vram(vi)) {
                print(MES::_war, "<NN_Compute> GPU 缓冲分配失败: 请求 ",
                      total_bytes / (1024 * 1024), "MB, 显存 ",
                      vi.used_bytes / (1024 * 1024), "/", vi.total_bytes / (1024 * 1024), "MB");
            }
            return false;
        }
        // 大缓冲分配记录（≥64MB，_log 级别：写盘、默认过滤）
        if (total_bytes >= 64 * 1024 * 1024) {
            vram_info vi;
            if (query_vram(vi)) {
                print(MES::_log, "<NN_Compute> 大缓冲分配 ",
                      total_bytes / (1024 * 1024), "MB, 显存 ",
                      vi.used_bytes / (1024 * 1024), "/", vi.total_bytes / (1024 * 1024), "MB");
            }
        }
        gt.set_buffer(std::move(buf), element_count, layout, dtype);
        return true;
    }

    // 上传 host_data → GPU buffer（GPU 缓冲必须在 host 可写/暂存）
    // P2 转换收口①：**转换判定以 gt.dtype() 为唯一权威**（dtype 形参保留兼容、
    // 不参与运算——上传字节数恒为 gt.size_bytes()，全部既有单参调用点在
    // gt 为 fp16 时自动走转换；错配检查会把「分配 fp16 + 单参上传」的正常
    // 调用误拦，实测 15/16 红后撤销）。
    // fp16：host（恒 fp32）先经 core::pack_half2x16 打包进临时缓冲再上传；
    // note_bytes_up / note_batch_io 口径 = gt.size_bytes()（fp16 自动减半）。
    bool upload_to_gpu(gpu::GpuTensor& gt,
                       gpu::GpuDType /*dtype*/ = gpu::GpuDType::fp32) {
        if (!device_ || !gt.buffer_ptr() || !gt.has_host()) return false;
        // fp16 转换缓冲为函数内局部量：device::upload_buffer_to_gpu 在返回前已把
        // 数据 memcpy 进常驻映射暂存（dx12_device.h 批内入队亦然），窗口内无
        // 延迟读取 ⇒ 局部缓冲生命周期安全（方案 §10 关键陷阱）。
        std::vector<uint32_t> packed_fp16;
        const void* up_data = gt.host_data().data();
        if (gt.dtype() == gpu::GpuDType::fp16) {
            const size_t n = gt.element_count();
            packed_fp16.assign((n + 1) / 2, 0u);
            core::pack_half2x16(gt.host_data().data(), n, packed_fp16.data());
            up_data = packed_fp16.data();
        }
        // T-P1A：Compute 段（is_batching）内的任何上传都是违规 IO，记 batch_io("upload")。
        // 与 ensure_params_on_gpu 的 weight_upload 分开计数（权重上传会同时被两处看到，
        // 但 Prologue 批外上传不记 batch_io —— 门禁只看批内）。
        // 上传本身走暂存缓冲直接写盘，无需 flush_batch_if_active（下载才需要）。
        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            diagnostics::note_batch_io("upload", gt.size_bytes());
        }
        if (!device_->upload_buffer_to_gpu(
                gt.buffer_ptr(), up_data, gt.size_bytes())) {
            last_error_ = "上传数据到 GPU 失败";
            return false;
        }
        // T-P0 观测：上传字节累计（口径 = size_bytes；fp16 张量自动为 2B/元素）。
        // 批外（Prologue）上传只记 bytes_up，不记 batch_io。
        diagnostics::note_bytes_up(gt.size_bytes());
        // DX1：Prologue 批量窗口内的上传计数（含源输入与权重；仅观测）
        if (diagnostics::in_prologue_upload()) {
            diagnostics::note_prologue_upload(gt.size_bytes());
        }
        return true;
    }

    // ── DX1：Prologue 批量上传窗口（透传 rhi::device；GL 等为 no-op）──
    // begin 与 end 之间的 upload_to_gpu 在 DX12 上只入队，end 时一次三段提交
    // （各阶段一次 fence wait）。end 返回后窗口内上传必须对后续计算可见。
    bool begin_upload_batch() {
        if (!device_) return false;
        return device_->begin_upload_batch();
    }
    bool end_upload_batch() {
        if (!device_) return false;
        return device_->end_upload_batch();
    }
    // 当前是否已在批量上传窗口内（upload_batch_scope 嵌套时外层持有窗口）
    bool is_upload_batch_active() const {
        return device_ && device_->is_upload_batch_active();
    }

    // RAII：构造开批量上传窗口，析构必 end（保证 begin/end 配对，早退不泄漏 pending）。
    // R3 嵌套安全：若外层已开窗，本 scope 为 no-op —— 避免内层 begin 触发
    // flush_pending 拆散本应合并的窗口（多上游预传 / drain 循环依赖此语义）。
    class upload_batch_scope {
    public:
        explicit upload_batch_scope(compute_context& ctx) : ctx_(ctx) {
            if (ctx_.is_upload_batch_active()) {
                active_ = false;  // 已在外层窗口内：不嵌套 begin/end
            } else {
                active_ = ctx_.begin_upload_batch();
            }
        }
        ~upload_batch_scope() {
            if (active_) (void)ctx_.end_upload_batch();
        }
        upload_batch_scope(const upload_batch_scope&) = delete;
        upload_batch_scope& operator=(const upload_batch_scope&) = delete;
        bool active() const { return active_; }

    private:
        compute_context& ctx_;
        bool active_;
    };

    // 读回 GPU buffer → host_data（下载后恢复 CPU 镜像）
    // P2 转换收口②：**展开判定以 gt.dtype() 为唯一权威**（dtype 形参保留兼容、
    // 不参与运算，理由同 upload_to_gpu）。
    // fp16：读 packed → unpack 成 fp32 进 host —— **loss / CPU 下游永远拿到 fp32**
    //（方案 §3.1 终端预测行）。
    bool download_from_gpu(gpu::GpuTensor& gt,
                           gpu::GpuDType /*dtype*/ = gpu::GpuDType::fp32) {
        if (!device_ || !gt.buffer_ptr()) return false;
        // 批内读回：若处于批次录制（batch 尚未提交），先 flush_batch_if_active()
        // 提交并执行已录制命令，确保目标 buffer 已被写入再下载（修复批内下载陈旧数据）。
        // 上传(upload_to_gpu)走暂存缓冲直接写盘无需 flush，故仅下载处处理。
        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            dispatcher_->flush_batch_if_active();
            // T-P0 观测：flush 次数 + Compute 段违规下载计数（仅观测，不改控制流）
            diagnostics::note_batch_flush();
            diagnostics::note_batch_io("download", gt.size_bytes());
        }
        const size_t n = gt.element_count();
        if (!gt.has_host() && n > 0) {
            gt.host_data().resize(n, 0.0f);
        }
        if (gt.dtype() == gpu::GpuDType::fp16) {
            // packed 临时缓冲：device 下载在其返回前完成 readback memcpy（同步语义，
            // 同 upload 侧），局部缓冲生命周期安全；奇数长度末字高半字半空，
            // size_bytes 恰好截到最后一个有效元素为止。
            std::vector<uint32_t> packed_fp16((n + 1) / 2, 0u);
            if (!device_->download_buffer_from_gpu(
                    gt.buffer_ptr(), packed_fp16.data(), gt.size_bytes())) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
            core::unpack_half2x16(packed_fp16.data(), n, gt.host_data().data());
        } else {
            if (!device_->download_buffer_from_gpu(
                    gt.buffer_ptr(), gt.host_data().data(), gt.size_bytes())) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
        }
        // T-P0 观测：下载字节累计（成功才计；口径 = size_bytes；fp16 自动减半）
        diagnostics::note_bytes_down(gt.size_bytes());
        return true;
    }

    // T10：GPU 结果直写调用方缓冲（通用读回入口，消除 host 中间镜像的二次拷贝）。
    // 与 download_from_gpu 的语义逐条对齐：
    // - 批内读回先 flush_batch_if_active()，并记 note_batch_flush 与
    //   note_batch_io("download", gt.size_bytes())；
    // - fp32 直接写 dst；fp16 先读 packed 到局部缓冲，再 unpack_half2x16 展开成 fp32 写 dst；
    // - 成功记 note_bytes_down(gt.size_bytes())（fp16 自动减半）；
    // - 失败设 last_error_ 并返回 false。
    // 差异只有两点：
    // 1) 不读写 gt.host_data_，下载后主机镜像不会自动填充（需要镜像仍走 download_from_gpu）；
    // 2) 先做容量校验：dst 必须非空且 dst_elements >= gt.element_count()，校验失败在
    //    批门禁之前返回 false（不 flush、不记账），只设 last_error_。
    // 调用方按 shape 先构造目标（如 Tensor(shape)），把 data()/size() 传入即可零二次拷贝。
    bool download_from_gpu_into(gpu::GpuTensor& gt, float* dst, size_t dst_elements) {
        if (!device_ || !gt.buffer_ptr()) return false;
        const size_t n = gt.element_count();
        if (dst == nullptr || dst_elements < n) {
            last_error_ = "目标缓冲为空或容量不足（需 " + std::to_string(n) + " 个 float）";
            return false;
        }
        // 批内读回：与 download_from_gpu 同门禁，先提交并执行已录制命令再下载
        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            dispatcher_->flush_batch_if_active();
            diagnostics::note_batch_flush();
            diagnostics::note_batch_io("download", gt.size_bytes());
        }
        if (gt.dtype() == gpu::GpuDType::fp16) {
            // packed 临时缓冲：device 下载在返回前完成 readback memcpy（同步语义，
            // 同 download_from_gpu），局部缓冲生命周期安全
            std::vector<uint32_t> packed_fp16((n + 1) / 2, 0u);
            if (!device_->download_buffer_from_gpu(
                    gt.buffer_ptr(), packed_fp16.data(), gt.size_bytes())) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
            core::unpack_half2x16(packed_fp16.data(), n, dst);
        } else {
            if (!device_->download_buffer_from_gpu(
                    gt.buffer_ptr(), dst, gt.size_bytes())) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
        }
        diagnostics::note_bytes_down(gt.size_bytes());
        return true;
    }

    // DX2：多缓冲合并读回（Detect 三图等）。调用方须已关批（不在 Compute 段）。
    // 语义 = 对每个 gt 依次 download_from_gpu（含 host 分配与 bytes 记账），
    // 但底层走 device::download_buffers_from_gpu 一次三段提交（DX12 fence 3N→3）。
    // 若任一张失败，返回 false（已成功的保持已下载状态）。
    bool download_from_gpu_multi(std::vector<gpu::GpuTensor>& gts) {
        if (gts.empty()) return true;
        if (!device_) return false;

        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            // 与单张路径同门禁：批内读回先 flush（会记 flush + batch_io，目标仍应为 0）
            dispatcher_->flush_batch_if_active();
            diagnostics::note_batch_flush();
        }

        std::vector<rhi::device::download_request> reqs;
        reqs.reserve(gts.size());
        // P2 转换收口②：fp16 张量经临时 packed 缓冲读回再 unpack 成 fp32 进 host。
        // reserve 先行：packed_store.back().data() 指针随 reqs 传出，扩容会使指针失效。
        std::vector<std::vector<uint32_t>> packed_store;
        packed_store.reserve(gts.size());
        uint64_t total_bytes = 0;
        for (auto& gt : gts) {
            if (!gt.buffer_ptr()) return false;
            const size_t n = gt.element_count();
            if (!gt.has_host() && n > 0) {
                gt.host_data().resize(n, 0.0f);
            }
            if (was_batching) {
                diagnostics::note_batch_io("download", gt.size_bytes());
            }
            if (gt.dtype() == gpu::GpuDType::fp16) {
                packed_store.emplace_back((n + 1) / 2, 0u);
                reqs.push_back({gt.buffer_ptr(), packed_store.back().data(),
                                gt.size_bytes()});
            } else {
                reqs.push_back({gt.buffer_ptr(), gt.host_data().data(),
                                gt.size_bytes()});
            }
            total_bytes += gt.size_bytes();
        }

        if (gts.size() == 1) {
            if (!device_->download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data,
                                                   reqs[0].size)) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
        } else {
            if (!device_->download_buffers_from_gpu(reqs)) {
                last_error_ = "从 GPU 批量下载数据失败";
                return false;
            }
        }

        // fp16 → fp32 展开（成功后才写 host；失败保持原状与改前一致语义）
        for (size_t i = 0, pk = 0; i < gts.size(); ++i) {
            if (gts[i].dtype() != gpu::GpuDType::fp16) continue;
            core::unpack_half2x16(packed_store[pk].data(),
                                  gts[i].element_count(),
                                  gts[i].host_data().data());
            ++pk;
        }

        diagnostics::note_bytes_down(total_bytes);
        diagnostics::note_multi_download(total_bytes);
        return true;
    }

    // N3：按指针列表的 multi 下载（Epilogue 收集全网 pending 参数梯度后一次读回；
    // 与引用版同语义，fence 3N→3）。调用方须已关批。
    bool download_from_gpu_multi_ptrs(const std::vector<gpu::GpuTensor*>& gts) {
        if (gts.empty()) return true;
        if (!device_) return false;

        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            dispatcher_->flush_batch_if_active();
            diagnostics::note_batch_flush();
        }

        std::vector<rhi::device::download_request> reqs;
        reqs.reserve(gts.size());
        // P2 转换收口②：同 download_from_gpu_multi（reserve 防 packed 指针失效）
        std::vector<std::vector<uint32_t>> packed_store;
        packed_store.reserve(gts.size());
        uint64_t total_bytes = 0;
        for (auto* gtp : gts) {
            if (!gtp || !gtp->buffer_ptr()) return false;
            const size_t n = gtp->element_count();
            if (!gtp->has_host() && n > 0) {
                gtp->host_data().resize(n, 0.0f);
            }
            if (was_batching) {
                diagnostics::note_batch_io("download", gtp->size_bytes());
            }
            if (gtp->dtype() == gpu::GpuDType::fp16) {
                packed_store.emplace_back((n + 1) / 2, 0u);
                reqs.push_back({gtp->buffer_ptr(), packed_store.back().data(),
                                gtp->size_bytes()});
            } else {
                reqs.push_back({gtp->buffer_ptr(), gtp->host_data().data(),
                                gtp->size_bytes()});
            }
            total_bytes += gtp->size_bytes();
        }

        if (gts.size() == 1) {
            if (!device_->download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data,
                                                   reqs[0].size)) {
                last_error_ = "从 GPU 下载数据失败";
                return false;
            }
        } else {
            if (!device_->download_buffers_from_gpu(reqs)) {
                last_error_ = "从 GPU 批量下载数据失败";
                return false;
            }
        }

        // fp16 → fp32 展开（同单张路径）
        for (size_t i = 0, pk = 0; i < gts.size(); ++i) {
            if (!gts[i] || gts[i]->dtype() != gpu::GpuDType::fp16) continue;
            core::unpack_half2x16(packed_store[pk].data(),
                                  gts[i]->element_count(),
                                  gts[i]->host_data().data());
            ++pk;
        }

        diagnostics::note_bytes_down(total_bytes);
        // N3：Epilogue 参数梯度读回**不计** multi_dl（该计数保留给 Detect 等批外
        // 业务路径的合并读回观测；门禁要求 multi_dl 保持 0）。
        return true;
    }

    // ── CPU/GPU 对拍调试开关（算子数值验证用）──
    bool& cpu_gpu_debug() { return cpu_gpu_debug_; }
    bool cpu_gpu_debug() const { return cpu_gpu_debug_; }

private:
    compute_context() = default;
    ~compute_context() { withdraw_active_device(); release_vram_monitor(); }
    compute_context(const compute_context&) = delete;
    compute_context& operator=(const compute_context&) = delete;

    // RAII 精度状态可置位/复位私有成员 fp16_storage_
    friend class precision_scope;

    // （已删除）本地 select_best_backend：后端选择与回退已下沉 RHI
    // context_factory::create_with_fallback（见文件头职责注释）

    bool initialized_ = false;
    rhi::backend_type backend_ = rhi::backend_type::none;
    std::unique_ptr<rhi::context> context_;
    std::shared_ptr<rhi::device> device_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    // R2：后端缓冲池（GL/DX12；未接入时为空 ⇒ create_gpu_buffer 直接创建、
    // end_batch_submit 无池联动 ⇒ 描述符缓存保守 clear —— 与改前一致）
    std::shared_ptr<rhi::buffer_pool> buffer_pool_;
    std::string last_error_;
    rhi::device_info limits_;   // 初始化时缓存的设备限制（大图切分保护）
    void* vram_mon_ = nullptr;  // 显存监控器（gl_vram_monitor*，GPU 专属 TU 内管理）
    size_t memory_limit_ = 0;   // 0=不限制
    bool cpu_gpu_debug_ = false;
    // T7-fusion-evidence（阻塞2）：上下文世代计数（见 generation() 注释）。
    // shutdown() +1、成功 initialize() +1 ⇒ 世代严格单调、只在生命周期边界变化。
    std::uint64_t generation_ = 0;
    // T16：本对象最近一次经 publish_active_device() 写进 RHI 活跃设备槽位的那一个设备
    // （只用于 shutdown/析构时精确撤销自己发布的那一次；nullptr = 本对象未曾发布）。
    rhi::device* published_device_ = nullptr;
    // 混合精度：fp16 存储激活标志（P0 管道；缺省 false = OFF 轨现状位级一致）。
    // 由 precision_scope 置位/恢复（T13 起嵌套安全）；v1 DAGTrainer::run 与 v3 Trainer
    // run 生活期内可为 true；推理不构造 scope 时恒 false。P0 仅状态+查询，消费在 P2。
    bool fp16_storage_ = false;
};

// ── 精度 scope（RAII，方案 §2.2/§3.3 #6；T13 起嵌套安全）──
// 构造：activate=true 置位单例 fp16_storage_；activate=false 不置位（保持既有 no-op 语义，
//       外层已置位时也不改动它）。
// 析构：恢复构造前状态（旧实现无条件复位 false，内层 scope 析构会把外层 scope 的 fp16
//       存储状态打回 fp32；T13 起改为保存/恢复，v1/v3 推理既有单层 scope 行为不变）。
// 拷贝/赋值删除（RAII 独占生命周期）。
// 用法（dag_trainer.cpp run 入口 / v3 trainer init）：
//   const bool autocast_gpu = cfg.autocast && cfg.device != compute_device::CPU;
//   if (cfg.autocast && cfg.device == compute_device::CPU)
//       print(MES::_war, "autocast 仅 GPU 路径生效，本设备 no-op");
//   compute::precision_scope precision_scope(autocast_gpu);
// autocast=0 ⇒ activate=false ⇒ 全程 fp16_storage_ 恒 false ⇒ 与现状位级一致（C1）。
class precision_scope {
public:
    explicit precision_scope(bool activate)
        : ctx_(compute_context::instance()), prev_(ctx_.fp16_storage_) {
        if (activate) ctx_.fp16_storage_ = true;
    }
    ~precision_scope() { ctx_.fp16_storage_ = prev_; }
    precision_scope(const precision_scope&) = delete;
    precision_scope& operator=(const precision_scope&) = delete;

    // 本 scope 活跃期间精度状态是否为 fp16 存储
    bool active() const { return ctx_.fp16_storage_; }

private:
    compute_context& ctx_;
    bool prev_ = false;  // 进入本 scope 前的 fp16_storage_（T13 嵌套安全）
};

} // namespace AI::neural_network::compute