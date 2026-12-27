#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../device.h"
#include "../descriptor_set.h"
#include "../types.h"
#include "dx12_context.h"
#include "dx12_resources.h"
#include "dx12_shader.h"
#include "dx12_pipeline.h"
#include "dx12_command.h"
#include "dx12_descriptor_set.h"
#include "dx12_staging_buffer.h"
#include "../../message/print.hpp"
#include <memory>
#include <string>
#include <mutex>
#include <vector>
#include <cstddef>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    class dx12_fence : public fence {
    public:
        dx12_fence(ID3D12Device* device, bool signaled = false) 
            : m_fence_value(signaled ? 1 : 0) {
            
            HRESULT hr = device->CreateFence(m_fence_value, D3D12_FENCE_FLAG_NONE, 
                                            IID_PPV_ARGS(&m_fence));
            dx12_utils::check_hresult(hr, "创建栅栏");

            m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (!m_fence_event) {
                throw rhi_error("创建栅栏事件失败");
            }

            print(MES::_log, "<DX12_Fence> 创建栅栏");
        }

        ~dx12_fence() override {
            if (m_fence_event) {
                CloseHandle(m_fence_event);
            }
            print(MES::_log, "<DX12_Fence> 销毁栅栏");
        }

        void wait() override {
            wait_for(INFINITE);
        }

        void wait_for(DWORD timeout_ms) {
            if (m_fence->GetCompletedValue() < m_fence_value) {
                m_fence->SetEventOnCompletion(m_fence_value, m_fence_event);
                DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms);
                if (ret != WAIT_OBJECT_0) {
                    print(MES::_err, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)");
                }
            }
        }

        void reset() override {
            m_fence_value++;
        }

        bool is_signaled() override {
            return m_fence->GetCompletedValue() >= m_fence_value;
        }

        ID3D12Fence* get_fence() const {
            return m_fence.Get();
        }

        UINT64 get_value() const {
            return m_fence_value;
        }

    private:
        ComPtr<ID3D12Fence> m_fence;
        UINT64 m_fence_value;
        HANDLE m_fence_event;
    };

    class dx12_semaphore : public semaphore {
    public:
        dx12_semaphore() {
            print(MES::_log, "<DX12_Semaphore> 创建信号量");
        }

        ~dx12_semaphore() override {
            print(MES::_log, "<DX12_Semaphore> 销毁信号量");
        }
    };

    class dx12_render_pass : public render_pass {
    public:
        dx12_render_pass(const render_pass_create_info& create_info = render_pass_create_info())
            : m_create_info(create_info) {
            print(MES::_log, "<DX12_Render_Pass> 创建渲染通道");
        }

        ~dx12_render_pass() override {
            print(MES::_log, "<DX12_Render_Pass> 销毁渲染通道");
        }

        const render_pass_create_info& get_create_info() const {
            return m_create_info;
        }

    private:
        render_pass_create_info m_create_info;
    };

    class dx12_swapchain : public swapchain {
    public:
        dx12_swapchain(dx12_context* context, void* window_handle, extents2d extents)
            : m_context(context), m_window_handle(window_handle), m_extents(extents) {
            
            print(MES::_log, "<DX12_Swapchain> 创建交换链: 大小=" + 
                            std::to_string(extents.width) + "x" + std::to_string(extents.height));
        }

        ~dx12_swapchain() override {
            print(MES::_log, "<DX12_Swapchain> 销毁交换链");
        }

        uint32_t acquire_next_image() override {
            return m_context->get_current_frame_index();
        }

        void present([[maybe_unused]] uint32_t image_index) override {
            m_context->present();
        }

        bool resize(uint32_t width, uint32_t height) override {
            if (!m_context || width == 0 || height == 0) return false;
            m_context->resize(static_cast<int>(width), static_cast<int>(height));
            m_extents = extents2d{width, height};
            return true;
        }

        extents2d get_extents() const override {
            return m_extents;
        }

        uint32_t get_image_count() const override {
            return 2;
        }

        std::unique_ptr<texture> get_image(uint32_t index) override {
            class dx12_swapchain_texture : public texture {
            public:
                dx12_swapchain_texture(extents3d extents, uint32_t image_index)
                    : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), 
                      m_image_index(image_index) {
                    print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + 
                                    std::to_string(image_index));
                }

                ~dx12_swapchain_texture() override {
                    print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理");
                }

                texture_type get_type() const override { return texture_type::texture_2d; }
                texture_format get_format() const override { return m_format; }
                extents3d get_extents() const override { return m_extents; }
                uint32_t get_mip_levels() const override { return 1; }
                uint32_t get_array_layers() const override { return 1; }

                // 交换链纹理代理不支持数据上传和原生句柄获取
                void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {}
                void* get_native_handle() const override { return nullptr; }

                // 交换链纹理 readback 不支持（需通过 swapchain present 后读回）
                bool readback_pixels(
                    void* /*dst*/, texture_format /*fmt*/,
                    uint32_t /*x*/, uint32_t /*y*/,
                    uint32_t /*w*/, uint32_t /*h*/,
                    [[maybe_unused]] uint32_t /*mip_level*/ = 0
                ) override {
                    return false;
                }

                uint32_t get_image_index() const { return m_image_index; }
                bool is_swapchain_texture() const { return true; }

            private:
                extents3d m_extents;
                texture_format m_format;
                uint32_t m_image_index;
            };

            return std::make_unique<dx12_swapchain_texture>(
                extents3d{m_extents.width, m_extents.height, 1},
                index
            );
        }

    private:
        dx12_context* m_context;
        void* m_window_handle;
        extents2d m_extents;
    };

    // T10.2（G8）设备能力查询用的小工具：feature level 编码/命名 + UTF-16→UTF-8。
    // 头内 inline（每 TU 一份实现、internal linkage），不引入 dx12_device 之外依赖。
    namespace dx12_device_detail {

        inline uint32_t encode_feature_level(D3D_FEATURE_LEVEL level) {
            switch (level) {
                case D3D_FEATURE_LEVEL_12_2: return 122;
                case D3D_FEATURE_LEVEL_12_1: return 121;
                case D3D_FEATURE_LEVEL_12_0: return 120;
                case D3D_FEATURE_LEVEL_11_1: return 111;
                case D3D_FEATURE_LEVEL_11_0: return 110;
                case D3D_FEATURE_LEVEL_10_1: return 101;
                case D3D_FEATURE_LEVEL_10_0: return 100;
                case D3D_FEATURE_LEVEL_9_3:  return 93;
                case D3D_FEATURE_LEVEL_9_2:  return 92;
                case D3D_FEATURE_LEVEL_9_1:  return 91;
                default:                     return 0;   // 未知
            }
        }

        inline std::string feature_level_name(D3D_FEATURE_LEVEL level) {
            switch (level) {
                case D3D_FEATURE_LEVEL_12_2: return "12_2";
                case D3D_FEATURE_LEVEL_12_1: return "12_1";
                case D3D_FEATURE_LEVEL_12_0: return "12_0";
                case D3D_FEATURE_LEVEL_11_1: return "11_1";
                case D3D_FEATURE_LEVEL_11_0: return "11_0";
                case D3D_FEATURE_LEVEL_10_1: return "10_1";
                case D3D_FEATURE_LEVEL_10_0: return "10_0";
                case D3D_FEATURE_LEVEL_9_3:  return "9_3";
                case D3D_FEATURE_LEVEL_9_2:  return "9_2";
                case D3D_FEATURE_LEVEL_9_1:  return "9_1";
                default:                     return {};
            }
        }

        inline std::string wide_to_utf8(const wchar_t* wide) {
            if (!wide || wide[0] == L'\0') return {};
            const int bytes = WideCharToMultiByte(
                CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
            if (bytes <= 1) return {};
            std::string out(static_cast<size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, &out[0], bytes, nullptr, nullptr);
            out.pop_back();   // 去掉结尾 NUL
            return out;
        }

    // ===== T16：SM 6.10 / LinAlg 能力查询（Agility SDK 1.621 头）=====
    // 记录口径：查询失败 / 无 Agility 头 / 驱动不支持 ⇒ false 或 0，不虚报。
    // 动态能力实际可用需 NVIDIA 开发者驱动 635.05；驱动未到位时本组查询返回
    // unsupported，属于 driver-gated 预期结果，不代表代码缺失。
    struct linear_algebra_matrix_support {
        bool queried = false;
        uint32_t support_flags = 0;
        bool supported = false;
        bool emulated_inputs = false;
        bool emulated_outputs = false;
    };

    // 纯函数分类（供单测与查询共用）：位值对齐 Agility 1.621 的
    // D3D12_LINEAR_ALGEBRA_MULTIPLICATION_SUPPORT_FLAGS：
    // SUPPORTED=1 / EMULATED_INPUTS=2 / EMULATED_OUTPUTS=4 / TRANSPOSE=8。
    inline linear_algebra_matrix_support classify_linear_algebra_matrix_support(
        uint32_t support_flags) {
        linear_algebra_matrix_support out;
        out.support_flags = support_flags;
        out.supported = (support_flags & 0x1u) != 0;
        out.emulated_inputs = (support_flags & 0x2u) != 0;
        out.emulated_outputs = (support_flags & 0x4u) != 0;
        return out;
    }

    struct shader_capability_report {
        bool queried = false;
        // D3D_SHADER_MODEL 数值（如 0x6a = 6_10）；0 = 未查询
        uint32_t highest_shader_model = 0;
        bool shader_model_6_10_supported = false;
        // D3D12_LINEAR_ALGEBRA_TIER 数值（1_0 = 0x10）；0 = 不支持/未查询
        uint32_t linear_algebra_tier = 0;
        bool linear_algebra_supported = false;
        linear_algebra_matrix_support wave_f16_f16_f32;
        linear_algebra_matrix_support wave_f32_f32_f32;
        bool matrix_op_queried = false;
    };

#ifdef DSWY_RHI_AGILITY_SDK
    inline shader_capability_report query_shader_capability_report(ID3D12Device* device) {
        shader_capability_report report;
        if (!device) {
            return report;
        }
        // shader model：从 6_10 起逐级向下请求（不支持的请求 CheckFeatureSupport 失败）
        const D3D_SHADER_MODEL candidates[] = {
            D3D_SHADER_MODEL_6_10, D3D_SHADER_MODEL_6_9, D3D_SHADER_MODEL_6_8,
            D3D_SHADER_MODEL_6_7, D3D_SHADER_MODEL_6_6, D3D_SHADER_MODEL_6_5,
            D3D_SHADER_MODEL_6_4, D3D_SHADER_MODEL_6_3, D3D_SHADER_MODEL_6_2,
            D3D_SHADER_MODEL_6_1, D3D_SHADER_MODEL_6_0
        };
        for (const D3D_SHADER_MODEL candidate : candidates) {
            D3D12_FEATURE_DATA_SHADER_MODEL sdm = {};
            sdm.HighestShaderModel = candidate;
            if (SUCCEEDED(device->CheckFeatureSupport(
                    D3D12_FEATURE_SHADER_MODEL, &sdm, sizeof(sdm)))) {
                report.highest_shader_model = static_cast<uint32_t>(sdm.HighestShaderModel);
                report.shader_model_6_10_supported =
                    report.highest_shader_model >= static_cast<uint32_t>(D3D_SHADER_MODEL_6_10);
                report.queried = true;
                break;
            }
        }
        // linear algebra 支持层级
        D3D12_FEATURE_DATA_LINEAR_ALGEBRA_SUPPORT las = {};
        if (SUCCEEDED(device->CheckFeatureSupport(
                D3D12_FEATURE_LINEAR_ALGEBRA_SUPPORT, &las, sizeof(las)))) {
            report.linear_algebra_tier = static_cast<uint32_t>(las.LinearAlgebraTier);
            report.linear_algebra_supported =
                las.LinearAlgebraTier != D3D12_LINEAR_ALGEBRA_TIER_NOT_SUPPORTED;
            report.queried = true;
        }
        // 矩阵操作支持：Wave 作用域 F16xF16->F32 与 F32xF32->F32
        // （16x16x16, wave32）。查询失败保持缺省（不虚报）；EMULATED 标志入结果。
        auto query_wave = [device](D3D12_LINEAR_ALGEBRA_DATATYPE a,
                                   D3D12_LINEAR_ALGEBRA_DATATYPE b,
                                   D3D12_LINEAR_ALGEBRA_DATATYPE acc) {
            linear_algebra_matrix_support out;
            D3D12_FEATURE_DATA_LINEAR_ALGEBRA_MATRIX_OPERATION_SUPPORT query = {};
            query.OperationType =
                D3D12_LINEAR_ALGEBRA_OPERATION_TYPE_WAVE_MATRIX_MULTIPLY;
            query.WaveMatrixMultiply.Inputs.WaveSize = 32;
            query.WaveMatrixMultiply.Inputs.MatrixAComponentType = a;
            query.WaveMatrixMultiply.Inputs.MatrixBComponentType = b;
            query.WaveMatrixMultiply.Inputs.AccumulatorComponentType = acc;
            query.WaveMatrixMultiply.Shape.M = 16;
            query.WaveMatrixMultiply.Shape.K = 16;
            query.WaveMatrixMultiply.Shape.N = 16;
            if (SUCCEEDED(device->CheckFeatureSupport(
                    D3D12_FEATURE_LINEAR_ALGEBRA_MATRIX_OPERATION_SUPPORT,
                    &query, sizeof(query)))) {
                out = classify_linear_algebra_matrix_support(
                    static_cast<uint32_t>(query.WaveMatrixMultiply.SupportFlags));
                out.queried = true;
            }
            return out;
        };
        report.wave_f16_f16_f32 = query_wave(D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT16,
                                             D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT16,
                                             D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT32);
        report.wave_f32_f32_f32 = query_wave(D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT32,
                                             D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT32,
                                             D3D12_LINEAR_ALGEBRA_DATATYPE_FLOAT32);
        report.matrix_op_queried =
            report.wave_f16_f16_f32.queried || report.wave_f32_f32_f32.queried;
        return report;
    }
#else
    inline shader_capability_report query_shader_capability_report(ID3D12Device* device) {
        (void)device;
        return shader_capability_report{};
    }
#endif

    } // namespace dx12_device_detail

    class dx12_device : public device {
    public:
        dx12_device(dx12_context* context) : m_context(context) {
            print(MES::_log, "<DX12_Device> 创建设备");
        }

        ~dx12_device() override {
            print(MES::_log, "<DX12_Device> 销毁设备");
        }

        std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) override {
            return std::make_unique<dx12_buffer>(m_context->get_dx12_device(), size, type, usage, properties);
        }

        std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) override {
            // 传入 m_context：dx12_texture::upload_data 需要命令队列完成纹理上传
            return std::make_unique<dx12_texture>(m_context->get_dx12_device(), type, format, 
                                                  extents, mip_levels, array_layers, usage, m_context);
        }

        std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) override {
            return std::make_unique<dx12_sampler>(m_context->get_dx12_device(), mag_filter, min_filter,
                                                  address_u, address_v, address_w, compare_op);
        }

        std::unique_ptr<shader> create_shader(
            const std::string& shader_code,
            const std::string& entry_point
        ) override {
            return std::make_unique<dx12_shader>(shader_code, entry_point);
        }

        std::unique_ptr<pipeline_layout> create_pipeline_layout() override {
            return std::make_unique<dx12_pipeline_layout>(m_context->get_dx12_device());
        }

        std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& create_info,
            shader* vertex_shader,
            shader* fragment_shader,
            pipeline_layout* layout,
            render_pass* render_pass
        ) override {
            auto* dx12_vert = dynamic_cast<dx12_shader*>(vertex_shader);
            auto* dx12_frag = dynamic_cast<dx12_shader*>(fragment_shader);
            return std::make_unique<dx12_graphics_pipeline>(m_context->get_dx12_device(), 
                                                            layout, render_pass, create_info, dx12_vert, dx12_frag);
        }

        std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* compute_shader,
            pipeline_layout* layout
        ) override {
            print(MES::_log, "<DX12_Device> [DIAG] creating compute pipeline");
            auto* dx12_comp = dynamic_cast<dx12_shader*>(compute_shader);
            print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}",
                  dx12_comp ? "succeeded" : "FAILED (nullptr)");
            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}",
                  dx12_layout ? "succeeded" : "FAILED (nullptr)");
            return std::make_unique<dx12_compute_pipeline>(m_context->get_dx12_device(), layout, dx12_comp);
        }

        std::unique_ptr<command_pool> create_command_pool() override {
            return std::make_unique<dx12_command_pool>(m_context->get_dx12_device(), m_context);
        }

        std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& create_info
        ) override {
            return std::make_unique<dx12_descriptor_pool>(m_context->get_dx12_device(), create_info);
        }

        std::unique_ptr<fence> create_fence(bool signaled = false) override {
            return std::make_unique<dx12_fence>(m_context->get_dx12_device(), signaled);
        }

        std::unique_ptr<semaphore> create_semaphore() override {
            return std::make_unique<dx12_semaphore>();
        }

        std::unique_ptr<swapchain> create_swapchain(
            void* window_handle,
            extents2d extents
        ) override {
            return std::make_unique<dx12_swapchain>(m_context, window_handle, extents);
        }

        std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& create_info
        ) override {
            return std::make_unique<dx12_render_pass>(create_info);
        }

        std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents
        ) override {
            return std::make_unique<dx12_framebuffer>(render_pass, extents);
        }

        std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents,
            const framebuffer_create_info& create_info
        ) override {
            return std::make_unique<dx12_framebuffer>(render_pass, extents, create_info);
        }

        backend_type get_backend_type() const override {
            return backend_type::directx12;
        }

        // supports_feature 诚实口径（方案 C14）：返回值必须与 dx12_backend.h 的
        // dx12_features 特性表逐项一致——表内字段按表取值，表外字符串一律 false。
        // 说明：dx12_backend.h 与本头文件互相包含（循环 include），此处无法直接
        // 引用表结构，故按表逐字段镜像取值；防漂移守卫是
        // tests/rhi/test_rhi_dx12.cpp 的 supports_feature_matches_dx12_features_table
        // 用例（以 get_dx12_features() 运行时表值为基准全量断言）。
        bool supports_feature(const std::string& feature) const override {
            if (feature == "compute_shader") {
                return true;   // dx12_features::compute_shader = true
            }
            if (feature == "tessellation") {
                return true;   // dx12_features::tessellation = true
            }
            if (feature == "geometry_shader") {
                return true;   // dx12_features::geometry_shader = true
            }
            if (feature == "raytracing") {
                return false;  // dx12_features::raytracing = false（原虚报 true）
            }
            if (feature == "mesh_shader") {
                return false;  // dx12_features::mesh_shader = false（原虚报 true）
            }
            if (feature == "variable_rate_shading") {
                return false;  // dx12_features::variable_rate_shading = false（原虚报 true）
            }
            if (feature == "sampler_feedback") {
                return false;  // dx12_features::sampler_feedback = false（原虚报 true）
            }
            if (feature == "conservative_rasterization") {
                return true;   // dx12_features::conservative_rasterization = true（原漏报）
            }
            if (feature == "tiled_resources") {
                return true;   // dx12_features::tiled_resources = true（原漏报）
            }
            if (feature == "root_signature_version_1_1") {
                return true;   // dx12_features::root_signature_version_1_1 = true（原漏报）
            }
            return false;      // 表外 feature 一律 false，不虚报
        }


        // ===== T16：SM 6.10 / LinAlg 能力查询 =====
        // 独立能力轴：不修改 supports_feature 固定特性表，也不改 device_info 结构；
        // 需要结构化结果的调用方直接用本方法（含 EMULATED_INPUTS/OUTPUTS 标志）。
        dx12_device_detail::shader_capability_report query_shader_capabilities() const {
            ID3D12Device* dev = m_context ? m_context->get_dx12_device() : nullptr;
            return dx12_device_detail::query_shader_capability_report(dev);
        }

        // supports_capability 扩展键（大小写敏感；未知键沿父类默认实现）：
        //   shader_model_6_10 / linear_algebra / linear_algebra_tier_1_0 /
        //   linear_algebra_matrix_wave_f16_f16_f32 /
        //   linear_algebra_matrix_wave_f32_f32_f32 /
        //   linear_algebra_matrix_emulated_inputs /
        //   linear_algebra_matrix_emulated_outputs
        bool supports_capability(const std::string& capability) const override {
            if (capability == "shader_model_6_10" || capability == "linear_algebra" ||
                capability == "linear_algebra_tier_1_0" ||
                capability == "linear_algebra_matrix_wave_f16_f16_f32" ||
                capability == "linear_algebra_matrix_wave_f32_f32_f32" ||
                capability == "linear_algebra_matrix_emulated_inputs" ||
                capability == "linear_algebra_matrix_emulated_outputs") {
                const auto caps = query_shader_capabilities();
                if (capability == "shader_model_6_10") {
                    return caps.shader_model_6_10_supported;
                }
                if (capability == "linear_algebra") {
                    return caps.linear_algebra_supported;
                }
                if (capability == "linear_algebra_tier_1_0") {
                    return caps.linear_algebra_tier >= 0x10u;
                }
                if (capability == "linear_algebra_matrix_wave_f16_f16_f32") {
                    return caps.wave_f16_f16_f32.supported;
                }
                if (capability == "linear_algebra_matrix_wave_f32_f32_f32") {
                    return caps.wave_f32_f32_f32.supported;
                }
                if (capability == "linear_algebra_matrix_emulated_inputs") {
                    return caps.wave_f16_f16_f32.emulated_inputs ||
                           caps.wave_f32_f32_f32.emulated_inputs;
                }
                return caps.wave_f16_f16_f32.emulated_outputs ||
                       caps.wave_f32_f32_f32.emulated_outputs;
            }
            return device::supports_capability(capability);
        }

        // ===== 新增：设备信息查询 =====
        // T10.2（G8）：name 由占位串改为真实 adapter 名（上下文 DXGI 选择名，
        //  兜底按 ID3D12Device::GetAdapterLuid 枚举 DXGI 适配器匹配）；feature level
        //  用显式候选数组查询（探针实测 nullptr 请求返回 E_INVALIDARG）；fp16 拆
        //  「设备/驱动」与「编译链（DXC）」两层；compute queue 从上下文三队列实现取；
        //  SSBO 上报硬件单资源地址上限（DX12 无 GL 式 SSBO 上限）。
        // 所有新增取值失败时保持缺省 0/false（= 未知，调用方兜底），不抛异常。
        device_info get_device_info() const override {
            device_info info;
            info.backend = backend_type::directx12;

            if (m_context && m_context->get_dx12_device()) {
                ID3D12Device* device = m_context->get_dx12_device();

                // ---- adapter 真名 + 专用/共享显存（DXGI 适配器按 LUID 对齐）----
                info.device_name = m_context->get_selected_gpu_name();

                const LUID luid = device->GetAdapterLuid();
                ComPtr<IDXGIFactory1> factory;
                if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
                    ComPtr<IDXGIAdapter1> adapter;
                    for (UINT i = 0;
                         factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
                        DXGI_ADAPTER_DESC1 desc = {};
                        if (FAILED(adapter->GetDesc1(&desc))) continue;
                        const bool luid_match =
                            desc.AdapterLuid.LowPart == luid.LowPart &&
                            desc.AdapterLuid.HighPart == luid.HighPart;
                        if (luid_match) {
                            info.dedicated_video_memory =
                                static_cast<size_t>(desc.DedicatedVideoMemory);
                            info.dedicated_system_memory =
                                static_cast<size_t>(desc.DedicatedSystemMemory);
                            if (info.device_name.empty()) {
                                info.device_name = dx12_device_detail::wide_to_utf8(desc.Description);
                            }
                            break;
                        }
                    }
                }

                // ---- feature level（显式候选数组）----
                D3D12_FEATURE_DATA_FEATURE_LEVELS fls = {};
                const D3D_FEATURE_LEVEL candidates[] = {
                    D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1,
                    D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1,
                    D3D_FEATURE_LEVEL_11_0
                };
                fls.NumFeatureLevels = static_cast<UINT>(
                    sizeof(candidates) / sizeof(candidates[0]));
                fls.pFeatureLevelsRequested = candidates;
                if (SUCCEEDED(device->CheckFeatureSupport(
                        D3D12_FEATURE_FEATURE_LEVELS, &fls, sizeof(fls)))) {
                    info.feature_level = dx12_device_detail::encode_feature_level(
                        fls.MaxSupportedFeatureLevel);
                    info.feature_level_name =
                        dx12_device_detail::feature_level_name(fls.MaxSupportedFeatureLevel);
                }

                // ---- fp16：设备/驱动层（原生 16bit shader ops）----
                D3D12_FEATURE_DATA_D3D12_OPTIONS4 options4 = {};
                if (SUCCEEDED(device->CheckFeatureSupport(
                        D3D12_FEATURE_D3D12_OPTIONS4, &options4, sizeof(options4)))) {
                    info.fp16_device_support = (options4.Native16BitShaderOpsSupported != FALSE);
                }
                // ---- fp16：编译链层（DXC cs_6_2 + -enable-16bit-types 一次性预检）----
                info.fp16_shader_compiler_available = rhi::probe_dx12_native_fp16();
                info.fp16_native_available =
                    info.fp16_device_support && info.fp16_shader_compiler_available;

                // ---- 独立 compute 队列（L2-A 三队列：DIRECT/COMPUTE/COPY）----
                info.compute_queue_count =
                    (m_context->get_compute_command_queue() != nullptr) ? 1u : 0u;

                // ---- SSBO 上限：DX12 无 GL 式 SSBO 字节上限，上报硬件单资源
                //      地址上限 2^MaxGPUVirtualAddressBitsPerResource - 1（真实查询；
                //      查询失败保持 0 = 未知，调用方按兜底阈值处理）----
                D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
                if (SUCCEEDED(device->CheckFeatureSupport(
                        D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) {
                    const UINT bits = options.MaxGPUVirtualAddressBitsPerResource;
                    if (bits >= 1 && bits < 63) {
                        info.max_storage_buffer_size =
                            (static_cast<size_t>(1) << bits) - 1;
                    }
                }
            }

            info.max_compute_work_group_size = 1024;
            // DX12 真实限制查询暂挂起，填保守默认（与 GL Y/Z 上限对齐）
            info.max_compute_work_group_count[0] = 65535;
            info.max_compute_work_group_count[1] = 65535;
            info.max_compute_work_group_count[2] = 65535;
            // DX12 无用户可寻址的共享内存（LDS）上限概念：HLSL groupshared 由编译器
            // 与驱动自行映射到硬件 LDS，D3D12 不提供对应查询接口，故保持默认 0（未知）。
            // 调用方不得据此判定「DX12 不支持共享内存」，只应按 0 = 未上报处理。

            return info;
        }

        // ===== 新增：纹理格式支持查询 =====
        bool supports_texture_format(texture_format format) const override {
            if (!m_context || !m_context->get_dx12_device()) return false;
            
            DXGI_FORMAT dxgi_format = dx12_utils::to_dxgi_format(format);
            if (dxgi_format == DXGI_FORMAT_UNKNOWN) return false;
            
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
            support.Format = dxgi_format;
            
            if (SUCCEEDED(m_context->get_dx12_device()->CheckFeatureSupport(
                D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) {
                return (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
            }
            
            return false;
        }

        // ===== 新增：暂存缓冲区创建 =====
        std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction direction = staging_direction::bidirectional
        ) override {
            staging_buffer_desc desc;
            desc.size = size;
            desc.type = type;
            desc.staging_type = static_cast<staging_buffer_type>(direction);
            
            auto staging = std::make_unique<dx12_staging_buffer>(m_context->get_dx12_device(), desc);
            return staging;
        }

        // ===== 新增：上传数据到 GPU（L2-A：改走 COPY 硬件队列） =====
        // 两段式（官方注水上传模式）：
        //   1. DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST
        //   2. COPY 队列仅 CopyBufferRegion（COPY 列表禁止 TRANSITION，见 dx12_staging_buffer.h）
        //   3. DIRECT 队列把 m_gpu_buffer 转回 UNORDERED_ACCESS
        // COPY 队列与计算派发（DIRECT/COMPUTE）分属不同硬件队列，具备与计算并行重叠机会。
        // R1：三段经 transfer_fence 做 GPU 侧跨队列衔接，CPU 仅在整段终点 wait 一次
        //（k_use_transfer_queue_wait=false 可回退旧三段阻塞路径）。
        // DX1 批量窗口（begin_upload_batch…end_upload_batch）：多次 upload 只入队，
        // end 时按「全部过渡 → 全部拷贝 → 全部回迁」三段提交。
        bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) override {
            if (!staging || !data || !m_context) return false;
            auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging);
            if (!dx12_staging) return false;

            ensure_staging_pools();
            if (!m_upload_staging_pool) return false;

            // DX1 批量窗口：只 memcpy 进暂存并挂起，不逐条 fence；由 end 统一提交
            if (m_upload_batch_active_) {
                return stage_upload_for_batch(dx12_staging, data, size);
            }

            // 从独立有界上传池取一块 UPLOAD 暂存（常驻映射），用完归还
            auto* up = m_upload_staging_pool->acquire(size);
            if (!up) {
                print(MES::_err, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size);
                return false;
            }
            std::memcpy(up->mapped, data, size);

            // R4：常驻池取命令缓冲（互斥防并发 Reset 同一 allocator）
            std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex);

            // 阶段1：DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST
            auto direct_buf = xfer_cmd_buffer(/*copy_list=*/false);
            auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
            if (!dx12_direct) { m_upload_staging_pool->release(up); return false; }
            dx12_direct->begin();
            dx12_staging->transition_upload(dx12_direct->get_command_list());
            dx12_direct->end();

            // 阶段2：COPY 队列仅搬数据（无 TRANSITION；从池暂存拷入计算 buffer）
            auto copy_buf = xfer_cmd_buffer(/*copy_list=*/true);
            auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
            ID3D12GraphicsCommandList* phase2_list = nullptr;
            if (dx12_copy) {
                dx12_copy->begin();
                dx12_staging->copy_from_upload(dx12_copy->get_command_list(), up->res.Get());
                dx12_copy->end();
                phase2_list = dx12_copy->get_command_list();
            }

            // 阶段3：DIRECT 队列转回 UNORDERED_ACCESS
            // 与改前一致：仅拷贝列表已录成功才构建回迁（拷贝失败维持 COPY_DEST）
            auto back_buf = xfer_cmd_buffer(/*copy_list=*/false);
            auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
            ID3D12GraphicsCommandList* phase3_list = nullptr;
            if (phase2_list && dx12_back) {
                dx12_back->begin();
                dx12_staging->transition_back_uav_from_copy_dest(dx12_back->get_command_list());
                dx12_back->end();
                phase3_list = dx12_back->get_command_list();
            }

            // 单路径 overall：phase1 && phase2 && (有阶段3则须成功；无阶段3且 phase2 成功则与改前一致返回 true)
            const auto r = submit_transfer_three_phase(
                dx12_direct->get_command_list(), phase2_list, phase3_list,
                /*phase3_requires_phase2=*/true);
            const bool ok = r.phase1_ok && r.phase2_ok && (!r.phase3_ran || r.phase3_ok);

            m_upload_staging_pool->release(up);
            return ok;
        }

        // ===== DX1：Prologue 批量上传窗口 =====
        // begin 后 upload 只入队；end 一次三段提交（各阶段各一次 fence wait）。
        bool begin_upload_batch() override {
            if (m_upload_batch_active_) {
                // 嵌套 begin：先清空上一窗口的 pending，再开新窗口（保持「end=全部可见」契约）
                if (!flush_pending_uploads()) return false;
            }
            m_upload_batch_active_ = true;
            return true;
        }

        bool end_upload_batch() override {
            if (!m_upload_batch_active_) return true;
            const bool ok = flush_pending_uploads();
            m_upload_batch_active_ = false;
            return ok;
        }

        // R3：暴露窗口状态供 upload_batch_scope 嵌套判定（外层已开则内层 no-op）
        bool is_upload_batch_active() const override {
            return m_upload_batch_active_;
        }

        // ===== 新增：从 GPU 读回数据（L2-A：改走 COPY 硬件队列，两段式） =====
        bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) override {
            if (!staging || !out_data || !m_context) return false;
            auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging);
            if (!dx12_staging) return false;

            ensure_staging_pools();
            if (!m_readback_staging_pool) return false;

            // 从独立有界读回池取一块 READBACK 暂存（常驻映射），用完归还
            auto* rb = m_readback_staging_pool->acquire(size);
            if (!rb) {
                print(MES::_err, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败", size);
                return false;
            }

            // R4：常驻池取命令缓冲
            std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex);

            // 阶段1：DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_SOURCE
            auto direct_buf = xfer_cmd_buffer(/*copy_list=*/false);
            auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
            if (!dx12_direct) { m_readback_staging_pool->release(rb); return false; }
            dx12_direct->begin();
            dx12_staging->transition_readback(dx12_direct->get_command_list());
            dx12_direct->end();

            // 阶段2：COPY 队列仅搬数据（无 TRANSITION；计算 buffer 拷入池暂存）
            auto copy_buf = xfer_cmd_buffer(/*copy_list=*/true);
            auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
            ID3D12GraphicsCommandList* phase2_list = nullptr;
            if (dx12_copy) {
                dx12_copy->begin();
                dx12_staging->copy_to_readback(dx12_copy->get_command_list(), rb->res.Get());
                dx12_copy->end();
                phase2_list = dx12_copy->get_command_list();
            }

            // 阶段3：DIRECT 队列转回 UNORDERED_ACCESS（与改前一致：仅拷贝列表已录才构建）
            auto back_buf = xfer_cmd_buffer(/*copy_list=*/false);
            auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
            ID3D12GraphicsCommandList* phase3_list = nullptr;
            if (phase2_list && dx12_back) {
                dx12_back->begin();
                dx12_staging->transition_back_uav_from_copy_source(dx12_back->get_command_list());
                dx12_back->end();
                phase3_list = dx12_back->get_command_list();
            }

            const auto r = submit_transfer_three_phase(
                dx12_direct->get_command_list(), phase2_list, phase3_list,
                /*phase3_requires_phase2=*/true);
            const bool ok = r.phase1_ok && r.phase2_ok && (!r.phase3_ran || r.phase3_ok);

            if (ok) {
                std::memcpy(out_data, rb->mapped, size);
            }
            m_readback_staging_pool->release(rb);
            return ok;
        }

        // ===== DX2：多缓冲合并读回 =====
        // 与 DX1 批量上传对称：三段各一次提交；R1 后经 transfer_fence 衔接、CPU 仅终点一次 wait
        //（单条路径为 3N 次 → 批量三段衔接）。N==1 退化为单条路径；N==0 直接成功。
        // 调用方须已关批；全部成功才 true（失败路径仍回迁已过渡的缓冲并归还暂存）。
        bool download_buffers_from_gpu(
            const std::vector<download_request>& reqs
        ) override {
            if (reqs.empty()) return true;
            if (reqs.size() == 1) {
                return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size);
            }
            if (!m_context) return false;

            ensure_staging_pools();
            if (!m_readback_staging_pool) return false;

            // 解析为 dx12 缓冲 + 取齐 READBACK 暂存
            struct item {
                dx12_staging_buffer* src = nullptr;
                dx12_transfer_staging_pool::staging* rb = nullptr;
                void* out = nullptr;
                size_t size = 0;
            };
            std::vector<item> items;
            items.reserve(reqs.size());
            auto release_all = [&]() {
                for (auto& it : items) {
                    if (it.rb) m_readback_staging_pool->release(it.rb);
                }
            };
            for (const auto& r : reqs) {
                auto* dx = dynamic_cast<dx12_staging_buffer*>(r.staging);
                if (!dx || !r.out_data || r.size == 0) { release_all(); return false; }
                auto* rb = m_readback_staging_pool->acquire(r.size);
                if (!rb) {
                    print(MES::_err, "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)", r.size);
                    release_all();
                    return false;
                }
                items.push_back({dx, rb, r.out_data, r.size});
            }

            // R4：常驻池取命令缓冲
            std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex);

            // 阶段1：全部 UAV → COPY_SOURCE（DIRECT 一条列表）
            std::unique_ptr<command_buffer> direct_buf;
            ID3D12GraphicsCommandList* phase1_list = nullptr;
            {
                direct_buf = xfer_cmd_buffer(/*copy_list=*/false);
                auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
                if (dx12_direct) {
                    dx12_direct->begin();
                    for (auto& it : items) {
                        it.src->transition_readback(dx12_direct->get_command_list());
                    }
                    dx12_direct->end();
                    phase1_list = dx12_direct->get_command_list();
                }
            }

            // 阶段2：全部 CopyBufferRegion（COPY 一条列表；列表内禁 TRANSITION）
            std::unique_ptr<command_buffer> copy_buf;
            ID3D12GraphicsCommandList* phase2_list = nullptr;
            if (phase1_list) {
                copy_buf = xfer_cmd_buffer(/*copy_list=*/true);
                auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
                if (dx12_copy) {
                    dx12_copy->begin();
                    for (auto& it : items) {
                        it.src->copy_to_readback(dx12_copy->get_command_list(), it.rb->res.Get());
                    }
                    dx12_copy->end();
                    phase2_list = dx12_copy->get_command_list();
                }
            }

            // 阶段3：全部 COPY_SOURCE → UAV（阶段1 成功即回迁，避免状态卡在 COPY_SOURCE）
            std::unique_ptr<command_buffer> back_buf;
            ID3D12GraphicsCommandList* phase3_list = nullptr;
            if (phase1_list) {
                back_buf = xfer_cmd_buffer(/*copy_list=*/false);
                auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
                if (dx12_back) {
                    dx12_back->begin();
                    for (auto& it : items) {
                        it.src->transition_back_uav_from_copy_source(dx12_back->get_command_list());
                    }
                    dx12_back->end();
                    phase3_list = dx12_back->get_command_list();
                }
            }

            const auto r = submit_transfer_three_phase(
                phase1_list, phase2_list, phase3_list,
                /*phase3_requires_phase2=*/false);
            const bool ok = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok;
            if (ok) {
                for (auto& it : items) {
                    std::memcpy(it.out, it.rb->mapped, it.size);
                }
            }
            release_all();
            return ok;
        }

        dx12_context* get_context() const {
            return m_context;
        }

        ID3D12Device* get_d3d12_device() const {
            return m_context ? m_context->get_dx12_device() : nullptr;
        }

        // ===== UI 出图链路：暴露当前帧回缓冲（里程碑A）=====
        ID3D12Resource* get_back_buffer() const {
            return m_context ? m_context->get_current_render_target() : nullptr;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_back_buffer_rtv() const {
            return m_context->get_current_rtv_handle();
        }

        // ===== T9：回缓冲深度附件便捷入口 =====
        // 深度资源归上下文持有（调用方零 new/delete）；此处只做透传，
        // 供 example 少写 dynamic_cast。

        /// 确保回缓冲深度附件就绪（幂等；返回 false 表示不可用 ⇒ 按无深度降级）
        bool enable_backbuffer_depth() const {
            return m_context ? m_context->ensure_backbuffer_depth() : false;
        }

        /// 深度视图描述符（未建好返回空句柄）
        D3D12_CPU_DESCRIPTOR_HANDLE get_back_buffer_dsv() const {
            return m_context ? m_context->get_backbuffer_depth_dsv() : D3D12_CPU_DESCRIPTOR_HANDLE{};
        }

        /// 深度附件是否已就绪
        bool has_back_buffer_depth() const {
            return m_context ? m_context->has_backbuffer_depth() : false;
        }

    private:
        // 独立有界暂存池（上传/读回），惰性初始化一次：计算 buffer 只持 DEFAULT 显存，
        // 上传/读回暂存不内建于 buffer，由这两个池按尺寸复接管。
        void ensure_staging_pools() {
            std::call_once(m_staging_pool_once, [this]() {
                auto* dev = m_context ? m_context->get_dx12_device() : nullptr;
                if (dev) {
                    m_upload_staging_pool =
                        std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_UPLOAD);
                    m_readback_staging_pool =
                        std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK);
                }
            });
        }

        // ── R4：传输路径常驻命令池（DIRECT + COPY），消除每次 CreateCommandPool/Allocator ──
        // 单路径 upload/download/flush 此前每次临时 create_command_pool + 局部 copy_pool +
        // 局部 back_pool（每个非空批尾/传输都要 Create 池对象与分配器）。改为设备级常驻：
        //   · DIRECT 池服务阶段1/阶段3（过渡与回迁列表）
        //   · COPY  池服务阶段2（仅 CopyBufferRegion，列表内禁 TRANSITION）
        // allocator 复用前提：submit_transfer_three_phase 终点已 CPU wait，GPU 不再引用
        // 本批命令 ⇒ 下次 begin() 可安全 Reset allocator。训练主路径单线程；仍加互斥
        // 防止未来并发传输交错 Reset 同一 allocator。
        void ensure_xfer_cmd_pools() {
            std::call_once(m_xfer_cmd_once, [this]() {
                auto* dev = m_context ? m_context->get_dx12_device() : nullptr;
                if (!dev) return;
                m_xfer_direct_pool = std::make_unique<dx12_command_pool>(
                    dev, m_context, D3D12_COMMAND_LIST_TYPE_DIRECT);
                m_xfer_copy_pool = std::make_unique<dx12_command_pool>(
                    dev, m_context, D3D12_COMMAND_LIST_TYPE_COPY);
                // 预分配：单路径 phase1+phase3 需 2 个 DIRECT allocator；COPY 1 个
                m_xfer_direct_pool->preallocate(2);
                m_xfer_copy_pool->preallocate(1);
            });
        }

        // R4：取常驻池上的命令缓冲（失败返回 nullptr）
        std::unique_ptr<command_buffer> xfer_cmd_buffer(bool copy_list) {
            ensure_xfer_cmd_pools();
            auto* pool = copy_list ? m_xfer_copy_pool.get() : m_xfer_direct_pool.get();
            if (!pool) return nullptr;
            return pool->create_command_buffer();
        }

        // ── DX1 批量上传：一条 pending = 目标 buffer + 已填好的 UPLOAD 暂存 ──
        struct pending_upload_entry {
            dx12_staging_buffer* dst = nullptr;
            dx12_transfer_staging_pool::staging* up = nullptr;
            size_t size = 0;
        };

        // 批内入队：memcpy 进常驻映射暂存后挂起；条数/字节越界则先提交再入队。
        // 暂存 acquire 失败（在途占满）⇒ 先 flush 腾出再重试一次。
        bool stage_upload_for_batch(dx12_staging_buffer* dst, const void* data, size_t size) {
            if (!m_upload_staging_pool) return false;
            if (!m_pending_uploads.empty() &&
                (m_pending_uploads.size() >= k_max_pending_count ||
                 m_pending_bytes_ + size > k_max_pending_bytes)) {
                if (!flush_pending_uploads()) return false;
            }
            auto* up = m_upload_staging_pool->acquire(size);
            if (!up) {
                if (!flush_pending_uploads()) return false;
                up = m_upload_staging_pool->acquire(size);
                if (!up) {
                    print(MES::_err,
                          "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size);
                    return false;
                }
            }
            std::memcpy(up->mapped, data, size);
            m_pending_uploads.push_back(pending_upload_entry{dst, up, size});
            m_pending_bytes_ += size;
            return true;
        }

        // 把全部 pending 按「过渡→拷贝→回迁」三段提交；R1 后经 transfer_fence 衔接、
        // CPU 仅在整段终点阻塞一次（k_use_transfer_queue_wait=false 回退旧三段阻塞）。
        // 阶段1 成功后无论阶段2成败都执行阶段3（避免状态停在 COPY_DEST）。
        // 结束时无条件归还全部暂存并清空列表。
        bool flush_pending_uploads() {
            if (m_pending_uploads.empty()) return true;
            if (!m_context) {
                release_all_pending_uploads();
                return false;
            }

            // R4：常驻池取命令缓冲
            std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex);

            // 阶段1：全部 UAV → COPY_DEST（DIRECT 一条列表）
            std::unique_ptr<command_buffer> direct_buf;
            ID3D12GraphicsCommandList* phase1_list = nullptr;
            {
                direct_buf = xfer_cmd_buffer(/*copy_list=*/false);
                auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
                if (dx12_direct) {
                    dx12_direct->begin();
                    for (auto& p : m_pending_uploads) {
                        if (p.dst) p.dst->transition_upload(dx12_direct->get_command_list());
                    }
                    dx12_direct->end();
                    phase1_list = dx12_direct->get_command_list();
                }
            }

            // 阶段2：全部 CopyBufferRegion（COPY 一条列表；列表内禁 TRANSITION）
            std::unique_ptr<command_buffer> copy_buf;
            ID3D12GraphicsCommandList* phase2_list = nullptr;
            if (phase1_list) {
                copy_buf = xfer_cmd_buffer(/*copy_list=*/true);
                auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
                if (dx12_copy) {
                    dx12_copy->begin();
                    for (auto& p : m_pending_uploads) {
                        if (p.dst && p.up) {
                            p.dst->copy_from_upload(dx12_copy->get_command_list(), p.up->res.Get());
                        }
                    }
                    dx12_copy->end();
                    phase2_list = dx12_copy->get_command_list();
                }
            }

            // 阶段3：全部 COPY_DEST → UAV
            // 阶段1 成功即执行（即使阶段2失败也回迁，避免状态停在 COPY_DEST 供后继 UAV 误用）；
            // 与单次路径的差异是有意的：批量窗口由本函数兜底恢复中间态。
            std::unique_ptr<command_buffer> back_buf;
            ID3D12GraphicsCommandList* phase3_list = nullptr;
            if (phase1_list) {
                back_buf = xfer_cmd_buffer(/*copy_list=*/false);
                auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
                if (dx12_back) {
                    dx12_back->begin();
                    for (auto& p : m_pending_uploads) {
                        if (p.dst) {
                            p.dst->transition_back_uav_from_copy_dest(dx12_back->get_command_list());
                        }
                    }
                    dx12_back->end();
                    phase3_list = dx12_back->get_command_list();
                }
            }

            const auto r = submit_transfer_three_phase(
                phase1_list, phase2_list, phase3_list,
                /*phase3_requires_phase2=*/false);
            const bool ok = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok;

            release_all_pending_uploads();
            return ok;
        }

        void release_all_pending_uploads() {
            if (m_upload_staging_pool) {
                for (auto& p : m_pending_uploads) {
                    m_upload_staging_pool->release(p.up);
                }
            }
            m_pending_uploads.clear();
            m_pending_bytes_ = 0;
        }

        // ===== R1：三段式传输提交助手（GPU 侧跨队列衔接） =====
        // 风险回退开关：false 时恢复旧「每段一次 CPU wait_for_*」路径。
        // 风险回退开关：false 时恢复旧「每段一次 CPU wait_for_*」路径。
        // 反例实测：false → fence_wait=3092；true → fence_wait=1276（见 bench_dx12_r1_after.log）。
        static constexpr bool k_use_transfer_queue_wait = true;

        struct transfer_submit_result {
            bool phase1_ok = false;
            bool phase2_ok = false;
            bool phase3_ok = false;
            bool phase3_ran = false;  // 阶段3是否实际提交（批量语义要求 phase1 成功后必跑）
        };

        // phase1_cmd：DIRECT 过渡列表（已 Close，非空）——调用方须保证列表在本函数返回前有效
        // phase2_cmd：COPY 拷贝列表（可空 = 阶段2未构建）
        // phase3_cmd：DIRECT 回迁列表（可空 = 未构建）
        // phase3_requires_phase2：true=单路径语义（仅阶段2成功才回迁）；
        //                         false=批量语义（阶段1成功即回迁，即使阶段2失败/未提交）
        //
        // 衔接（k_use_transfer_queue_wait=true 且 fence 就绪）：
        //   阶段1 Execute → Signal(F1) → COPY.Wait(F1)【GPU 侧】
        //   阶段2 Execute → Signal(F2) → DIRECT.Wait(F2)【GPU 侧】
        //   阶段3 Execute → 终点 wait_for_gpu（唯一一次 CPU 阻塞，计入 fence_wait）
        // 若阶段2未提交，阶段3 不得 Wait(F2)（避免 GPU 永久等待）——
        // 此时阶段1/3 同在 DIRECT 队列，靠队列 FIFO 保序即可。
        // 硬守卫：COPY 列表内禁止 TRANSITION（由调用方保证，本函数不录 TRANSITION 进 COPY）。
        transfer_submit_result submit_transfer_three_phase(
            ID3D12GraphicsCommandList* phase1_cmd,
            ID3D12GraphicsCommandList* phase2_cmd,
            ID3D12GraphicsCommandList* phase3_cmd,
            bool phase3_requires_phase2)
        {
            transfer_submit_result r;
            if (!phase1_cmd || !m_context) return r;

            // R5：三段式传输路径上的所有 wait_for_* 记 transfer（含链式终点与旧路径回退）
            fence_wait_kind_guard transfer_fg(fence_wait_kind::transfer);

            auto* direct_q = m_context->get_command_queue();
            auto* copy_q = m_context->get_copy_command_queue();
            if (!direct_q || !copy_q) return r;

            // 衔接 fence 未就绪或开关关闭 → 回退旧三段阻塞路径
            const bool use_chain = k_use_transfer_queue_wait && m_context->ensure_transfer_fence();
            ID3D12Fence* xfer_fence = use_chain ? m_context->get_transfer_fence() : nullptr;
            if (k_use_transfer_queue_wait && !use_chain) {
                print(MES::_war, "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径");
            }

            auto exec_on = [](ID3D12CommandQueue* q, ID3D12GraphicsCommandList* cmd) {
                ID3D12CommandList* lists[] = { cmd };
                q->ExecuteCommandLists(1, lists);
            };

            // ── 阶段1：DIRECT 过渡 ──
            if (use_chain) {
                exec_on(direct_q, phase1_cmd);
                const UINT64 f1 = m_context->next_transfer_fence_value();
                if (FAILED(direct_q->Signal(xfer_fence, f1))) {
                    // Signal 失败：不能让 COPY 永久 Wait(F1)，回退为本段 CPU 等待
                    r.phase1_ok = m_context->wait_for_gpu(5000);
                    return r;
                }
                copy_q->Wait(xfer_fence, f1);  // GPU 侧，无 CPU 阻塞
                r.phase1_ok = true;
            } else {
                exec_on(direct_q, phase1_cmd);
                r.phase1_ok = m_context->wait_for_gpu(5000);
            }
            if (!r.phase1_ok) return r;

            // ── 阶段2：COPY 拷贝（仅 CopyBufferRegion） ──
            bool phase2_chained = false;
            if (phase2_cmd) {
                if (use_chain) {
                    exec_on(copy_q, phase2_cmd);
                    const UINT64 f2 = m_context->next_transfer_fence_value();
                    if (SUCCEEDED(copy_q->Signal(xfer_fence, f2))) {
                        direct_q->Wait(xfer_fence, f2);  // GPU 侧
                        r.phase2_ok = true;
                        phase2_chained = true;
                    } else {
                        // Signal 失败：改为本段 CPU 等待 COPY，阶段3不得 Wait(F2)
                        r.phase2_ok = m_context->wait_for_copy_gpu(5000);
                    }
                } else {
                    exec_on(copy_q, phase2_cmd);
                    r.phase2_ok = m_context->wait_for_copy_gpu(5000);
                }
            }

            // ── 阶段3：DIRECT 回迁 ──
            const bool want_phase3 = phase3_cmd && r.phase1_ok &&
                (!phase3_requires_phase2 || r.phase2_ok);
            if (want_phase3) {
                // 阶段2已衔接时 DIRECT 队列前部已挂 Wait(F2)，本 Execute 排其后；
                // 阶段2未提交时不得 Wait(F2)，阶段1/3 同队列 FIFO 保序。
                exec_on(direct_q, phase3_cmd);
                r.phase3_ran = true;
            }

            // ── 终点：唯一一次 CPU 阻塞（覆盖阶段1/2/3 全部完成）──
            // 链式路径下即使阶段3未跑（单路径 phase2 失败），也须等阶段1/已提交段完成，
            // 避免调用方立刻复用缓冲/GPU 仍停在 COPY_*。
            if (use_chain) {
                const bool tail_ok = m_context->wait_for_gpu(5000);
                if (r.phase3_ran) r.phase3_ok = tail_ok;
                if (!tail_ok) {
                    r.phase1_ok = false;
                    if (phase2_chained) r.phase2_ok = false;
                }
            } else if (r.phase3_ran) {
                // 旧路径：阶段3自己已经或将要 wait——旧路径在 exec 后未 wait，
                // 此处补一次（与旧代码「阶段3后 wait_for_gpu」对齐）。
                // 注意旧路径 phase2/phase1 已各自 wait 过。
                r.phase3_ok = m_context->wait_for_gpu(5000);
            } else if (phase2_cmd && r.phase2_ok && !phase3_requires_phase2) {
                // 批量语义但 phase3_cmd 为空（构建失败）：phase3_ran=false
            }

            // 旧路径下 phase3 未跑但 phase1 跑了：旧代码已在 phase1/phase2 段各自 wait，
            // 终点无需再补。链式路径已在上方统一补终点 wait。

            // 批量语义：phase1 成功则 phase3 必须跑过；若 want_phase3 因缺列表未跑，phase3_ran=false
            return r;
        }

        // 批量窗口上限：越界则拆成多个「三段提交」（仍远优于逐 buffer 3N 次 wait）
        static constexpr size_t k_max_pending_count = 512;
        static constexpr size_t k_max_pending_bytes = 64ull * 1024 * 1024;

        dx12_context* m_context;
        std::unique_ptr<dx12_transfer_staging_pool> m_upload_staging_pool;
        std::unique_ptr<dx12_transfer_staging_pool> m_readback_staging_pool;
        std::once_flag m_staging_pool_once;
        bool m_upload_batch_active_ = false;
        std::vector<pending_upload_entry> m_pending_uploads;
        size_t m_pending_bytes_ = 0;

        // R4：传输路径常驻命令池 + 互斥（见 ensure_xfer_cmd_pools）
        std::once_flag m_xfer_cmd_once;
        std::unique_ptr<dx12_command_pool> m_xfer_direct_pool;
        std::unique_ptr<dx12_command_pool> m_xfer_copy_pool;
        std::mutex m_xfer_cmd_mutex;
    };

    inline std::unique_ptr<device> dx12_context::get_device() {
        // 抽象契约（include/rhi/context.h）：未初始化/已 shutdown 时 get_device 返回空指针
        if (!m_initialized) {
            return nullptr;
        }
        auto dev = std::make_unique<dx12_device>(this);
        device* raw = dev.release();
        return std::unique_ptr<device>(raw);
    }

}
}
