#pragma once

/**
 * @file compute_shader.h
 * @brief 计算着色器调度器及模板代码
 *
 * 封装计算着色器的完整生命周期管理，包括着色器创建、描述符集绑定、
 * 参数设置、调度执行和结果获取。同时提供多个内置计算着色器模板
 * （数组运算、图像处理、粒子系统、后处理等）。
 */

#include "types.h"
#include "device.h"
#include "resources.h"
#include "descriptor_set.h"
#include "../message/print.hpp"
#include <string>
#include <memory>
#include <vector>
#include <functional>
#include <algorithm>
#include <glm/glm.hpp>
#include <unordered_map>

namespace rhi {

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

    // 计算着色器辅助类
    // 封装计算着色器的创建、参数设置、调度和结果读取
    // 使用现有的 device/command_pool/command_buffer 基础设施
    class compute_shader_dispatcher {
    public:
        compute_shader_dispatcher() = default;

        ~compute_shader_dispatcher() {
            shutdown();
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
        void shutdown() {
            shader_cache_.clear();
            descriptor_set_cache_.clear();
            descriptor_set_.reset();
            descriptor_pool_.reset();
            pipeline_.reset();
            layout_.reset();
            command_pool_.reset();
            device_.reset();
            initialized_ = false;
        }

        // 是否已初始化
        bool is_initialized() const { return initialized_; }

        // 调试日志开关（默认关：训练路径零日志；诊断排障时可打开）
        bool enable_debug_log = false;

        // 设置计算着色器源码
        bool set_shader(const compute_shader_config& config) {
            if (!device_) {
                print(MES::_err, "<ComputeDispatcher> 设备未初始化");
                return false;
            }

            shader_config_ = config;
            push_constant_data_ = config.push_constants;

            // ========== 着色器缓存检查 ==========
            std::string cache_key = config.name.empty() ? config.shader_source.substr(0, 32) : config.name;
            auto it = shader_cache_.find(cache_key);
            if (it != shader_cache_.end() && it->second.is_valid) {
                // 缓存命中，直接使用缓存的管线（不移动所有权）
                shader_ = it->second.shader;
                // 临时借用指针用于后续操作
                layout_ptr_ = it->second.layout.get();
                pipeline_ptr_ = it->second.pipeline.get();
                print(MES::_log, "<ComputeDispatcher> 着色器缓存命中: " + cache_key);
                return true;
            }

            // 缓存未命中，创建新管线
            print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key);

            // 创建着色器（unique_ptr -> shared_ptr）
            auto shader_unique = device_->create_shader(config.shader_source, config.entry_point);
            if (!shader_unique) {
                print(MES::_err, "<ComputeDispatcher> 创建计算着色器失败");
                return false;
            }
            shader_ = unique_to_shared(std::move(shader_unique));

            // 创建管线布局
            layout_ = device_->create_pipeline_layout();
            if (!layout_) {
                print(MES::_err, "<ComputeDispatcher> 创建管线布局失败");
                return false;
            }

            // 创建计算管线
            pipeline_ = device_->create_compute_pipeline(shader_.get(), layout_.get());
            if (!pipeline_) {
                print(MES::_err, "<ComputeDispatcher> 创建计算管线失败");
                return false;
            }

            // 存入缓存
            shader_cache_entry entry;
            entry.shader = shader_;
            entry.layout = std::move(layout_);
            entry.pipeline = std::move(pipeline_);
            entry.is_valid = true;
            shader_cache_[cache_key] = std::move(entry);

            // 设置指针（缓存已保存，这里用缓存的指针）
            layout_ptr_ = shader_cache_[cache_key].layout.get();
            pipeline_ptr_ = shader_cache_[cache_key].pipeline.get();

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
            if (layout_) {
                layout_->bind_descriptor_set(set, set_index);
                print(MES::_log, "<ComputeDispatcher> 绑定描述符集: index=" + std::to_string(set_index));
            }
        }

        // 创建并绑定描述符集
        // 【Task 9 优化】延迟分配：此处仅记录布局绑定，实际 set 的分配与逐 buffer write
        // 延迟到 dispatch 前的 ensure_descriptor_set() 执行——此时才能得知完整的资源指纹，
        // 相同 (shader 名 + 资源集合) 组合复用缓存 set，跳过逐 buffer write
        bool create_and_bind_descriptor_set(const std::vector<descriptor_binding>& bindings) {
            if (!descriptor_pool_) {
                print(MES::_err, "<ComputeDispatcher> 描述符池未就绪");
                return false;
            }

            current_bindings_ = bindings;
            pending_writes_.clear();
            bound_storage_buffers_.clear();
            descriptor_set_pending_ = true;
            return true;
        }

