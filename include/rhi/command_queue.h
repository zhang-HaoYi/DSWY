#pragma once

#include "types.h"
#include "resources.h"
#include "../message/print.hpp"
#include <memory>
#include <vector>
#include <queue>
#include <mutex>
#include <functional>
#include <atomic>
#include <string>
#include <future>
#include <chrono>
#include <condition_variable>

namespace rhi {

    // 命令类型枚举
    enum class command_type {
        draw,                       // 绘制
        draw_indexed,               // 索引绘制
        dispatch,                   // 计算调度
        bind_pipeline,              // 绑定管线
        bind_vertex_buffer,         // 绑定顶点缓冲
        bind_index_buffer,          // 绑定索引缓冲
        set_viewport,               // 设置视口
        set_scissor,                // 设置裁剪矩形
        push_constants,             // 推送常量
        resource_barrier,           // 资源屏障
        copy_buffer,                // 复制缓冲
        clear_color,                // 清除颜色
        begin_render_pass,          // 开始渲染通道
        end_render_pass,            // 结束渲染通道
        custom                      // 自定义命令
    };

    // 已录制的命令
    struct recorded_command {
        command_type type;
        std::string name;                       // 命令名称（调试用）
        uint64_t timestamp = 0;                 // 录制时间戳
        uint32_t vertex_count = 0;              // draw命令的顶点数
        uint32_t index_count = 0;               // draw_indexed命令的索引数
        uint32_t instance_count = 1;            // 实例数
        uint32_t group_x = 1, group_y = 1, group_z = 1;  // dispatch命令的工作组

        // 用于自定义命令的回调
        std::function<void()> custom_executor;
    };

    // 命令缓冲录制器
    // 提供线程安全的命令录制接口
    // 录制的命令暂存在本地，通过submit提交到执行队列
    class command_recorder {
    public:
        command_recorder() = default;

        // 开始录制
        void begin() {
            is_recording_ = true;
            commands_.clear();
        }

        // 结束录制
        void end() {
            is_recording_ = false;
        }

        // 是否正在录制
        bool is_recording() const { return is_recording_; }

        // 获取已录制的命令数量
        size_t get_command_count() const { return commands_.size(); }

        // 录制绘制命令
        void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::draw;
            cmd.name = "draw";
            cmd.vertex_count = vertex_count;
            cmd.instance_count = instance_count;
            commands_.push_back(cmd);
        }

        // 录制索引绘制命令
        void record_draw_indexed(uint32_t index_count, uint32_t instance_count = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::draw_indexed;
            cmd.name = "draw_indexed";
            cmd.index_count = index_count;
            cmd.instance_count = instance_count;
            commands_.push_back(cmd);
        }

