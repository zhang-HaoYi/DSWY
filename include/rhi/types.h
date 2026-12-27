#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <stdexcept>
#include "../config.hpp"
#include "../debug/debug_config.hpp"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    class texture;

    // 渲染后端类型
    enum class backend_type {
        none,
        opengl,
        vulkan,
        directx12,
        metal,
        webui
    };

    // 命令队列类型（描述后端能力的"最大值"，即 DX 的主形态）
    // DX12：三条真实硬件队列，graphics/compute/copy 各自独立可并行；
    // GL：单上下文单队列，三个枚举值多对一软映射到同一个软实现队列，
    //     按提交顺序执行、无并行（符合"就繁原则"，DX 直接实现，GL 软/空位实现）。
    enum class command_queue_type {
        graphics,   // DIRECT：图形 + 计算（渲染/计算默认队列）
        compute,    // COMPUTE：纯计算，可与 graphics/copy 并行（DX 计算队列）
        copy        // COPY：上传/读回（DX 原生 COPY 队列）
    };

    // 着色器阶段
    enum class shader_stage {
        vertex,
        fragment,
        geometry,
        compute,
        tess_control,
        tess_evaluation
    };

    // 图元拓扑
    enum class primitive_topology {
        point_list,
        line_list,
        line_strip,
        triangle_list,
        triangle_strip,
        triangle_fan,
        line_list_with_adjacency,
        line_strip_with_adjacency,
        triangle_list_with_adjacency,
        triangle_strip_with_adjacency,
        patch_list
    };

    // 前向面方向
    enum class front_face {
        clockwise,
        counter_clockwise
    };

    // 深度边界测试
    enum class depth_bounds_test {
        disabled,
        enabled
    };

    // 模板操作
    enum class stencil_op {
        keep,
        zero,
        replace,
        increment_and_clamp,
        decrement_and_clamp,
        invert,
        increment_and_wrap,
        decrement_and_wrap
    };

    // 混合因子
    enum class blend_factor {
        zero,
        one,
        src_color,
        one_minus_src_color,
        dst_color,
        one_minus_dst_color,
        src_alpha,
        one_minus_src_alpha,
        dst_alpha,
        one_minus_dst_alpha,
        constant_color,
        one_minus_constant_color,
        constant_alpha,
        one_minus_constant_alpha,
        src_alpha_saturate,
        src1_color,
        one_minus_src1_color,
        src1_alpha,
        one_minus_src1_alpha
    };

    // 混合操作
    enum class blend_op {
        add,
        subtract,
        reverse_subtract,
        min,
        max
    };

    // 颜色组件标志
    enum class color_component_flag : uint8_t {
        r = 1 << 0,
        g = 1 << 1,
        b = 1 << 2,
        a = 1 << 3,
        rgba = r | g | b | a
    };

    // 索引类型
    enum class index_type {
        uint16,
        uint32
    };

    // 加载操作
    enum class load_op {
        load,
        clear,
        dont_care
    };

    // 存储操作
    enum class store_op {
        store,
        dont_care
    };

    // 缓冲区类型
    enum class buffer_type {
        vertex,
        index,
        uniform,
        storage,
        staging
    };

    // 缓冲区使用标志
    enum class buffer_usage {
        none = 0,
        transfer_src = 1 << 0,
        transfer_dst = 1 << 1,
        vertex_buffer = 1 << 2,
        index_buffer = 1 << 3,
        uniform_buffer = 1 << 4,
        storage_buffer = 1 << 5
    };

    // 内存属性
    enum class memory_property {
        none = 0,
        host_visible = 1 << 0,
        host_coherent = 1 << 1,
        device_local = 1 << 2
    };

    // 纹理格式
    enum class texture_format {
        none,
        // 颜色格式
        r8_unorm,
        r8g8_unorm,
        r8g8b8_unorm,
        r8g8b8a8_unorm,
        r8g8b8a8_srgb,
        b8g8r8a8_unorm,
        b8g8r8a8_srgb,
        r16_unorm,
        r16g16_unorm,
        r16g16b16a16_unorm,
        r16g16b16a16_float,
        r16g16_float,
        r32_float,
        r32g32_float,
        r32g32b32_float,
        r32g32b32a32_float,
        // 整数格式（着色器侧以 uvecN 读写，采样必须用 NEAREST）
        r32_uint,        // R32_UINT：单通道 32 位无符号整数
        r32g32_uint,     // R32G32_UINT：双通道 32 位无符号整数（Census 48 bit 用 uvec2 承载）
        // 深度格式
        d16_unorm,
        d24_unorm_s8_uint,
        d32_float,
        d32_float_s8_uint,
        // 压缩格式
        bc1_rgb_unorm,
        bc1_rgba_unorm,
        bc2_unorm,
        bc3_unorm,
        bc4_unorm,
        bc5_unorm,
        bc6h_ufloat,
        bc7_unorm
    };

    // 纹理类型
    enum class texture_type {
        texture_2d,
        texture_3d,
        texture_cube
    };

    // 纹理使用标志
    enum class texture_usage {
        none = 0,
        transfer_src = 1 << 0,
        transfer_dst = 1 << 1,
        sampled = 1 << 2,
        storage = 1 << 3,
        color_attachment = 1 << 4,
        depth_stencil_attachment = 1 << 5
    };

    // 采样器过滤模式
    enum class filter_mode {
        nearest,
        linear
    };

    // 采样器地址模式
    enum class address_mode {
        repeat,
        mirrored_repeat,
        clamp_to_edge,
        clamp_to_border
    };

    // 比较操作
    enum class compare_op {
        never,
        less,
        equal,
        less_or_equal,
        greater,
        not_equal,
        greater_or_equal,
        always
    };

    // 剔除模式
    enum class cull_mode {
        none,
        front,
        back
    };

    // 多边形模式
    enum class polygon_mode {
        fill,
        line,
        point
    };

    // 顶点格式
    enum class vertex_format {
        none,
        float32x1,
        float32x2,
        float32x3,
        float32x4,
        int32x1,
        int32x2,
        int32x3,
        int32x4,
        uint32x1,
        uint32x2,
        uint32x3,
        uint32x4,
        unorm8x4   // 归一化 RGBA8（UI 顶点色：4×uint8 → [0,1]）
    };

    // 资源状态
    enum class resource_state {
        undefined,
        common,
        vertex_and_constant_buffer,
        index_buffer,
        uniform_buffer,
        render_target,
        depth_write,
        depth_read,
        shader_resource,
        unordered_access,
        copy_source,
        copy_destination
    };

    // 结构体定义
    struct extents2d {
        uint32_t width;
        uint32_t height;
    };

    struct extents3d {
        uint32_t width;
        uint32_t height;
        uint32_t depth;
    };

    struct rect2d {
        int32_t x;
        int32_t y;
        uint32_t width;
        uint32_t height;
    };

    struct clear_value {
        union {
            float color[4];
            struct {
                float depth;
                uint32_t stencil;
            } depth_stencil;
        } value;

        clear_value() {
            for (int i = 0; i < 4; ++i) value.color[i] = 0.0f;
        }

        static clear_value color_clear(float r, float g, float b, float a) {
            clear_value cv;
            cv.value.color[0] = r;
            cv.value.color[1] = g;
            cv.value.color[2] = b;
            cv.value.color[3] = a;
            return cv;
        }

        static clear_value depth_stencil_clear(float depth, uint32_t stencil) {
            clear_value cv;
            cv.value.depth_stencil.depth = depth;
            cv.value.depth_stencil.stencil = stencil;
            return cv;
        }
    };

    // 顶点输入属性描述
    struct vertex_input_attribute {
        uint32_t location;
        uint32_t binding;
        vertex_format format;
        uint32_t offset;
    };

    // 顶点输入绑定描述
    struct vertex_input_binding {
        uint32_t binding;
        uint32_t stride;
        bool input_rate_instance;
    };

    // 顶点输入状态
    struct vertex_input_state {
        std::vector<vertex_input_binding> bindings;
        std::vector<vertex_input_attribute> attributes;
    };

    // 输入装配状态
    struct input_assembly_state {
        primitive_topology topology = primitive_topology::triangle_list;
        bool primitive_restart_enable = false;
    };

    // 视口
    struct viewport {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float min_depth = 0.0f;
        float max_depth = 1.0f;
    };

    // 裁剪矩形
    struct scissor {
        int32_t x = 0;
        int32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    // 光栅化状态
    struct rasterization_state {
        bool depth_clamp_enable = false;
        bool rasterizer_discard_enable = false;
        polygon_mode polygon_mode_ = polygon_mode::fill;
        cull_mode cull_mode_ = cull_mode::back;
        front_face front_face_ = front_face::counter_clockwise;
        bool depth_bias_enable = false;
        float depth_bias_constant_factor = 0.0f;
        float depth_bias_clamp = 0.0f;
        float depth_bias_slope_factor = 0.0f;
        float line_width = 1.0f;
    };

    // 多重采样状态
    struct multisample_state {
        uint32_t rasterization_samples = 1;
        bool sample_shading_enable = false;
        float min_sample_shading = 0.0f;
        uint32_t sample_mask = 0xFFFFFFFF;
        bool alpha_to_coverage_enable = false;
        bool alpha_to_one_enable = false;
    };

    // 模板操作状态
    struct stencil_op_state {
        stencil_op fail_op = stencil_op::keep;
        stencil_op pass_op = stencil_op::keep;
        stencil_op depth_fail_op = stencil_op::keep;
        compare_op compare_op_ = compare_op::always;
        uint32_t compare_mask = 0xFF;
        uint32_t write_mask = 0xFF;
        uint32_t reference = 0;
    };

    // 深度模板状态
    struct depth_stencil_state {
        bool depth_test_enable = true;
        bool depth_write_enable = true;
        compare_op depth_compare_op = compare_op::less;
        bool depth_bounds_test_enable = false;
        bool stencil_test_enable = false;
        stencil_op_state front;
        stencil_op_state back;
        float min_depth_bounds = 0.0f;
        float max_depth_bounds = 1.0f;
    };

    // 颜色混合附件状态
    struct color_blend_attachment_state {
        bool blend_enable = false;
        blend_factor src_color_blend_factor = blend_factor::one;
        blend_factor dst_color_blend_factor = blend_factor::zero;
        blend_op color_blend_op = blend_op::add;
        blend_factor src_alpha_blend_factor = blend_factor::one;
        blend_factor dst_alpha_blend_factor = blend_factor::zero;
        blend_op alpha_blend_op = blend_op::add;
        uint8_t color_write_mask = static_cast<uint8_t>(color_component_flag::rgba);
    };

    // 颜色混合状态
    struct color_blend_state {
        bool logic_op_enable = false;
        std::vector<color_blend_attachment_state> attachments;
        float blend_constants[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    };

    // 管线渲染状态
    struct pipeline_rendering_state {
        std::vector<texture_format> color_attachment_formats;
        texture_format depth_attachment_format = texture_format::none;
        texture_format stencil_attachment_format = texture_format::none;
    };

    // 图形管线创建信息
    struct graphics_pipeline_create_info {
        std::string name;
        vertex_input_state vertex_input;
        input_assembly_state input_assembly;
        viewport viewport_state;
        scissor scissor_state;
        rasterization_state rasterization;
        multisample_state multisample;
        depth_stencil_state depth_stencil;
        color_blend_state color_blend;
        pipeline_rendering_state rendering;
    };

    // 附件描述
    struct attachment_description {
        texture_format format = texture_format::none;
        uint32_t samples = 1;
        rhi::load_op color_load_op = rhi::load_op::clear;
        rhi::store_op color_store_op = rhi::store_op::store;
        rhi::load_op stencil_load_op = rhi::load_op::dont_care;
        rhi::store_op stencil_store_op = rhi::store_op::dont_care;
        resource_state initial_layout = resource_state::undefined;
        resource_state final_layout = resource_state::render_target;
    };

    // 附件引用
    struct attachment_reference {
        uint32_t attachment = 0;
        resource_state layout = resource_state::render_target;
    };

    // 子通道描述
    struct subpass_description {
        std::vector<attachment_reference> color_attachments;
        std::vector<attachment_reference> input_attachments;
        std::optional<attachment_reference> depth_stencil_attachment;
        std::vector<attachment_reference> resolve_attachments;
        uint32_t preserve_attachment_mask = 0;
    };

    // 渲染通道创建信息
    struct render_pass_create_info {
        std::vector<attachment_description> attachments;
        std::vector<subpass_description> subpasses;
    };

    // 帧缓冲区附件描述（T4 反哺：附件化 framebuffer，跨后端统一）
    struct framebuffer_attachment {
        texture* tex = nullptr;   // 附加的纹理对象（颜色或深度模板）
        uint32_t mip_level = 0;
        uint32_t array_layer = 0;
    };

    struct framebuffer_create_info {
        std::vector<framebuffer_attachment> color_attachments;
        framebuffer_attachment depth_stencil_attachment;
    };

    // 动态图形状态（T4 反哺：深度/剔除/模板/线宽/点大小运行期覆盖）
    // 每个字段独立可选：仅被设置的字段覆盖管线创建时的静态预设，其余保持原值。
    // OpenGL：直接映射 glDepthFunc/glDepthMask/glCullFace/glLineWidth/glPointSize 等。
    // DX12：合并到当前管线的创建信息后切换对应 PSO（动态状态按状态签名缓存）。
    // Vulkan：本轮暂不实现（保持编译通过）。
    struct dynamic_graphics_state {
        std::optional<depth_stencil_state> depth_stencil;
        std::optional<cull_mode> cull_mode_;
        std::optional<front_face> front_face_;
        std::optional<polygon_mode> polygon_mode_;
        std::optional<float> line_width;
        std::optional<float> point_size;

        bool empty() const {
            return !depth_stencil && !cull_mode_ && !front_face_ &&
                   !polygon_mode_ && !line_width && !point_size;
        }
    };

    // 跨后端图形 uniform 地址约定（T4 反哺）：
    //   OpenGL: location 为 glGetUniformLocation 返回值（device::get_uniform_location 查询）。
    //   DX12:   location 为根参数 0（b0 根常量块）内的 32 位浮点偏移；
    //           matrix4f 占 16 槽、vec4 占 4 槽、float/int 占 1 槽。
    constexpr uint32_t k_graphics_root_constant_param = 0;
    constexpr uint32_t k_graphics_root_constant_float_capacity = 40;

    // 操作符重载
    inline buffer_usage operator|(buffer_usage a, buffer_usage b) {
        return static_cast<buffer_usage>(static_cast<int>(a) | static_cast<int>(b));
    }

    inline texture_usage operator|(texture_usage a, texture_usage b) {
        return static_cast<texture_usage>(static_cast<int>(a) | static_cast<int>(b));
    }

    inline memory_property operator|(memory_property a, memory_property b) {
        return static_cast<memory_property>(static_cast<int>(a) | static_cast<int>(b));
    }

    inline color_component_flag operator|(color_component_flag a, color_component_flag b) {
        return static_cast<color_component_flag>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
    }

    // RHI错误类
    class rhi_error : public std::runtime_error {
    public:
        explicit rhi_error(const std::string& message) : std::runtime_error(message) {}
        explicit rhi_error(const char* message) : std::runtime_error(message) {}
    };

    // ===== T1：fence wait 埋点的编译期关闭通道（零开销）=====
    //
    // 现状（N3 + R5 + T5-R0）是无条件埋点：每个 wait 一次 relaxed 原子加、
    // 每个 wait 区间一次 steady_clock 取时、每次提交一次线程局部 kind 写。
    // 本块给出一条编译期通道：DSWY_PERF_FENCE_STATS = 0 时全部埋点调用点
    // 整段被 #if 剔除（不留分支、不留计数、不留符号），getter / reset 仍然保留
    // 并恒返回 0，从而不破坏既有引用与链接。
    //
    // 为什么缺省是 1（而不是跟着 DSWY_PERF_PROFILE 走）：
    // 本设施的读数已被生产侧与既有测试消费，默认关掉会直接改行为/红测试：
    //   · src/AI/neural_network/compute/gpu_path_telemetry.cpp（fence_wait_* 快照）
    //   · src/AI/neural_network/training/dag_trainer.cpp（逐轮打印）
    //   · tests: test_fp16_perf_ab（DEBUG_EXPECT_GT(fence_total,0)）、
    //     test_v2_dx12_parallel（断言 batch_tail 次数上下界）、
    //     test_epoch_event_cost / test_vram_pool_baseline /
    //     test_gpu_cpu_benchmark(_dx12)（读数并打印）
    // 故缺省保持既有口径；缺省值已在 include/debug/debug_config.hpp 统合登记（口径唯一，
    // 旁路开关映射表见 docs/开发手册/rhi/debug/README.md），要拿零开销关闭态构建时
    // 配置期传 -DDSWY_PERF_FENCE_STATS=0（非缺省值才全局下发）。
    // 定义 DSWY_PERF_PROFILE 时同样为 1（profile 本身就要这些读数）。

    // 编译期常量形态（供调用方写 static_assert / if constexpr，避免 #if 满天飞）
    inline constexpr bool rhi_perf_fence_stats_enabled = (DSWY_PERF_FENCE_STATS != 0);

    // N3：fence wait 观测（进程级；DX12 wait_for_queue / GL submit_and_wait 埋点）
    // 纯计数、不改控制流；reset 供 benchmark 在两段测量间清零。
    //
    // R5：按来源分项计数（batch_tail / transfer / other）。
    // 分类方式：线程局部「当前 kind」——调用方在可能触发 wait 的区间外
    // 套 fence_wait_kind_guard（RAII），wait 埋点读取当前 kind 入桶；
    // 未标记的 wait 记 other。分项之和 ≡ 总 fence_wait_count。
    enum class fence_wait_kind : int {
        batch_tail = 0,  // end_batch_submit / flush_batch / 拆批·单算子 submit_and_wait
        transfer   = 1,  // upload/download/flush_pending_uploads 终点 wait_for_queue
        other      = 2,  // 未分类（析构 wait 等）
        count      = 3
    };

    // 记一次 fence wait（用当前线程的 kind）
    DSWY_API void note_fence_wait();
    // 记一次 fence wait（显式 kind，不改线程当前 kind）
    DSWY_API void note_fence_wait(fence_wait_kind kind);

    // 线程局部当前 kind（默认 other）
    DSWY_API void set_current_fence_wait_kind(fence_wait_kind kind);
    DSWY_API fence_wait_kind current_fence_wait_kind();

    // RAII：在作用域内把当前线程的 fence wait kind 设为 kind，析构还原
    class fence_wait_kind_guard {
    public:
        explicit fence_wait_kind_guard(fence_wait_kind kind)
            : prev_(current_fence_wait_kind()) {
            set_current_fence_wait_kind(kind);
        }
        ~fence_wait_kind_guard() { set_current_fence_wait_kind(prev_); }
        fence_wait_kind_guard(const fence_wait_kind_guard&) = delete;
        fence_wait_kind_guard& operator=(const fence_wait_kind_guard&) = delete;
    private:
        fence_wait_kind prev_;
    };

    // 总计（≡ 各分项之和）
    DSWY_API uint64_t fence_wait_count();
    // 分项
    DSWY_API uint64_t fence_wait_count(fence_wait_kind kind);
    DSWY_API void reset_fence_wait_count();

    // ── T5-R0：在既有次数记账旁增加耗时累计（纯观测）──
    // µs 精度原子累加（分桶与次数共用既有 fence_wait_kind；逐次截断到 ms 会丢
    // 亚毫秒×数千次的量级，故内部存 µs、读接口同时提供 us/ms）。
    // 次数口径零改动：只在 note_fence_wait（次数）之后由 fence_wait_elapsed 追加。
    // reset_fence_wait_count() 与计数一并复位（同一测量段语义，见实现处注释）。
    DSWY_API void add_fence_wait_us(fence_wait_kind kind, uint64_t us);
    // 耗时·总计 / 分项（µs）
    DSWY_API uint64_t fence_wait_us();
    DSWY_API uint64_t fence_wait_us(fence_wait_kind kind);
    // 耗时·总计 / 分项（ms = µs/1000 截断；分项之和 ≈ 总计，仅差截断余量）
    DSWY_API uint64_t fence_wait_ms();
    DSWY_API uint64_t fence_wait_ms(fence_wait_kind kind);

    // ── T2-A B4：执行线程轮询 / 投递方等待观测（纯观测，不改控制流）──
    // 与既有 fence_wait 次数/墙钟分桶并列，新增三组读数：
    //   fence_poll_count / fence_poll_us  —— 执行线程 0 超时轮询次数与其耗时（kind 取
    //                                        轮询时线程当前 kind，通常 other）
    //   fence_poster_wait_us             —— 投递方在 wait_fence 上的墙钟（kind 取等待
    //                                        时调用方 guard，通常 batch_tail）
    // 既有 fence_wait_count / fence_wait_us 的次数与语义零改动；DSWY_PERF_FENCE_STATS=0
    // 时这些 getter 恒返回 0（关闭态恒 0），reset_fence_wait_count 一并清零。
    DSWY_API void add_fence_poll_sample(uint64_t us);
    DSWY_API uint64_t fence_poll_count();
    DSWY_API uint64_t fence_poll_us();
    DSWY_API uint64_t fence_poll_ms();
    DSWY_API void add_fence_poster_wait_us(fence_wait_kind kind, uint64_t us);
    DSWY_API uint64_t fence_poster_wait_us();
    DSWY_API uint64_t fence_poster_wait_us(fence_wait_kind kind);
    DSWY_API uint64_t fence_poster_wait_ms();
    DSWY_API uint64_t fence_poster_wait_ms(fence_wait_kind kind);

    // T5-R0：fence 等待耗时累计 RAII —— 紧随 note_fence_wait()（次数）构造，
    // 析构时把本作用域墙钟按「构造时线程当前 kind」入 µs 桶（guard 内构造保证
    // kind 与同一次 note 一致；纯观测，不改控制流/次数）。
    //
    // T1：DSWY_PERF_FENCE_STATS=0 时本类退化为空类（不取时、不入桶）——
    // 调用点源码不变（仍可构造 fence_wait_elapsed waited;），但编译器优化后
    // 不留 steady_clock 调用、不留原子加、不留成员。（不做成宏是因为调用点
    // 很多，宏化会逼着改 6 处调用点源码，收益为零。）
    class fence_wait_elapsed {
#if DSWY_PERF_FENCE_STATS
    public:
        fence_wait_elapsed()
            : kind_(current_fence_wait_kind()),
              t0_(std::chrono::steady_clock::now()) {}
        ~fence_wait_elapsed() {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0_).count();
            add_fence_wait_us(kind_, us > 0 ? static_cast<uint64_t>(us) : 0ull);
        }
        fence_wait_elapsed(const fence_wait_elapsed&) = delete;
        fence_wait_elapsed& operator=(const fence_wait_elapsed&) = delete;
    private:
        fence_wait_kind kind_;
        std::chrono::steady_clock::time_point t0_;
#else
    public:
        fence_wait_elapsed() = default;
        ~fence_wait_elapsed() = default;
        fence_wait_elapsed(const fence_wait_elapsed&) = delete;
        fence_wait_elapsed& operator=(const fence_wait_elapsed&) = delete;
#endif
    };

    // ── T1：埋点调用点的编译期门（源级 #if，供后端实现头统一使用）──
    // 用法（DX12/GL 的 wait 路径）：
    //     #if DSWY_PERF_FENCE_STATS
    //         note_fence_wait();
    //         fence_wait_elapsed waited;
    //     #endif
    // 关闭时该段整段消失（无调用、无符号引用）。
    // getter / reset 保留且恒返回 0：保证既有测试与 telemetry 引用照旧编译。
    //
    // fence_wait_kind_guard 不参与关闭：它只是线程局部 kind 的 RAII 标记，
    // 且调用点分布广（compute_shader.h / dx12_device.h），关掉它会连带改控制流
    // 观测形态；保留它为轻量空转（count=0 时读到的分项自然全 0）。

}
