#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "types.h"
#include "descriptor_set.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    // 前向声明
    class buffer;
    class texture;
    class sampler;
    class shader;
    class pipeline_layout;
    class graphics_pipeline;
    class compute_pipeline;
    class command_pool;
    class command_buffer;
    class fence;
    class semaphore;
    class swapchain;
    class render_pass;
    class framebuffer;
    class descriptor_pool;

    // ===== 设备信息结构（T10.2 扩展：结构化能力字段，向后兼容追加） =====
    // 分工（与既有 supports_feature 表一致）：
    //   · device::supports_feature(key)     — 图形特性表（固定 10 项，诚实口径，表外 false）
    //   · device_info（本结构）             — 设备/驱动实测能力（结构化、可比较、可上报）
    //   · device::supports_capability(key)  — 可扩展能力键（默认由本结构派生，后端可覆写）
    // T10.2 新增字段全部默认 0/false = 未知/不适用；未上报的后端保持缺省，
    // 既有字段（name/workgroup/SSBO/显存）语义与位置不变，既有调用方零改动。
    struct device_info {
        std::string device_name;
        uint32_t max_compute_work_group_size = 0;
        // 计算调度组数上限（三维）；0 表示未知，调用方需按保守值兜底
        // GL: GL_MAX_COMPUTE_WORK_GROUP_COUNT（X 可达 2^31-1，Y/Z 通常 65535）
        uint32_t max_compute_work_group_count[3] = {0, 0, 0};
        // 单个 workgroup 可用的共享内存上限（字节）；0 = 未知（调用方按保守值 32768 兜底）
        // GL: GL_MAX_COMPUTE_SHARED_MEMORY_SIZE（GL 4.3 核心，常量 0x8262）
        // VK: VkPhysicalDeviceLimits::maxComputeSharedMemorySize
        // DX12: 无此概念（无用户可寻址 LDS），保持 0
        uint32_t max_compute_shared_memory_size = 0;
        // 单个 storage buffer 最大字节数；0 = 未知（调用方用兜底阈值）
        // GL: GL_MAX_SHADER_STORAGE_BLOCK_SIZE（GL 4.3 核心）
        // DX12: 无 GL 式 SSBO 上限，上报硬件单资源地址上限 2^MaxGPUVirtualAddressBitsPerResource-1
        size_t max_storage_buffer_size = 0;
        size_t dedicated_video_memory = 0;
        size_t dedicated_system_memory = 0;

        // ---------- T10.2 新增（G8：设备能力查询） ----------
        // 上报该信息的后端（none = 未上报）
        backend_type backend = backend_type::none;
        // 后端 feature level，编码 = major*10 + minor（12_2 => 122）；0 = 未知/不适用。
        // 比较口径：>= 120 即可判定「至少 12_0」；GL/VK 等无此概念的后端保持 0。
        uint32_t feature_level = 0;
        // feature level 可读名（"12_2" 等）；空 = 未知/不适用
        std::string feature_level_name;
        // fp16 原生能力两层拆分（避免把「编译链可用」误当「设备可跑」）：
        //   fp16_device_support              — 设备/驱动层支持原生 fp16
        //                                      （DX12: D3D12_FEATURE_D3D12_OPTIONS4.Native16BitShaderOpsSupported）
        //   fp16_shader_compiler_available   — 编译链可用（DX12: DXC cs_6_2 -enable-16bit-types 预检）
        //   fp16_native_available            — 两层交集 = 真正可运行的 native fp16
        bool fp16_device_support = false;
        bool fp16_shader_compiler_available = false;
        bool fp16_native_available = false;
        // 独立 compute 队列数（0 = 无/未知；DX12 三队列实现上报 1，尚未上报的后端保持 0）
        uint32_t compute_queue_count = 0;
    };

    // ===== 新增：暂存缓冲方向 =====
    enum class staging_direction {
        upload,       // CPU → GPU
        readback,     // GPU → CPU
        bidirectional
    };

    // 设备接口 — 用于创建所有 GPU 资源和同步对象
    // 生命周期：device → resources（device 必须比其创建的所有资源存活更久）
    class device {
    public:
        device() = default;
        virtual ~device() = default;

        /**
         * @brief 创建缓冲区
         * @param size 缓冲区大小（字节）
         * @param type 缓冲区类型（vertex、index、uniform、storage 等）
         * @param usage 使用方式（static、dynamic、stream）
         * @param properties 内存属性（host_visible、device_local 等）
         * @return 缓冲区对象，失败返回 nullptr
         */
        virtual std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) = 0;

        /**
         * @brief 创建纹理
         * @param type 纹理类型（1D、2D、3D、cube）
         * @param format 纹理格式（rgba8、rgba16f、depth24_stencil8 等）
         * @param extents 纹理尺寸
         * @param mip_levels mipmap 层级数（1 = 无 mipmap）
         * @param array_layers 纹理数组层数（1 = 非数组纹理）
         * @param usage 纹理用途（sampled、storage、render_target 等）
         * @return 纹理对象，失败返回 nullptr
         */
        virtual std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) = 0;

        /**
         * @brief 创建采样器
         * @param mag_filter 放大过滤器
         * @param min_filter 缩小过滤器
         * @param address_u U 方向寻址模式
         * @param address_v V 方向寻址模式
         * @param address_w W 方向寻址模式
         * @param compare_op 深度比较操作（仅阴影采样器有效）
         * @return 采样器对象，失败返回 nullptr
         */
        virtual std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) = 0;

        /**
         * @brief 创建着色器
         * @param shader_code 着色器源码（GLSL 或 HLSL 字符串）
         * @param entry_point 入口函数名（DX12 需要，OpenGL 可空）
         * @return 着色器对象，失败返回 nullptr
         */
        virtual std::unique_ptr<shader> create_shader(
            const std::string& shader_code,
            const std::string& entry_point
        ) = 0;

        /// 创建管线布局
        virtual std::unique_ptr<pipeline_layout> create_pipeline_layout() = 0;

        /**
         * @brief 创建图形管线
         * @param create_info 管线创建参数（顶点布局、光栅化状态、混合状态等）
         * @param vertex_shader 顶点着色器（可空，需在 create_info 中指定）
         * @param fragment_shader 片段着色器（可空，需在 create_info 中指定）
         * @param layout 管线布局（可空）
         * @param render_pass 渲染通道（指定输出格式，不可空）
         * @return 图形管线对象，失败返回 nullptr
         */
        virtual std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& create_info,
            shader* vertex_shader,
            shader* fragment_shader,
            pipeline_layout* layout,
            render_pass* render_pass
        ) = 0;

        /**
         * @brief 创建计算管线
         * @param compute_shader 计算着色器
         * @param layout 管线布局（可空）
         * @return 计算管线对象，失败返回 nullptr
         */
        virtual std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* compute_shader,
            pipeline_layout* layout
        ) = 0;

        /// 创建命令池
        virtual std::unique_ptr<command_pool> create_command_pool() = 0;

        /// 创建描述符池
        virtual std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& create_info
        ) = 0;

        /// 创建同步 fence（用于 CPU-GPU 同步）
        virtual std::unique_ptr<fence> create_fence(bool signaled = false) = 0;
        /// 创建信号量（用于 GPU-GPU 同步）
        virtual std::unique_ptr<semaphore> create_semaphore() = 0;

        /// 创建交换链
        virtual std::unique_ptr<swapchain> create_swapchain(
            void* window_handle,
            extents2d extents
        ) = 0;

        /// 创建渲染通道（指定颜色/深度/模板附件的加载和存储行为）
        virtual std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& create_info
        ) = 0;

        /**
         * @brief 创建帧缓冲区
         * @param render_pass 关联的渲染通道（用于匹配附件格式）
         * @param extents 帧缓冲区尺寸
         * @return 帧缓冲区对象，失败返回 nullptr
         * @note 颜色附件通过 framebuffer_create_info 的 attachments 字段设置
         */
        virtual std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents
        ) = 0;

        /// 创建附件化帧缓冲区（T4 反哺：跨后端统一附件描述）
        /// 默认实现忽略 create_info 并转发到两参旧接口；GL 与 DX12 覆写以实际
        /// 挂载颜色/深度模板附件；Vulkan 本轮暂不实现附件挂载（保持编译通过）。
        virtual std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents,
            const framebuffer_create_info& /*create_info*/
        ) {
            return create_framebuffer(render_pass, extents);
        }

        /// 查询着色器命名 uniform 的后端位置（T4 反哺，转发到 shader 接口）
        virtual int get_uniform_location(const shader& sh, const std::string& name) const {
            return sh.get_uniform_location(name);
        }

        /// 查询着色器编译/链接日志（T4 反哺，转发到 shader 接口）
        virtual std::string get_shader_compile_log(const shader& sh) const {
            return sh.get_compile_log();
        }

        // 获取设备特性
        virtual backend_type get_backend_type() const = 0;
        virtual bool supports_feature(const std::string& feature) const = 0;

        // ===== 新增：设备信息查询 =====
        virtual device_info get_device_info() const = 0;

        // ===== T10.2：可扩展能力键查询（G8，与 supports_feature 互补） =====
        // 默认实现按 get_device_info() 的结构化字段派生（未上报 ⇒ false），
        // 后端可覆写做更省的判定。键大小写敏感，未知键一律 false
        //（与 supports_feature「表外一律 false、不虚报」口径一致）。
        // 支持键：
        //   "fp16_native"        info.fp16_native_available（设备 + 编译链交集）
        //   "fp16_device"        info.fp16_device_support（仅设备/驱动）
        //   "fp16_compiler"      info.fp16_shader_compiler_available（仅编译链，如 DX12 DXC）
        //   "compute_queue"      info.compute_queue_count > 0（具备独立 compute 队列）
        //   "feature_level_12_0" / "feature_level_12_1" / "feature_level_12_2"
        //   "ssbo_size_reported" info.max_storage_buffer_size > 0（SSBO 上限已上报）
        //   "vram_reported"      info.dedicated_video_memory > 0（专用显存已上报）
        virtual bool supports_capability(const std::string& capability) const {
            const device_info info = get_device_info();
            if (capability == "fp16_native") {
                return info.fp16_native_available;
            }
            if (capability == "fp16_device") {
                return info.fp16_device_support;
            }
            if (capability == "fp16_compiler") {
                return info.fp16_shader_compiler_available;
            }
            if (capability == "compute_queue") {
                return info.compute_queue_count > 0;
            }
            if (capability == "feature_level_12_0") {
                return info.feature_level >= 120;
            }
            if (capability == "feature_level_12_1") {
                return info.feature_level >= 121;
            }
            if (capability == "feature_level_12_2") {
                return info.feature_level >= 122;
            }
            if (capability == "ssbo_size_reported") {
                return info.max_storage_buffer_size > 0;
            }
            if (capability == "vram_reported") {
                return info.dedicated_video_memory > 0;
            }
            return false;
        }

        // ===== 新增：纹理格式支持查询 =====
        virtual bool supports_texture_format(texture_format format) const = 0;

        // ===== 新增：暂存缓冲区创建 =====
        virtual std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction direction = staging_direction::bidirectional
        ) = 0;

        // ===== 新增：暂存缓冲辅助操作 =====
        // 上传数据到 GPU（统一 upload_to_gpu 逻辑）
        // OpenGL: map → memcpy → unmap
        // DX12:   创建临时 command list → copy → ExecuteCommandLists → fence wait
        virtual bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) = 0;

        // DX1 · Prologue 批量上传窗口（可选优化，不影响单次语义）：
        //   begin 与 end 之间的 upload_buffer_to_gpu 可被后端合并提交
        //   （DX12：全部入队后三段各一次 fence wait，而非每次上传 3 次）。
        //   end 返回前必须保证窗口内全部上传对后续计算可见（与逐次同步语义一致）。
        //   默认 no-op（GL/WebUI/debug 等维持逐条同步上传，不劣化）。
        //   非线程安全：与 device 其它接口一样，调用方串行使用。
        virtual bool begin_upload_batch() { return true; }
        virtual bool end_upload_batch() { return true; }
        // 当前是否已在批量上传窗口内（默认 false = 无窗口概念）
        // R3：upload_batch_scope 嵌套判定用 —— 外层已开窗时内层 no-op，
        // 避免内层 begin 触发 flush 拆散本应合并的上传窗口。
        virtual bool is_upload_batch_active() const { return false; }

        // 从 GPU 读回数据（统一 download_from_gpu 逻辑）
        // OpenGL: map → memcpy → unmap
        // DX12:   map READBACK buffer → memcpy → unmap
        virtual bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) = 0;

        // DX2 · 多缓冲合并读回（Detect 三图等）：
        //   一次调用把多个 buffer 的 GPU→HOST 搬运合并提交。
        //   DX12：全部「过渡→拷贝→回迁」三段各一次 fence wait（而非每缓冲 3 次）。
        //   默认实现 = 逐条 download_buffer_from_gpu（GL 等后端不劣化）。
        //   调用方须已关批（不在 Compute 段录制中调用）；全部成功才返回 true。
        struct download_request {
            buffer* staging = nullptr;
            void*   out_data = nullptr;
            size_t  size = 0;
        };
        virtual bool download_buffers_from_gpu(const std::vector<download_request>& reqs) {
            for (const auto& r : reqs) {
                if (!download_buffer_from_gpu(r.staging, r.out_data, r.size)) return false;
            }
            return true;
        }

        // ===== 后端唯一执行线程（GL 提交执行器）接入 =====
        // 资源创建/上传这类「会触达 GPU 的设备调用」同样受 GL 单线程约束：跨线程
        // 调用须投递到执行线程。缺省三件套 = 无此概念（DX12/VK/WebUI 原地执行）。
        // 语义与 command_buffer 的同名三件套一致。
        virtual bool has_submit_executor() const { return false; }
        virtual bool is_executor_thread() const { return true; }
        virtual bool run_on_submit_executor(const std::function<void()>& fn) {
            if (fn) fn();
            return true;
        }
    };

}
