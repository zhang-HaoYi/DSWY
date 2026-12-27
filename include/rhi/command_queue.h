#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file command_queue.h
 * @brief 命令录制→提交→执行完整流程
 *
 * 定义 RHI 命令系统的核心组件，涵盖从命令录制、提交到执行的
 * 完整流水线：
 *
 * 
 * command_recorder（录制命令）
 *        ↓ extract_commands()
 * command_batch（命令批次）
 *        ↓ submit()
 * command_queue（队列调度｜抽象门面，内部持有 submitter）
 *        ↓ submitter（提交通道：按后端路由 gl_submitter / dx12_submitter）
 *              ↓ dequeue()/执行
 * command_executor / command_buffer（GPU 命令执行）
 * 
 *
 * ## 抽象化说明（L2-A）
 *
 * - command_queue 升级为【抽象门面】：其语义 = 「提交一批命令并交由后端执行」，
 *   本身不含具体 GPU/CPU 排队逻辑，内部链式持有 submitter（实际提交通道）转发调用。
 * - submitter 为抽象提交通道基类；gl_submitter 是软实现（现行 CPU 优先级队列 +
 *   批尾同步），DX 端 dx12_submitter（见 directx12/dx12_command_queue.h）为硬实现。
 * - command_queue 默认构造路由到软实现 gl_submitter（可值持有、后端无关），
 *   保证 dispatcher（compute_shader）与 GL 批处理行为零回归；DX 三队列重叠
 *   不依赖 dispatcher 批次（上传/读回直接走 COPY 队列）。
 *
 * ### 线程安全模型
 *
 * - command_recorder：线程独占（建议每线程一个实例）
 * - command_queue/submitter：线程安全，支持多线程提交
 * - command_executor：通常在渲染线程中调用
 * - threaded_renderer：封装了工作线程录制 + 主线程执行的模式
 *
 * @see rhi::command_recorder
 * @see rhi::command_queue
 * @see rhi::submitter
 * @see rhi::gl_submitter
 * @see rhi::command_executor
 * @see rhi::threaded_renderer
 */

