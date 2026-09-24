// compute_context.h - 神经网络分支 GPU 计算上下文（单例）
//
// 职责：
// - 选择并初始化最优 RHI 后端（Win 优先 DX12 → GL，后备选已注册后端）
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
#include "../../../message/print.hpp"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/gpu_tensor.h"

// R2：缓冲池仅需前向声明（完整类型只在 GPU 专属 TU 中使用）
namespace rhi { class buffer_pool; }

namespace AI::neural_network::compute {

// 计算上下文（单例）
class compute_context {
public:
    // 获取单例
    static compute_context& instance() {
        static compute_context ctx;
        return ctx;
    }

    // 初始化：按 preferred 优先，否则自动选最优后端；已初始化则忽略
    // @return true 成功且 GPU 可用；false 初始化失败（算子应回退 CPU）
    bool initialize(rhi::backend_type preferred = rhi::backend_type::none) {
        if (initialized_) return true;

        rhi::backend_type bt = (preferred != rhi::backend_type::none)
            ? preferred : select_best_backend();
        if (bt == rhi::backend_type::none) {
            last_error_ = "没有可用的 GPU 后端";
            return false;
        }

        try {
            context_ = rhi::context_factory::create(bt);
        } catch (const std::exception& e) {
            last_error_ = std::string("创建上下文失败: ") + e.what();
            return false;
        }
        if (!context_ || !context_->initialize()) {
            last_error_ = "上下文初始化失败";
            return false;
        }

        backend_ = bt;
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
        return true;
    }

    // 关闭并释放 GPU 资源（进程退出/显式调用）
    void shutdown() {
        dispatcher_.reset();   // 先断池联动回调（捕获 buffer_pool_ 的 shared_ptr）
        release_buffer_pool(); // 池内缓冲须在 GL/DX 上下文销毁前物理回收
        device_.reset();
        release_vram_monitor();
        if (context_) context_->shutdown();
        context_.reset();
        initialized_ = false;
    }

    // GPU 是否可用（初始化成功且符合大图预算前置）
    bool available() const { return initialized_ && device_ && dispatcher_; }

    // 当前后端类型
    rhi::backend_type backend() const { return backend_; }

    // 访问设备与调度器
    std::shared_ptr<rhi::device> device() const { return device_; }
    rhi::compute_shader_dispatcher* dispatcher() const { return dispatcher_.get(); }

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
    // @return 成功 true；失败（未初始化/显存不足）false，buf 保持空
    bool allocate_gpu_tensor(gpu::GpuTensor& gt, size_t element_count,
                             LayoutKind layout = LayoutKind::image) {
        if (!available()) return false;
        if (element_count == 0) return false;
        if (exceeds_budget(element_count * sizeof(float))) return false;
        auto buf = create_gpu_buffer(element_count * sizeof(float));
        if (!buf) {
            last_error_ = "GPU 缓冲分配失败（显存不足）";
            // 大图切分保护诊断：失败时输出当前显存水位
            vram_info vi;
            if (query_vram(vi)) {
                print(MES::_war, "<NN_Compute> GPU 缓冲分配失败: 请求 ",
                      element_count * sizeof(float) / (1024 * 1024), "MB, 显存 ",
                      vi.used_bytes / (1024 * 1024), "/", vi.total_bytes / (1024 * 1024), "MB");
            }
            return false;
        }
        // 大缓冲分配记录（≥64MB，_log 级别：写盘、默认过滤）
        if (element_count * sizeof(float) >= 64 * 1024 * 1024) {
            vram_info vi;
            if (query_vram(vi)) {
                print(MES::_log, "<NN_Compute> 大缓冲分配 ",
                      element_count * sizeof(float) / (1024 * 1024), "MB, 显存 ",
                      vi.used_bytes / (1024 * 1024), "/", vi.total_bytes / (1024 * 1024), "MB");
            }
        }
        gt.set_buffer(std::move(buf), element_count, layout);
        return true;
    }

    // 上传 host_data → GPU buffer（GPU 缓冲必须在 host 可写/暂存）
    bool upload_to_gpu(gpu::GpuTensor& gt) {
        if (!device_ || !gt.buffer_ptr() || !gt.has_host()) return false;
        // T-P1A：Compute 段（is_batching）内的任何上传都是违规 IO，记 batch_io("upload")。
        // 与 ensure_params_on_gpu 的 weight_upload 分开计数（权重上传会同时被两处看到，
        // 但 Prologue 批外上传不记 batch_io —— 门禁只看批内）。
        // 上传本身走暂存缓冲直接写盘，无需 flush_batch_if_active（下载才需要）。
        const bool was_batching = (dispatcher_ && dispatcher_->is_batching());
        if (was_batching) {
            diagnostics::note_batch_io("upload", gt.size_bytes());
        }
        if (!device_->upload_buffer_to_gpu(
                gt.buffer_ptr(), gt.host_data().data(), gt.size_bytes())) {
            last_error_ = "上传数据到 GPU 失败";
            return false;
        }
        // T-P0 观测：上传字节累计（口径 = size_bytes = element_count*sizeof(float)）。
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
    bool download_from_gpu(gpu::GpuTensor& gt) {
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
        if (!gt.has_host() && gt.element_count() > 0) {
            gt.host_data().resize(gt.element_count(), 0.0f);
        }
        if (!device_->download_buffer_from_gpu(
                gt.buffer_ptr(), gt.host_data().data(), gt.size_bytes())) {
            last_error_ = "从 GPU 下载数据失败";
            return false;
        }
        // T-P0 观测：下载字节累计（成功才计；口径 = size_bytes）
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
        uint64_t total_bytes = 0;
        for (auto& gt : gts) {
            if (!gt.buffer_ptr()) return false;
            if (!gt.has_host() && gt.element_count() > 0) {
                gt.host_data().resize(gt.element_count(), 0.0f);
            }
            if (was_batching) {
                diagnostics::note_batch_io("download", gt.size_bytes());
            }
            reqs.push_back({gt.buffer_ptr(), gt.host_data().data(), gt.size_bytes()});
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
        uint64_t total_bytes = 0;
        for (auto* gtp : gts) {
            if (!gtp || !gtp->buffer_ptr()) return false;
            if (!gtp->has_host() && gtp->element_count() > 0) {
                gtp->host_data().resize(gtp->element_count(), 0.0f);
            }
            if (was_batching) {
                diagnostics::note_batch_io("download", gtp->size_bytes());
            }
            reqs.push_back({gtp->buffer_ptr(), gtp->host_data().data(), gtp->size_bytes()});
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
    ~compute_context() { release_vram_monitor(); }
    compute_context(const compute_context&) = delete;
    compute_context& operator=(const compute_context&) = delete;

    // 选择最优后端：Win 优先 DX12 → GL，其次按已注册顺序兜底
    rhi::backend_type select_best_backend() {
        std::vector<rhi::backend_type> priority;
        const auto& reg = rhi::backend_registry::instance();
#if defined(_WIN32) || defined(_WIN64)
        priority = { rhi::backend_type::directx12, rhi::backend_type::opengl };
#else
        priority = { rhi::backend_type::opengl };
#endif
        for (auto bt : priority) {
            if (reg.is_backend_registered(bt)) return bt;
        }
        // 兜底：取第一个已注册后端
        auto types = reg.get_registered_types();
        return types.empty() ? rhi::backend_type::none : types.front();
    }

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
};

} // namespace AI::neural_network::compute