        // 录制计算调度命令
        void record_dispatch(uint32_t group_x, uint32_t group_y = 1, uint32_t group_z = 1) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::dispatch;
            cmd.name = "dispatch";
            cmd.group_x = group_x;
            cmd.group_y = group_y;
            cmd.group_z = group_z;
            commands_.push_back(cmd);
        }

        // 录制资源屏障
        void record_barrier() {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::resource_barrier;
            cmd.name = "barrier";
            commands_.push_back(cmd);
        }

        // 录制自定义命令
        void record_custom(const std::string& name, std::function<void()> executor) {
            if (!is_recording_) return;
            recorded_command cmd;
            cmd.type = command_type::custom;
            cmd.name = name;
            cmd.custom_executor = executor;
            commands_.push_back(cmd);
        }

        // 获取录制的命令列表（转移所有权）
        std::vector<recorded_command> extract_commands() {
            is_recording_ = false;
            return std::move(commands_);
        }

        // 获取只读命令列表
        const std::vector<recorded_command>& get_commands() const {
            return commands_;
        }

        // 清空录制
        void reset() {
            commands_.clear();
            is_recording_ = false;
        }

    private:
        bool is_recording_ = false;
        std::vector<recorded_command> commands_;
    };

    // 命令提交批次
    struct command_batch {
        uint64_t batch_id;                          // 批次ID
        std::vector<recorded_command> commands;     // 命令列表
        std::string label;                          // 批次标签（调试用）
        int priority = 0;                           // 优先级（值越小优先级越高）
        std::chrono::steady_clock::time_point submit_time; // 提交时间

        size_t get_command_count() const { return commands.size(); }
    };

    // 命令队列
    // 线程安全的命令提交队列，支持优先级排序
    // 录制的命令批次提交到此队列，由渲染线程按顺序执行
    class command_queue {
    public:
        command_queue(size_t max_pending = 64)
            : max_pending_batches_(max_pending) {}

        // 提交命令批次（线程安全）
        bool submit(command_batch batch) {
            std::lock_guard lock(mutex_);

            if (pending_batches_.size() >= max_pending_batches_) {
                print(MES::_war, "<CommandQueue> 队列已满，丢弃批次: " + batch.label);
                return false;
            }

            batch.batch_id = next_batch_id_++;
            batch.submit_time = std::chrono::steady_clock::now();
            pending_batches_.push(std::move(batch));

            total_submitted_++;
            cv_.notify_one();

            return true;
        }

        // 提交录制器中的命令（便捷方法）
        bool submit_recorder(command_recorder& recorder, const std::string& label = "",
                             int priority = 0) {
            command_batch batch;
            batch.commands = recorder.extract_commands();
            batch.label = label.empty() ? "batch_" + std::to_string(next_batch_id_) : label;
            batch.priority = priority;
            return submit(std::move(batch));
        }

        // 尝试获取下一个待执行的批次（非阻塞）
        std::optional<command_batch> try_dequeue() {
            std::lock_guard lock(mutex_);
            if (pending_batches_.empty()) {
                return std::nullopt;
            }
            command_batch batch = pending_batches_.top();
            pending_batches_.pop();
            total_executed_++;
            return batch;
        }

        std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) {
            std::unique_lock lock(mutex_);
            if (!cv_.wait_for(lock, timeout, [this] { return !pending_batches_.empty(); })) {
                return std::nullopt;
            }
            command_batch batch = pending_batches_.top();
            pending_batches_.pop();
            total_executed_++;
            return batch;
        }

        // 清空队列
        void clear() {
            std::lock_guard lock(mutex_);
            while (!pending_batches_.empty()) {
                pending_batches_.pop();
            }
        }

        // 获取队列大小
        size_t get_pending_count() const {
            std::lock_guard lock(mutex_);
            return pending_batches_.size();
        }

        // 获取统计信息
        struct queue_statistics {
            size_t pending_count;
            uint64_t total_submitted;
            uint64_t total_executed;
            uint64_t next_batch_id;
        };

        queue_statistics get_statistics() const {
            std::lock_guard lock(mutex_);
            return {
                pending_batches_.size(),
                total_submitted_.load(),
                total_executed_.load(),
                next_batch_id_
            };
        }

        // 等待所有批次执行完毕
        void wait_all() {
            while (true) {
                {
                    std::lock_guard lock(mutex_);
                    if (pending_batches_.empty()) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }

    private:
        // 优先级比较器（值越小优先级越高）
        struct batch_priority_compare {
            bool operator()(const command_batch& a, const command_batch& b) const {
                if (a.priority != b.priority) return a.priority > b.priority;
                return a.batch_id > b.batch_id;
            }
        };

        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::priority_queue<command_batch, std::vector<command_batch>, batch_priority_compare> pending_batches_;
        size_t max_pending_batches_;
        std::atomic<uint64_t> total_submitted_{0};
        std::atomic<uint64_t> total_executed_{0};
        uint64_t next_batch_id_ = 1;
    };

    // 命令执行器
    // 负责从队列中取出命令批次并在实际的command_buffer上执行
    class command_executor {
    public:
        command_executor() = default;

        // 设置目标命令缓冲区
        void set_command_buffer(command_buffer* cmd_buffer) {
            cmd_buffer_ = cmd_buffer;
        }

        // 执行单个批次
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

        // 从队列中取出并执行所有待处理批次（非阻塞）
        size_t execute_pending(command_queue& queue) {
            size_t executed = 0;
            while (auto batch = queue.try_dequeue()) {
                if (execute_batch(*batch)) {
                    executed++;
                }
            }
            return executed;
        }

        // 从队列取出并执行一个批次（阻塞等待）
        bool execute_one(command_queue& queue, std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) {
            auto batch = queue.wait_dequeue(timeout);
            if (!batch) return false;
            return execute_batch(*batch);
        }

        // 执行录制器中的命令（直接执行，不经过队列）
        bool execute_recorder(command_recorder& recorder) {
            command_batch batch;
            batch.commands = recorder.extract_commands();
            batch.label = "direct_execute";
            return execute_batch(batch);
        }

    private:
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
                    print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name);
                    break;
            }
        }

        command_buffer* cmd_buffer_ = nullptr;
    };

    // 多线程渲染辅助：工作线程录制，主线程执行
    class threaded_renderer {
    public:
        threaded_renderer(command_queue& queue, command_executor& executor)
            : queue_(&queue), executor_(&executor) {}

        // 在工作线程中录制命令（返回可用于提交的recorder引用）
        command_recorder& begin_frame_work() {
            work_recorder_.begin();
            return work_recorder_;
        }

        // 提交工作线程录制的命令到主队列
        void submit_work(const std::string& label = "", int priority = 0) {
            work_recorder_.end();
            queue_->submit_recorder(work_recorder_, label, priority);
        }

        // 主线程：执行队列中的所有待处理命令
        size_t execute_all() {
            return executor_->execute_pending(*queue_);
        }

        // 主线程：执行一个批次（阻塞等待）
        bool execute_one(std::chrono::milliseconds timeout = std::chrono::milliseconds(10)) {
            return executor_->execute_one(*queue_, timeout);
        }

        // 获取工作recorder引用
        command_recorder& get_work_recorder() { return work_recorder_; }

        // 获取队列引用
        command_queue& get_queue() { return *queue_; }

    private:
        command_queue* queue_;
        command_executor* executor_;
        command_recorder work_recorder_;
    };

} // namespace rhi