        // 绑定缓冲区到指定绑定点（unique_ptr 版本，独占所有权）
        void bind_buffer(uint32_t binding, std::unique_ptr<buffer>* buffer,
                        descriptor_type type = descriptor_type::storage_buffer) {
            if (!descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区");
                return;
            }

            // 写入累积到 pending_writes_，dispatch 前统一写入（或命中缓存直接复用 set）
            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = buffer;
            pending_writes_.push_back(write);

            // 记录 storage buffer，dispatch 后需要 UAV barrier 保证写可见
            if (type == descriptor_type::storage_buffer && buffer && *buffer) {
                bound_storage_buffers_.push_back(buffer->get());
            }

            print(MES::_log, "<ComputeDispatcher> 绑定缓冲区: binding=" + std::to_string(binding));
        }

        // 绑定缓冲区到指定绑定点（shared_ptr 版本，共享所有权）
        // 用于 forward/backward 共用 GPU buffer 的场景，避免 CPU↔GPU 双重传输
        void bind_buffer(uint32_t binding, std::shared_ptr<buffer>* buffer,
                        descriptor_type type = descriptor_type::storage_buffer) {
            if (!descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区");
                return;
            }

            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = buffer;
            pending_writes_.push_back(write);

            // 记录 storage buffer，dispatch 后需要 UAV barrier 保证写可见
            if (type == descriptor_type::storage_buffer && buffer && *buffer) {
                bound_storage_buffers_.push_back(buffer->get());
            }

            print(MES::_log, "<ComputeDispatcher> 绑定缓冲区(shared): binding=" + std::to_string(binding));
        }

        // 绑定纹理到指定绑定点
        void bind_texture(uint32_t binding, std::unique_ptr<texture>* texture,
                         std::unique_ptr<sampler>* sampler = nullptr,
                         descriptor_type type = descriptor_type::combined_image_sampler) {
            if (!descriptor_set_pending_) {
                print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理");
                return;
            }

            descriptor_write write;
            write.type = type;
            write.binding = binding;
            write.array_element = 0;
            write.resource = texture;
            pending_writes_.push_back(write);

            if (sampler && type == descriptor_type::combined_image_sampler) {
                descriptor_write sampler_write;
                sampler_write.type = descriptor_type::combined_image_sampler;
                sampler_write.binding = binding;
                sampler_write.array_element = 0;
                sampler_write.resource = sampler;
                pending_writes_.push_back(sampler_write);
            }

            print(MES::_log, "<ComputeDispatcher> 绑定纹理: binding=" + std::to_string(binding));
        }

        // 绑定存储图像
        void bind_storage_image(uint32_t binding, std::unique_ptr<texture>* texture) {
            bind_texture(binding, texture, nullptr, descriptor_type::storage_image);
        }

        // 获取当前描述符集
        descriptor_set* get_descriptor_set() const {
            return descriptor_set_.get();
        }

        // 设置 uniform 整数（用于 push constant 或直接设置到着色器）
        void set_uniform_int(const std::string& name, int value) {
            uniform_ints_[name] = value;
        }

        // 设置 uniform 浮点数
        void set_uniform_float(const std::string& name, float value) {
            uniform_floats_[name] = value;
        }

        // 设置 push constants（直接设置数据）
        void set_push_constants(const std::vector<uint32_t>& data) {
            push_constant_data_ = data;
        }