#include "types.h"
#include "resources.h"
#include "../message/print.hpp"
#include <memory>
#include <vector>
#include <queue>
#include <deque>
#include <mutex>
#include <functional>
#include <atomic>
#include <string>
#include <future>
#include <chrono>
#include <condition_variable>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    /**
     * @brief 命令类型枚举
     *
     * 定义所有支持的 GPU 命令类型，涵盖图形绘制、计算调度、
     * 资源管理及自定义扩展。
     */
    enum class command_type {
        draw,                       ///< 绘制（非索引）
        draw_indexed,               ///< 索引绘制
        dispatch,                   ///< 计算调度
        bind_pipeline,              ///< 绑定管线
        bind_vertex_buffer,         ///< 绑定顶点缓冲
        bind_index_buffer,          ///< 绑定索引缓冲
        set_viewport,               ///< 设置视口
        set_scissor,                ///< 设置裁剪矩形
        push_constants,             ///< 推送常量
        resource_barrier,           ///< 资源屏障
        copy_buffer,                ///< 复制缓冲
        clear_color,                ///< 清除颜色
        begin_render_pass,          ///< 开始渲染通道
        end_render_pass,            ///< 结束渲染通道
        custom                      ///< 自定义命令
    };

    /**
     * @brief 已录制的命令
     *
     * 表示一条已录制的 GPU 命令，包含命令类型、参数及调试信息。
     * 支持自定义命令的回调执行。
     */
    struct recorded_command {
        command_type type;                          ///< 命令类型
#ifndef NDEBUG
        // 命令名称（调试用）。V4：仅 Debug 构建保留——Release 每条命令省一次
        // 字符串构造/拷贝（record_custom 的调试名多数超 SSO，逐条堆分配）。
        std::string name;
#endif
        uint64_t timestamp = 0;                     ///< 录制时间戳
        uint32_t vertex_count = 0;                  ///< draw 命令的顶点数
        uint32_t index_count = 0;                   ///< draw_indexed 命令的索引数
        uint32_t instance_count = 1;                ///< 实例数
        uint32_t group_x = 1, group_y = 1, group_z = 1;  ///< dispatch 命令的工作组

        std::function<void()> custom_executor;      ///< 自定义命令的回调
    };

    /**
     * @brief 命令缓冲录制器
     *
     * 提供线程独占的命令录制接口。录制的命令暂存在本地 vector 中，
     * 通过 extract_commands() 转移所有权后，由 submit() 提交到执行队列。
     *
     * 典型用法：
     * @code
     * command_recorder recorder;
     * recorder.begin();
     * recorder.record_draw(3);
     * recorder.record_draw_indexed(6);
     * recorder.end();
     * queue.submit_recorder(recorder, "frame");
     * @endcode
     */
    class command_recorder {
    public:
        command_recorder() = default;

        /**
         * @brief 开始录制
         *
         * 清空之前的命令列表并设置录制状态。
         * 调用此方法后方可录制命令。
         */
        void begin() {
            is_recording_ = true;
            commands_.clear();
        }

        /**
         * @brief 结束录制
         *
         * 停止录制，不修改命令列表。
         * 之后可调用 extract_commands() 取出命令，或通过
         * submit_recorder() 直接提交。
         */
        void end() {
            is_recording_ = false;
        }

        /**
         * @brief 检查是否正在录制
         * @return true  正在录制
         * @return false 未在录制
         */
        bool is_recording() const { return is_recording_; }

        /**
         * @brief 获取已录制的命令数量
         * @return 命令数量
         */
        size_t get_command_count() const { return commands_.size(); }

        /**
         * @brief 录制绘制命令（非索引）
         * @param vertex_count   顶点数
         * @param instance_count 实例数（默认 1，>1 表示实例化绘制）
         */
        void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::draw;
#ifndef NDEBUG
            cmd.name = "draw";
#endif
            cmd.vertex_count = vertex_count;
            cmd.instance_count = instance_count;
            commands_.push_back(std::move(cmd));
        }

        /**
         * @brief 录制索引绘制命令
         * @param index_count    索引数
         * @param instance_count 实例数（默认 1）
         */
        void record_draw_indexed(uint32_t index_count, uint32_t instance_count = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::draw_indexed;
#ifndef NDEBUG
            cmd.name = "draw_indexed";
#endif
            cmd.index_count = index_count;
            cmd.instance_count = instance_count;
            commands_.push_back(std::move(cmd));
        }

        /**
         * @brief 录制计算调度命令
         * @param group_x X 方向工作组数
         * @param group_y Y 方向工作组数（默认 1）
         * @param group_z Z 方向工作组数（默认 1）
         */
        void record_dispatch(uint32_t group_x, uint32_t group_y = 1, uint32_t group_z = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::dispatch;
#ifndef NDEBUG
            cmd.name = "dispatch";
#endif
            cmd.group_x = group_x;
            cmd.group_y = group_y;
            cmd.group_z = group_z;
            commands_.push_back(std::move(cmd));
        }

        /**
         * @brief 录制资源屏障命令
         *
         * 用于在命令流中插入资源状态转换屏障，
         * 确保资源在不同阶段间的正确同步。
         */
        void record_barrier() {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::resource_barrier;
#ifndef NDEBUG
            cmd.name = "barrier";
#endif
            commands_.push_back(std::move(cmd));
        }

        /**
         * @brief 录制自定义命令
         * @param name     命令名称（调试用）
         * @param executor 自定义执行回调
         *
         * 通过回调函数实现任意 GPU 操作，用于扩展不支持的命令类型。
         */
        void record_custom(const std::string& name, std::function<void()> executor) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::custom;
#ifndef NDEBUG
            cmd.name = name;
#else
            (void)name;  // Release 不保留调试名（V4：省逐条字符串拷贝）
