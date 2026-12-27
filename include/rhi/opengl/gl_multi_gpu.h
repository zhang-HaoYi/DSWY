#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../multi_gpu.h"
#include "../opengl/gl_device.h"
#include "../opengl/gl_post.h"
#include "../../message/print.hpp"
#include <vector>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    class gl_gpu_adapter : public gpu_adapter {
    public:
        gl_gpu_adapter(const gpu_adapter_info& info) : m_info(info) {
            print(MES::_log, "<GL_GPU_Adapter> 创建OpenGL适配器: " + info.name);
        }

        const gpu_adapter_info& get_info() const override {
            return m_info;
        }

        std::unique_ptr<device> create_device() override {
            print(MES::_war, "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备");
            return nullptr;
        }

        bool is_valid() const override {
            return true;
        }

        backend_type get_backend_type() const override {
            return backend_type::opengl;
        }

    private:
        gpu_adapter_info m_info;
    };

    class gl_multi_gpu_enumerator {
    public:
        static std::vector<std::unique_ptr<gpu_adapter>> enumerate_adapters() {
            std::vector<std::unique_ptr<gpu_adapter>> adapters;

            gpu_adapter_info primary_info;
            primary_info.name = "OpenGL Primary GPU";
            primary_info.description = "OpenGL Default Renderer";
            primary_info.vendor = determine_vendor_from_gl();
            primary_info.dedicated_video_memory = estimate_vram();
            primary_info.supports_raytracing = false;
            primary_info.supports_mesh_shader = false;
            primary_info.max_work_group_size = get_max_work_group_size();

            adapters.push_back(std::make_unique<gl_gpu_adapter>(primary_info));

            print(MES::_inf, "<GL_MultiGPU> OpenGL适配器枚举完成");
            return adapters;
        }

    private:
        static gpu_vendor determine_vendor_from_gl() {
            // 初始化期查询：投递执行线程，结果回填调用线程。
            const char* vendor_str = nullptr;
            gl_post([&] { vendor_str = reinterpret_cast<const char*>(glGetString(GL_VENDOR)); });
            if (!vendor_str) return gpu_vendor::unknown;

            std::string vendor(vendor_str);
            
            if (vendor.find("NVIDIA") != std::string::npos) {
                return gpu_vendor::nvidia;
            } else if (vendor.find("AMD") != std::string::npos || 
                       vendor.find("ATI") != std::string::npos) {
                return gpu_vendor::amd;
            } else if (vendor.find("Intel") != std::string::npos) {
                return gpu_vendor::intel;
            } else if (vendor.find("Qualcomm") != std::string::npos) {
                return gpu_vendor::qualcomm;
            } else if (vendor.find("ARM") != std::string::npos) {
                return gpu_vendor::arm;
            } else if (vendor.find("Broadcom") != std::string::npos) {
                return gpu_vendor::broadcom;
            }

            return gpu_vendor::unknown;
        }

        // 估算当前 GL 上下文所在 GPU 的【物理专用显存容量】。
        // 修复（2026-11-01）：此前依次查 TOTAL_AVAILABLE_MEMORY_NVX（ded+shared
        // 当前可用）与 GL_TEXTURE_FREE_MEMORY_ATI（当前空闲）——把「可用/空闲」
        // 当容量上报，采样时机不同结果漂移，且与 device_info 口径互相矛盾。
        static size_t estimate_vram() {
            // 初始化期查询：投递执行线程，结果回填。
            // ① NVX：专用显存物理容量（本 GPU，静态）
            GLint vram_kb = 0;
            gl_post([&] { glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &vram_kb); });
            if (vram_kb > 0) {
                return static_cast<size_t>(vram_kb) * 1024;
            }

#ifdef GL_MEM_TOTAL_VIDEO_MEMORY_ATI
            // ② ATI：GL_MEM_TOTAL_VIDEO_MEMORY_ATI 才是总容量
            //（GL_TEXTURE_FREE_MEMORY_ATI 是「当前空闲」，不能当容量）
            gl_post([&] { glGetIntegerv(GL_MEM_TOTAL_VIDEO_MEMORY_ATI, &vram_kb); });
            if (vram_kb > 0) {
                return static_cast<size_t>(vram_kb) * 1024;
            }
#endif

            // ③ monitor 兜底：DXGI 绑定适配器（LUID 对齐 GL 上下文）的物理专用显存
            gl_vram_monitor mon;
            size_t total = 0, used = 0;
            if (mon.query_usage(total, used) && total > 0) {
                return total;
            }

            return 0;
        }

        static uint32_t get_max_work_group_size() {
            GLint max_size = 0;
            gl_post([&] { glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &max_size); });
            return static_cast<uint32_t>(max_size > 0 ? max_size : 1024);
        }
    };

    class gl_explicit_multi_gpu {
    public:
        static bool check_cross_gpu_support([[maybe_unused]] void* device1, 
                                           [[maybe_unused]] void* device2) {
            print(MES::_war, "<GL_MultiGPU> OpenGL不支持跨GPU资源共享");
            return false;
        }

        static bool create_shared_resource([[maybe_unused]] void* device,
                                          [[maybe_unused]] size_t size,
                                          [[maybe_unused]] void** resource,
                                          [[maybe_unused]] void** shared_handle) {
            print(MES::_war, "<GL_MultiGPU> OpenGL不支持显式多GPU共享");
            return false;
        }

        static bool open_shared_resource([[maybe_unused]] void* device,
                                        [[maybe_unused]] void* shared_handle,
                                        [[maybe_unused]] void** resource) {
            print(MES::_war, "<GL_MultiGPU> OpenGL不支持打开共享资源");
            return false;
        }
    };

    inline void initialize_gl_multi_gpu() {
        auto& manager = multi_gpu_manager::instance();
        manager.initialize(backend_type::opengl);

        auto adapters = gl_multi_gpu_enumerator::enumerate_adapters();
        for (auto& adapter : adapters) {
            manager.register_adapter(std::move(adapter));
        }

        manager.create_devices();
        manager.reset_statistics();

        multi_gpu_config config;
        config.mode = multi_gpu_mode::disabled;
        manager.set_config(config);

        print(MES::_inf, "<GL_MultiGPU> OpenGL多GPU初始化完成（模拟模式）");
    }

    inline void initialize_gl_with_gpu_selection() {
        print(MES::_war, "<GL_MultiGPU> OpenGL不支持GPU选择，使用默认初始化");
        initialize_gl_multi_gpu();
    }

    inline void initialize_gl_for_crossfire() {
        print(MES::_war, "<GL_MultiGPU> OpenGL不支持交火模式，使用默认初始化");
        initialize_gl_multi_gpu();
    }

    class gl_gpu_selector {
    public:
        static std::vector<gpu_adapter_info> get_all_gpu_info() {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息");
            std::vector<gpu_adapter_info> infos;
            gpu_adapter_info default_info;
            default_info.name = "OpenGL Default GPU";
            default_info.description = "OpenGL Default Renderer";
            default_info.vendor = gpu_vendor::unknown;
            infos.push_back(default_info);
            return infos;
        }

        static gpu_adapter_info get_gpu_info_by_index([[maybe_unused]] uint32_t index) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息");
            gpu_adapter_info default_info;
            default_info.name = "OpenGL Default GPU";
            return default_info;
        }

        static std::unique_ptr<gpu_adapter> get_adapter_by_luid([[maybe_unused]] uint64_t luid) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU");
            return nullptr;
        }

        static std::unique_ptr<gpu_adapter> get_adapter_by_name([[maybe_unused]] const std::string& name) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU");
            return nullptr;
        }

        static std::unique_ptr<device> create_device_for_adapter([[maybe_unused]] gpu_adapter* adapter) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()");
            return nullptr;
        }

        static std::unique_ptr<device> create_device_for_selected_gpu() {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()");
            return nullptr;
        }

        static void print_gpu_list() {
            print(MES::_inf, "<GL_GPU_Selector> OpenGL不支持GPU枚举");
            print(MES::_inf, "  OpenGL使用当前上下文的默认GPU");
        }

        static void set_gpu_selection_config([[maybe_unused]] const gpu_selection_config& config) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略");
        }

        static gpu_selection_result select_gpu([[maybe_unused]] const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果");
            gpu_selection_result result;
            result.success = true;
            result.selected_index = 0;
            result.selected_name = "OpenGL Default GPU";
            result.message = "OpenGL使用默认GPU";
            return result;
        }
    };

    class gl_compute_pipeline_enhanced {
    public:
        gl_compute_pipeline_enhanced() = default;
        ~gl_compute_pipeline_enhanced() = default;

        bool initialize([[maybe_unused]] std::shared_ptr<device> dev) {
            GLint compute_supported = 0;
            gl_post([&] { glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &compute_supported); });
            
            if (compute_supported == 0) {
                print(MES::_err, "<GL_ComputePipeline> 计算着色器不支持");
                return false;
            }

            m_initialized = true;
            print(MES::_inf, "<GL_ComputePipeline> 计算管线初始化成功");
            return true;
        }

        void shutdown() {
            m_initialized = false;
        }

        bool set_shader_source(const std::string& source, [[maybe_unused]] const std::string& entry_point = "main") {
            if (!m_initialized) return false;

            // GL 发射段整段投递执行线程；bool 结果回填调用线程。
            bool ok = false;
            gl_post([&] {
            m_program = glCreateProgram();
            GLuint shader = glCreateShader(GL_COMPUTE_SHADER);

            const char* src = source.c_str();
            glShaderSource(shader, 1, &src, nullptr);
            glCompileShader(shader);

            GLint compiled = 0;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
            if (!compiled) {
                GLint log_len = 0;
                glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_len);
                std::vector<char> log(log_len);
                glGetShaderInfoLog(shader, log_len, nullptr, log.data());
                print(MES::_err, "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data()));
                glDeleteShader(shader);
                return;
            }

            glAttachShader(m_program, shader);
            glLinkProgram(m_program);

            GLint linked = 0;
            glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
            if (!linked) {
                GLint log_len = 0;
                glGetProgramiv(m_program, GL_INFO_LOG_LENGTH, &log_len);
                std::vector<char> log(log_len);
                glGetProgramInfoLog(m_program, log_len, nullptr, log.data());
                print(MES::_err, "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data()));
                glDeleteShader(shader);
                return;
            }

            glDeleteShader(shader);
            print(MES::_inf, "<GL_ComputePipeline> 计算着色器设置成功");
            ok = true;
            });
            return ok;
        }

        void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1) {
            if (!m_initialized || m_program == 0) return;

            // dispatch 发射段整段投递执行线程。
            gl_post([&] {
                glUseProgram(m_program);
                glDispatchCompute(x, y, z);
                glMemoryBarrier(GL_ALL_BARRIER_BITS);
            });
        }

        void dispatch_indirect([[maybe_unused]] void* indirect_buffer, 
                              [[maybe_unused]] size_t offset) {
            print(MES::_war, "<GL_ComputePipeline> 间接调度暂未实现");
        }

        void set_uniform_1i(const std::string& name, int value) {
            if (m_program == 0) return;
            gl_post([&] {
                GLint loc = glGetUniformLocation(m_program, name.c_str());
                if (loc >= 0) glUniform1i(loc, value);
            });
        }

        void set_uniform_1f(const std::string& name, float value) {
            if (m_program == 0) return;
            gl_post([&] {
                GLint loc = glGetUniformLocation(m_program, name.c_str());
                if (loc >= 0) glUniform1f(loc, value);
            });
        }

        void set_uniform_3f(const std::string& name, float v0, float v1, float v2) {
            if (m_program == 0) return;
            gl_post([&] {
                GLint loc = glGetUniformLocation(m_program, name.c_str());
                if (loc >= 0) glUniform3f(loc, v0, v1, v2);
            });
        }

        void set_uniform_4f(const std::string& name, float v0, float v1, float v2, float v3) {
            if (m_program == 0) return;
            gl_post([&] {
                GLint loc = glGetUniformLocation(m_program, name.c_str());
                if (loc >= 0) glUniform4f(loc, v0, v1, v2, v3);
            });
        }

        void bind_storage_buffer(uint32_t binding, GLuint buffer) {
            gl_post([&] { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer); });
        }

        void bind_image_texture(uint32_t unit, GLuint texture, GLenum access, GLenum format) {
            gl_post([&] { glBindImageTexture(unit, texture, 0, GL_FALSE, 0, access, format); });
        }

        bool is_initialized() const { return m_initialized; }

    private:
        bool m_initialized = false;
        GLuint m_program = 0;
    };

}
}