        // 调度计算着色器
        compute_result dispatch(const compute_dispatch_dims& dims) {
            compute_result result;

            // 使用缓存的指针或当前的 pipeline_/layout_
            compute_pipeline* pipeline_to_use = pipeline_ptr_ ? pipeline_ptr_ : pipeline_.get();
            pipeline_layout* layout_to_use = layout_ptr_ ? layout_ptr_ : layout_.get();

            if (!initialized_ || !pipeline_to_use) {
                result.error_message = "调度器未就绪";
                return result;
            }

            // 延迟刷新描述符集：按 (shader 名 + 资源指纹) 查缓存，命中复用 set，未命中新建
            ensure_descriptor_set();
            if (!descriptor_set_) {
                result.error_message = "描述符集未就绪";
                return result;
            }

            // 诊断：检查 push constants 数量与根签名声明是否一致（仅调试日志开启时打印）
            if (enable_debug_log && !push_constant_data_.empty()) {
                std::string pc_vals;
                for (size_t i = 0; i < push_constant_data_.size(); ++i) {
                    if (i > 0) pc_vals += ",";
                    pc_vals += std::to_string(push_constant_data_[i]);
                }
                print(MES::_log, "<ComputeDispatcher> [" + shader_config_.name +
                      "] 推常量数=" + std::to_string(push_constant_data_.size()) +
                      " 值=[" + pc_vals + "]" +
                      " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," +
                      std::to_string(shader_config_.local_size_y) + "," +
                      std::to_string(shader_config_.local_size_z) + ")" +
                      " 调度组=(" + std::to_string(dims.group_count_x) + "," +
                      std::to_string(dims.group_count_y) + "," +
                      std::to_string(dims.group_count_z) + ")");
            }

            try {
                auto cmd_buffer = command_pool_->create_command_buffer();
                if (!cmd_buffer) {
                    result.error_message = "创建命令缓冲区失败";
                    return result;
                }

                cmd_buffer->begin();

                // 诊断：检查关键对象是否有效（仅调试日志开启时打印）
                if (enable_debug_log) {
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] 开始记录命令");
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] pipeline_to_use=" + 
                          std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use)));
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] layout_to_use=" + 
                          std::to_string(reinterpret_cast<uintptr_t>(layout_to_use)));
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] descriptor_set_=" + 
                          std::to_string(reinterpret_cast<uintptr_t>(descriptor_set_.get())));
                }

                // 统一路径：通过基类虚方法绑定
                if (enable_debug_log) {
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline");
                }
                cmd_buffer->bind_compute_pipeline(pipeline_to_use, layout_to_use);
                
                if (enable_debug_log) {
                    print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set");
                }
                cmd_buffer->bind_compute_descriptor_set(descriptor_set_.get(), 0);

                if (!push_constant_data_.empty()) {
                    if (enable_debug_log) {
                        print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 set_compute_root_constants, 索引=1, 数量=" + 
                              std::to_string(push_constant_data_.size()));
                    }
                    cmd_buffer->set_compute_root_constants(
                        1,
                        static_cast<uint32_t>(push_constant_data_.size()),
                        push_constant_data_.data());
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

                // 对 storage buffer 插入 UAV barrier，确保后续读回能看到写入结果
                // 注意：必须在 end() 之前添加，否则 barrier 不会被录制到命令列表
                for (auto* buf : bound_storage_buffers_) {
                    if (buf) {
                        cmd_buffer->uav_barrier(*buf);
                    }
                }

                cmd_buffer->end();

                result.success = cmd_buffer->submit_and_wait();
                if (!result.success) {
                    result.error_message = "GPU提交并等待失败";
                }

            } catch (const std::exception& e) {
                result.error_message = std::string("调度异常: ") + e.what();
                print(MES::_err, "<ComputeDispatcher> " + result.error_message);
            }

            return result;
        }

        // 便捷调度（指定全局尺寸和本地工作组大小）
        compute_result dispatch_global(uint32_t global_x, uint32_t global_y = 1, uint32_t global_z = 1) {
            auto dims = compute_dispatch_dims::from_global(
                global_x, shader_config_.local_size_x,
                global_y, shader_config_.local_size_y,
                global_z, shader_config_.local_size_z
            );
            return dispatch(dims);
        }

        // 创建缓冲区（辅助方法）
        std::unique_ptr<buffer> create_buffer(size_t size, buffer_type type,
                                                buffer_usage usage, memory_property props) {
            if (!device_) return nullptr;
            return device_->create_buffer(size, type, usage, props);
        }

        // 创建纹理（辅助方法）
        std::unique_ptr<texture> create_texture(texture_type type, texture_format format,
                                                  extents3d extents, uint32_t mips = 1,
                                                  uint32_t layers = 1, texture_usage usage = texture_usage::storage) {
            if (!device_) return nullptr;
            return device_->create_texture(type, format, extents, mips, layers, usage);
        }

        // 获取设备
        std::shared_ptr<device> get_device() const { return device_; }

        // 获取计算管线
        std::unique_ptr<compute_pipeline>& get_pipeline() { return pipeline_; }

        // 获取管线布局
        std::unique_ptr<pipeline_layout>& get_layout() { return layout_; }

        // 清理着色器缓存
        void clear_shader_cache() {
            shader_cache_.clear();
            // 着色器重建后旧描述符集可能指向旧管线资源，一并失效
            descriptor_set_cache_.clear();
            descriptor_set_.reset();
        }

        // 获取缓存大小
        size_t get_shader_cache_size() const { return shader_cache_.size(); }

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

        // ==================== 描述符集缓存（Task 9） ====================
        // 按 (shader 名 + 资源指纹) 复用已创建的 descriptor_set：相同组合的后续 dispatch
        // 直接复用 set（跳过逐 buffer write 与分配）。
        // 生命周期安全：缓存 set 内保存的是资源指针，仅在 dispatch 时被解引用——此时调用方
        // 必然持有对应 buffer/texture 的活引用（shared_ptr/unique_ptr 存活于调用栈），
        // 池化缓冲被回收复用（代次变化）后，GL 按对象句柄绑定，内容更新无需重建 set；
        // 因此无需按代次显式失效。缓存容量有上限，超限整体清空，避免无界增长。
        struct descriptor_set_cache_entry {
            std::shared_ptr<descriptor_set_layout> layout;  // 布局对象需与 set 同生命周期（DX12 依赖布局计数）
            std::shared_ptr<descriptor_set> set;
        };
        static constexpr size_t k_descriptor_cache_max = 32;

        // dispatch 前确保描述符集就绪：缓存命中复用，未命中分配 + 写入全部 pending 绑定
        void ensure_descriptor_set() {
            if (!descriptor_set_pending_) return;
            descriptor_set_pending_ = false;
            if (!descriptor_pool_) {
                print(MES::_err, "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集");
                return;
            }

            const std::string key = build_descriptor_cache_key();
            auto it = descriptor_set_cache_.find(key);
            if (it != descriptor_set_cache_.end() && it->second.set) {
                // 缓存命中：复用已创建的 set，跳过逐 buffer write
                descriptor_set_ = it->second.set;
                return;
            }

            // 缓存未命中：创建布局 + 分配 set + 写入全部 pending 绑定
            if (descriptor_set_cache_.size() >= k_descriptor_cache_max) {
                descriptor_set_cache_.clear();
            }
            descriptor_set_layout_create_info layout_info;
            layout_info.set_index = 0;
            layout_info.bindings = current_bindings_;
            auto layout = std::make_shared<descriptor_set_layout_impl>(layout_info);
            auto set = descriptor_pool_->allocate(layout.get());
            if (!set) {
                print(MES::_err, "<ComputeDispatcher> 分配描述符集失败");
                return;
            }
            if (!pending_writes_.empty()) {
                set->write(pending_writes_);
            }
            auto& entry = descriptor_set_cache_[key];
            entry.layout = layout;
            entry.set = std::shared_ptr<descriptor_set>(set.release());
            descriptor_set_ = entry.set;

            // 登记到管线布局（与原 create_and_bind 行为一致，保持布局注册表同步）
            bind_descriptor_set(descriptor_set_.get(), 0);
        }

        // 描述符集缓存指纹：shader 名 + 布局绑定(binding->type) + 按 binding 排序的资源指针集合
        std::string build_descriptor_cache_key() const {
            std::string key = shader_config_.name.empty()
                ? shader_config_.shader_source.substr(0, 32)
                : shader_config_.name;
            key += "|L{";
            std::vector<descriptor_binding> layout(current_bindings_);
            std::sort(layout.begin(), layout.end(),
                      [](const descriptor_binding& a, const descriptor_binding& b) { return a.binding < b.binding; });
            for (const auto& b : layout) {
                key += std::to_string(b.binding) + ":" + std::to_string(static_cast<int>(b.type)) + ";";
            }
            key += "}|W{";
            std::vector<descriptor_write> writes(pending_writes_);
            std::sort(writes.begin(), writes.end(),
                      [](const descriptor_write& a, const descriptor_write& b) { return a.binding < b.binding; });
            for (const auto& w : writes) {
                key += std::to_string(w.binding) + ":" + std::to_string(static_cast<int>(w.type))
                     + ":" + std::to_string(write_resource_ptr(w)) + ";";
            }
            key += "}";
            return key;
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
        std::shared_ptr<descriptor_set> descriptor_set_;
        std::shared_ptr<shader> shader_;
        std::unique_ptr<pipeline_layout> layout_;
        std::unique_ptr<compute_pipeline> pipeline_;
        compute_shader_config shader_config_;
        std::vector<uint32_t> push_constant_data_;
        std::unordered_map<std::string, int> uniform_ints_;
        std::unordered_map<std::string, float> uniform_floats_;

        // 当前描述符集绑定的 storage buffer，用于 dispatch 后插入 UAV barrier
        std::vector<buffer*> bound_storage_buffers_;

        // 着色器管线缓存
        std::unordered_map<std::string, shader_cache_entry> shader_cache_;

        // 描述符集缓存：key = (shader 名 + 资源指纹)，复用已创建的 set（Task 9）
        std::unordered_map<std::string, descriptor_set_cache_entry> descriptor_set_cache_;

        // 延迟刷新状态：本次 create_and_bind 记录的布局绑定 / pending 写入 / 待刷新标记
        std::vector<descriptor_binding> current_bindings_;
        std::vector<descriptor_write> pending_writes_;
        bool descriptor_set_pending_ = false;

        // 缓存命中时的临时指针（不拥有所有权）
        pipeline_layout* layout_ptr_ = nullptr;
        compute_pipeline* pipeline_ptr_ = nullptr;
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