#endif
            cmd.custom_executor = std::move(executor);
            commands_.push_back(std::move(cmd));
        }

        /**
         * @brief 取出已录制的命令列表（转移所有权）
         * @return 命令列表的右值引用
         *
         * 停止录制并将内部命令列表的所有权转移给调用者。
         * 调用后内部命令列表为空，录制状态重置。
         */
        std::vector<recorded_command> extract_commands() {
            is_recording_ = false;
            return std::move(commands_);
        }

        /**
         * @brief 获取只读命令列表
         * @return 命令列表的 const 引用
         */
        const std::vector<recorded_command>& get_commands() const {
            return commands_;
        }

        /**
         * @brief 清空所有已录制的命令并重置状态
         *
         * 丢弃所有已录制的命令，重置录制状态为未录制。
         */
        void reset() {
            commands_.clear();
            is_recording_ = false;
        }

    private:
        bool is_recording_ = false;
        std::vector<recorded_command> commands_;
    };

    /**
     * @brief 命令提交批次
     *
     * 将一组已录制的命令封装为一个批次，附带优先级和调试信息，
     * 提交到 command_queue 后按优先级和提交顺序执行。
     */
    struct command_batch {
        uint64_t batch_id;                          ///< 批次 ID（自动分配）
        std::vector<recorded_command> commands;     ///< 命令列表
        std::string label;                          ///< 批次标签（调试用）
        int priority = 0;                           ///< 优先级（值越小优先级越高）
        std::chrono::steady_clock::time_point submit_time; ///< 提交时间

        /**
         * @brief 获取批次中的命令数
         * @return 命令数量
         */
        size_t get_command_count() const { return commands.size(); }
    };

    /**
     * @brief 队列统计信息（独立为顶层类型，供 submitter 接口与 command_queue 共用）
     */
    struct queue_statistics {
        size_t pending_count;       ///< 待处理批次数
        uint64_t total_submitted;   ///< 累计提交数
        uint64_t total_executed;    ///< 累计执行数
        uint64_t next_batch_id;     ///< 下一个批次 ID
    };

    /**
     * @brief 提交者（提交通道）抽象基类
     *
     * 语义 = 「提交一批命令并交由后端执行」。command_queue 抽象门面链式持有
     * 一个 submitter，将后端无关的调用转发给它。具体提交逻辑按后端实现：
     * - gl_submitter：软实现（CPU 优先级队列 + 批尾同步），渲染/DX 共存可用
     * - dx12_submitter：硬实现（DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence）
     *
     * 现有纯 CPU 优先级队列的全部逻辑已抽象为 gl_submitter（保留线程安全排队 +
     * 优先级队列 + batch_id + 批次提交回调），command_queue 不再内含队列存储。
     */
    class submitter {
    public:
        submitter() = default;
        virtual ~submitter() = default;
        submitter(const submitter&) = delete;
        submitter& operator=(const submitter&) = delete;

        /**
         * @brief 提交命令批次（线程安全）
         * @param batch 命令批次
         * @return true  提交成功
         * @return false 队列已满，批次被丢弃
         */
        virtual bool submit(command_batch batch) = 0;

        /**
         * @brief 便捷方法：提交录制器中的命令为一批次
         * @param recorder 命令录制器（调用后其内部命令列表被转移）
         * @param label    批次标签（空字符串时自动生成）
         * @param priority 批次优先级
         * @return submit() 的返回值
         */
        virtual bool submit_recorder(command_recorder& recorder, const std::string& label = "",
                                     int priority = 0) = 0;

        /**
         * @brief 尝试获取下一个待执行的批次（非阻塞）
         * @return 包含批次的 optional，队列为空时返回 nullopt
         */
        virtual std::optional<command_batch> try_dequeue() = 0;

        /**
         * @brief 阻塞等待并获取下一个待执行的批次
         * @param timeout 超时时间（默认 100ms）
         * @return 包含批次的 optional，超时或队列为空时返回 nullopt
         */
        virtual std::optional<command_batch> wait_dequeue(
            std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) = 0;

        /**
         * @brief 清空队列中所有待处理的批次
         */
        virtual void clear() = 0;

        /**
         * @brief 获取待处理批次数
         * @return 队列中等待执行的批次数量
         */
        virtual size_t get_pending_count() const = 0;

        /**
         * @brief 获取队列统计信息（线程安全）
         * @return queue_statistics 结构体
         */
        virtual queue_statistics get_statistics() const = 0;

        /**
         * @brief 等待所有已提交的批次执行完毕
         */
        virtual void wait_all() = 0;

        /**
         * @brief 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动）
         */
        virtual void set_batch_submit_callback(std::function<void()> cb) = 0;

        // ===== 队列路由与按队列计数（就繁原则：DX12 原生三队列能力在抽象面声明，
        // GL/VK 等单队列后端保留默认空桩，调用方无需按后端宏切接口）=====
        virtual void set_default_queue(command_queue_type /*type*/) {}
        virtual command_queue_type default_queue() const { return command_queue_type::graphics; }
        virtual uint64_t submit_count_to(command_queue_type /*type*/) const { return 0; }
    };

    /**
     * @brief 软实现提交者（GL 端 / 后端无关默认实现）
     *
     * 继承自原 command_queue 的纯 CPU 异步命令队列：线程安全、优先级 + FIFO 排序、
     * batch_id 自动分配、批次提交回调（缓冲池退役联动）。
     *
     * GL 端「就繁原则」映射：三个 command_queue_type（graphics/compute/copy）多对一
     * 全部路由到同一个 gl_submitter（单实例），按提交顺序执行、无并行。
     */
    class gl_submitter : public submitter {
    public:
        gl_submitter(size_t max_pending = 64)
            : max_pending_batches_(max_pending) {}

        /**
         * @brief 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动）
         *
         * 每成功提交一个批次调用一次，由 compute 批处理路径注册为
         * 显存缓冲池的 advance_submit_seq()（每批提交推进提交序号）。
         * 用 std::function 解耦，避免命令队列头文件依赖 AI 模块。
         */
        void set_batch_submit_callback(std::function<void()> cb) override {
            std::lock_guard lock(mutex_);
            batch_submit_cb_ = std::move(cb);
        }

        /**
         * @brief 提交命令批次（线程安全）
         * @param batch 命令批次
         * @return true  提交成功
         * @return false 队列已满，批次被丢弃
         *
         * 将批次放入优先级队列并通知等待的消费者线程。
         * 若队列已达最大容量，丢弃批次并记录警告。
         * 提交成功后触发 batch_submit_cb_（推进缓冲池提交序号）。
         */
        bool submit(command_batch batch) override {
            std::lock_guard lock(mutex_);

            if (pending_batches_.size() >= max_pending_batches_) {
                print(MES::_war, "<GL_CommandQueue> 队列已满，丢弃批次: " + batch.label);
                return false;
            }

            batch.batch_id = next_batch_id_++;
            batch.submit_time = std::chrono::steady_clock::now();
            // V4：有序插入 deque——(priority 升序, batch_id 升序) 全序与旧
            // priority_queue 语义逐位一致；出队端 move-front 零深拷贝（旧实现
            // top() 拷贝出队，每批一次全量深拷贝：string + function + vector 全复制）
            insert_batch_locked(std::move(batch));

            total_submitted_++;
            cv_.notify_one();

            // 批处理联动：每批提交推进显存缓冲池提交序号（无回调时不动作）
            if (batch_submit_cb_) batch_submit_cb_();

            return true;
        }

        /**
         * @brief 便捷方法：提交录制器中的命令为一批次
         * @param recorder 命令录制器（调用后其内部命令列表被转移）
         * @param label    批次标签（空字符串时自动生成）
         * @param priority 批次优先级
         * @return submit() 的返回值
         */
        bool submit_recorder(command_recorder& recorder, const std::string& label = "",
                             int priority = 0) override {
            command_batch batch;
            batch.commands = recorder.extract_commands();
            batch.label = label.empty() ? "batch_" + std::to_string(next_batch_id_) : label;
            batch.priority = priority;
            return submit(std::move(batch));
        }

        /**
         * @brief 尝试获取下一个待执行的批次（非阻塞）
         * @return 包含批次的 optional，队列为空时返回 nullopt
         */
        std::optional<command_batch> try_dequeue() override {
            std::lock_guard lock(mutex_);
            if (pending_batches_.empty()) {
                return std::nullopt;
            }
            // V4：move 出队（deque 头部即全序最小批 = 旧 priority_queue::top 语义）
            command_batch batch = std::move(pending_batches_.front());
            pending_batches_.pop_front();
            total_executed_++;
            return batch;
        }

        /**
         * @brief 阻塞等待并获取下一个待执行的批次
         * @param timeout 超时时间（默认 100ms）
         * @return 包含批次的 optional，超时或队列为空时返回 nullopt
         *
         * 使用条件变量等待，仅在有新批次提交时唤醒。
         */
        std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) override {
            std::unique_lock lock(mutex_);
            if (!cv_.wait_for(lock, timeout, [this] { return !pending_batches_.empty(); })) {
                return std::nullopt;
            }
            command_batch batch = std::move(pending_batches_.front());
            pending_batches_.pop_front();
            total_executed_++;
            return batch;
        }

        /**
         * @brief 清空队列中所有待处理的批次
         *
         * 丢弃所有尚未被取出的批次。已在执行中的批次不受影响。
         */
        void clear() override {
            std::lock_guard lock(mutex_);
            pending_batches_.clear();
        }

        /**
         * @brief 获取待处理批次数
         * @return 队列中等待执行的批次数量
         */
        size_t get_pending_count() const override {
            std::lock_guard lock(mutex_);
            return pending_batches_.size();
        }

        /**
         * @brief 获取队列统计信息（线程安全）
         * @return queue_statistics 结构体
         */
        queue_statistics get_statistics() const override {
            std::lock_guard lock(mutex_);
            return {
                pending_batches_.size(),
                total_submitted_.load(),
                total_executed_.load(),
                next_batch_id_
            };
        }

        /**
         * @brief 等待所有已提交的批次执行完毕
         *
         * 忙等待轮询 pending_batches_ 直到队列为空。
         * 适用于同步点，如帧结束或资源销毁前的等待。
         */
        void wait_all() override {
            while (true) {
                {
                    std::lock_guard lock(mutex_);
                    if (pending_batches_.empty()) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }

    private:
        /**
         * @brief 批次全序比较（V4，替代旧 batch_priority_compare + priority_queue）
         *
         * priority 升序（值越小越先执行），同优先级按 batch_id 升序（FIFO）——
         * 与旧 priority_queue 比较器语义逐位一致，出队序不变。
         */
        static bool batch_before(const command_batch& a, const command_batch& b) {
            if (a.priority != b.priority) return a.priority < b.priority;
            return a.batch_id < b.batch_id;
        }

        // 有序插入：定位首个「不早于新批」的位置插入。同优先级下新批 batch_id 最大
        // ⇒ 恒落在该优先级段尾部（等价旧 push 的堆序），通常一路扫描到尾。
        // deque 中段插入只移动 command_batch（vector/string/function 均移动语义，零深拷贝）。
        void insert_batch_locked(command_batch&& batch) {
            auto pos = pending_batches_.begin();
            while (pos != pending_batches_.end() && batch_before(*pos, batch)) {
                ++pos;
            }
            pending_batches_.insert(pos, std::move(batch));
        }

        mutable std::mutex mutex_;                          ///< 互斥锁（保护所有成员）
        std::condition_variable cv_;                         ///< 条件变量（通知消费者）
        std::deque<command_batch> pending_batches_;          ///< 待处理批次（按 batch_before 全序维护的 deque，V4 出队零深拷贝）
        size_t max_pending_batches_;                         ///< 队列最大容量
        std::atomic<uint64_t> total_submitted_{0};           ///< 累计提交数
        std::atomic<uint64_t> total_executed_{0};            ///< 累计执行数
        uint64_t next_batch_id_ = 1;                         ///< 下一个批次 ID
        std::function<void()> batch_submit_cb_;              ///< 批次提交回调（Task 10 缓冲池联动）
    };

    /**
     * @brief 命令队列（抽象门面）
     *
     * 升级自原"纯软件异步命令队列"。语义 = 「提交一批命令并交由后端执行」。
     * 本身不内含队列存储，而是链式持有一个 submitter（提交通道）并转发调用：
     * 默认构造路由到软实现 gl_submitter（可值持有、后端无关），其余后端
     * （如 DX 三队列）通过显式构造注入对应 submitter。
     *
     * 值持有友好：因 command_queue 仅持有 submitter 指针，compute_shader 等
     * 使用者可继续以值类型持有（batch_queue_），无需后端化改造，GL/DX 批处理零回归。
     */
    class command_queue {
    public:
        /**
         * @brief 默认构造：路由到软实现 gl_submitter（CPU 优先级队列）
         *
         * 供值类型持有使用（如 compute_shader 的 batch_queue_）。软实现线程安全、
         * 后端无关，适用于同步训练模型的"提交即消费"批处理路径。
         * @param max_pending 队列最大容量
         */
        command_queue(size_t max_pending = 64)
            : submitter_(std::make_unique<gl_submitter>(max_pending)) {}

        /**
         * @brief 显式构造：注入后端 submitter（如 dx12_submitter 三队列封装）
         * @param sub 具体提交通道
         */
        explicit command_queue(std::unique_ptr<submitter> sub)
            : submitter_(std::move(sub)) {}

        // 值持有：支持 move（submitter 为 unique_ptr，不可复制）、不支持整对象 copy
        command_queue(command_queue&&) = default;
        command_queue& operator=(command_queue&&) = default;
        command_queue(const command_queue&) = delete;
        command_queue& operator=(const command_queue&) = delete;

        /// 访问底层提交通道（诊断/扩展用）
        submitter* get_submitter() const { return submitter_.get(); }

        /**
         * @brief 提交命令批次（线程安全）
         */
        bool submit(command_batch batch) {
            if (!submitter_) {
                print(MES::_err, "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch.label);
                return false;
            }
            return submitter_->submit(std::move(batch));
        }

        /**
         * @brief 便捷方法：提交录制器中的命令为一批次
         */
        bool submit_recorder(command_recorder& recorder, const std::string& label = "",
                             int priority = 0) {
            if (!submitter_) return false;
            return submitter_->submit_recorder(recorder, label, priority);
        }

        /**
         * @brief 尝试获取下一个待执行的批次（非阻塞）
         */
        std::optional<command_batch> try_dequeue() {
            if (!submitter_) return std::nullopt;
            return submitter_->try_dequeue();
        }

        /**
         * @brief 阻塞等待并获取下一个待执行的批次
         */
        std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) {
            if (!submitter_) return std::nullopt;
            return submitter_->wait_dequeue(timeout);
        }

        /**
         * @brief 清空队列中所有待处理的批次
         */
        void clear() {
            if (submitter_) submitter_->clear();
        }

        /**
         * @brief 获取待处理批次数
         */
        size_t get_pending_count() const {
            if (!submitter_) return 0;
            return submitter_->get_pending_count();
        }

        /**
         * @brief 获取队列统计信息（线程安全）
         */
        queue_statistics get_statistics() const {
            if (!submitter_) return {};
            return submitter_->get_statistics();
        }

        /**
         * @brief 等待所有已提交的批次执行完毕
         */
        void wait_all() {
            if (submitter_) submitter_->wait_all();
        }

        /**
         * @brief 注册"批次已提交"回调（Task 10 缓冲池联动）
         */
        void set_batch_submit_callback(std::function<void()> cb) {
            if (submitter_) submitter_->set_batch_submit_callback(std::move(cb));
        }

    private:
        std::unique_ptr<submitter> submitter_;              ///< 实际提交通道（按后端注入）
    };

    /**
     * @brief 命令执行器
     *
     * 负责从 command_queue 中取出命令批次，
     * 并在实际的 command_buffer 上逐条执行。
     *
     * 支持以下执行模式：
     * - execute_pending：非阻塞执行所有待处理批次
     * - execute_one：阻塞等待并执行一个批次
     * - execute_recorder：直接执行录制器中的命令（不经过队列）
     */
    class command_executor {
    public:
        command_executor() = default;

        /**
         * @brief 设置目标命令缓冲区
         * @param cmd_buffer 指向 command_buffer 的指针
         *
         * 执行器将所有录制的命令翻译为对 command_buffer 的调用。
         * 必须在执行任何批次前设置。
         */
        void set_command_buffer(command_buffer* cmd_buffer) {
            cmd_buffer_ = cmd_buffer;
        }

        /**
         * @brief 执行单个命令批次
         * @param batch 要执行的命令批次
         * @return true  执行成功
         * @return false 执行失败（命令缓冲区未设置或执行异常）
         *
         * 依次调用 cmd_buffer_->begin()、各命令对应的 API、cmd_buffer_->end()。
         */
        bool execute_batch(const command_batch& batch) {
            if (!cmd_buffer_) {
                print(MES::_err, "<CommandExecutor> 命令缓冲区未设置");
                return false;
            }

            try {
                cmd_buffer_->begin();
                for (const auto& cmd : batch.commands) {
                    execute_command(cmd);
                }
                cmd_buffer_->end();
                return true;
            } catch (const std::exception& e) {
                print(MES::_err, "<CommandExecutor> 执行批次失败: " +
                      std::string(e.what()) + " (批次: " + batch.label + ")");
                return false;
            }
        }

        /**
         * @brief 非阻塞执行所有待处理批次
         * @param queue 命令队列
         * @return 成功执行的批次数
         */
        size_t execute_pending(command_queue& queue) {
            size_t executed = 0;
            while (auto batch = queue.try_dequeue()) {
                if (execute_batch(*batch)) {
                    executed++;
                }
            }
            return executed;
        }

        /**
         * @brief 阻塞等待并执行一个批次
         * @param queue   命令队列
         * @param timeout 超时时间（默认 500ms）
         * @return true  成功执行一个批次
         * @return false 超时或队列为空
         */
        bool execute_one(command_queue& queue, std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) {
            auto batch = queue.wait_dequeue(timeout);
            if (!batch) return false;
            return execute_batch(*batch);
        }

        /**
         * @brief 直接执行录制器中的命令（不经过队列）
         * @param recorder 命令录制器
         * @return true  执行成功
         * @return false 执行失败
         *
         * 适用于需要立即执行的紧急命令或调试场景。
         */
        bool execute_recorder(command_recorder& recorder) {
            command_batch batch;
            batch.commands = recorder.extract_commands();
            batch.label = "direct_execute";
            return execute_batch(batch);
        }

    private:
        /**
         * @brief 执行单条已录制的命令
         * @param cmd 已录制的命令
         *
         * 根据命令类型调用 cmd_buffer_ 上对应的 API。
         */
        void execute_command(const recorded_command& cmd) {
            switch (cmd.type) {
                case command_type::draw:
                    cmd_buffer_->draw(cmd.vertex_count, cmd.instance_count);
                    break;
                case command_type::draw_indexed:
                    cmd_buffer_->draw_indexed(cmd.index_count, cmd.instance_count);
                    break;
                case command_type::dispatch:
                    cmd_buffer_->dispatch(cmd.group_x, cmd.group_y, cmd.group_z);
                    break;
                case command_type::resource_barrier:
                    cmd_buffer_->resource_barrier();
                    break;
                case command_type::custom:
                    if (cmd.custom_executor) {
                        cmd.custom_executor();
                    }
                    break;
                default:
#ifndef NDEBUG
                    print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name);
#else
                    print(MES::_war, "<CommandExecutor> 未知命令类型: " +
                          std::to_string(static_cast<int>(cmd.type)));
#endif
                    break;
            }
        }

        command_buffer* cmd_buffer_ = nullptr;               ///< 目标命令缓冲区指针
    };

    /**
     * @brief 多线程渲染辅助类
     *
     * 封装工作线程录制 + 主线程执行的双线程渲染模式：
     *
     * 1. 工作线程调用 begin_frame_work() 开始录制
     * 2. 录制所需命令（draw、dispatch 等）
     * 3. 调用 submit_work() 提交到主线程的命令队列
     * 4. 主线程定期调用 execute_all() 或 execute_one() 执行
     *
     * @note 若需要更灵活的多线程模型，可直接使用 command_recorder、
     *       command_queue 和 command_executor 自行组合。
     */
    class threaded_renderer {
    public:
        threaded_renderer(command_queue& queue, command_executor& executor)
            : queue_(&queue), executor_(&executor) {}

        /**
         * @brief 在工作线程中开始录制帧命令
         * @return 工作线程使用的 command_recorder 引用
         *
         * 调用后工作线程可通过返回的 recorder 录制 GPU 命令。
         */
        command_recorder& begin_frame_work() {
            work_recorder_.begin();
            return work_recorder_;
        }

        /**
         * @brief 提交工作线程录制的命令到主队列
         * @param label    批次标签（调试用）
         * @param priority 批次优先级
         */
        void submit_work(const std::string& label = "", int priority = 0) {
            work_recorder_.end();
            queue_->submit_recorder(work_recorder_, label, priority);
        }

        /**
         * @brief 主线程：执行队列中的所有待处理命令
         * @return 成功执行的批次数
         */
        size_t execute_all() {
            return executor_->execute_pending(*queue_);
        }

        /**
         * @brief 主线程：阻塞等待并执行一个批次
         * @param timeout 超时时间（默认 10ms）
         * @return true  成功执行一个批次
         * @return false 超时
         */
        bool execute_one(std::chrono::milliseconds timeout = std::chrono::milliseconds(10)) {
            return executor_->execute_one(*queue_, timeout);
        }

        /**
         * @brief 获取工作线程使用的 recorder 引用
         * @return command_recorder&
         */
        command_recorder& get_work_recorder() { return work_recorder_; }

        /**
         * @brief 获取关联的命令队列引用
         * @return command_queue&
         */
        command_queue& get_queue() { return *queue_; }

    private:
        command_queue* queue_;          ///< 关联的命令队列
        command_executor* executor_;    ///< 关联的命令执行器
        command_recorder work_recorder_; ///< 工作线程专用的命令录制器
    };

} // namespace rhi