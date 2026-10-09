/**
 * @file stereo_camera.cpp
 * @brief 双目相机实现
 *
 * 拼接帧读取与左右目拆分、CPU（StereoSGBM）/ GPU（RHI OpenGL 计算着色器）
 * 双路视差深度计算、runtime 内存池中间缓冲管理。
 * GPU 路径参照 src/CV/gpu/gpu_backend.cpp 的管线创建与 dispatch 流程：
 * dispatch 前必须 create_and_bind_descriptor_set 并绑定全部资源。
 * GL 上下文与创建线程亲和：所有 GL 调用（含管线创建/销毁前的解绑）独占专用深度线程。
 */

#include "CV/camera/stereo_camera.h"

#include <algorithm>
#include <cstring>

#include <opencv2/imgproc.hpp>
#include <opencv2/calib3d.hpp>

#include "message/print.hpp"
#include "thread/pool.hpp"
#include "CV/gpu/shaders/stereo_depth_shader.h"

#include <rhi/rhi.h>
#include <rhi/compute_shader.h>
// 后端具体头文件（仅在编译单元中可见，不暴露到公有头）
#include <rhi/opengl/gl_context.h>
#include <rhi/opengl/gl_resources.h>  // gl_texture：RHI 纹理数据上传/读回

namespace CV {

namespace {

// ========== 通用辅助（匿名命名空间） ==========

// 池块 RAII：析构时归还缓冲区（ptr 置空表示所有权已转移）
struct pool_mat_guard {
    runtime::memory::BufferPool* pool = nullptr;
    void* ptr = nullptr;
    ~pool_mat_guard() {
        if (pool && ptr) pool->release_buffer(ptr);
    }
};

// 任意通道 BGR/BGRA/灰度 → CV_8UC1（dst 预分配同尺寸，不触发重分配）
void convert_to_gray(const cv::Mat& src, cv::Mat& dst) {
    if (src.type() == CV_8UC1) {
        src.copyTo(dst);
    } else if (src.channels() == 3) {
        cv::cvtColor(src, dst, cv::COLOR_BGR2GRAY);
    } else {
        cv::cvtColor(src, dst, cv::COLOR_BGRA2GRAY);
    }
}

} // anonymous namespace

// ==================== 构造 / 析构 ====================

StereoCamera::StereoCamera()
    : m_mem_token("StereoCamera", 64 * 1024 * 1024) {}

StereoCamera::~StereoCamera() {
    stop();                    // 基类：停采集循环并等待退出（此后深度线程不再被唤醒）
    shutdown_depth_compute();  // 置退出标志并 join 深度线程（防 UAF）
    shutdown_gpu_pipeline();   // 释放 RHI 资源（深度线程已退出并解除上下文绑定）
}

// ==================== 初始化 ====================

bool StereoCamera::init(int device_id, stereo_layout layout, cv::Size mono_size,
                        int fps, bool show) {
    if (m_is_initialized) {
        print(MES::_err, "<StereoCamera> 已经初始化");
        return false;
    }
    if (layout == stereo_layout::dual_device) {
        print(MES::_war, "<StereoCamera> dual_device 布局请使用 init_dual");
        return false;
    }
    if (mono_size.width <= 0 || mono_size.height <= 0) {
        print(MES::_err, "<StereoCamera> 单目分辨率非法: {}x{}", mono_size.width, mono_size.height);
        return false;
    }
    if (!thread::get_pool().is_initialized()) {
        print(MES::_err, "<StereoCamera> 线程池未初始化，采集循环无法运行");
        return false;
    }

    m_device_id = device_id;
    m_layout = layout;
    m_frame_interval = std::chrono::milliseconds(1000 / (fps > 0 ? fps : 30));
    m_show_flag = show;
    m_window_name = "Stereo Camera " + std::to_string(device_id);

    m_cap = std::make_unique<cv::VideoCapture>(device_id);
    if (!m_cap->isOpened()) {
        print(MES::_err, "<StereoCamera> 无法打开设备 {}（cv::VideoCapture 打开失败：请确认设备 id 有效、未被其他程序占用、且设备支持拼接分辨率）", device_id);
        m_cap.reset();
        return false;
    }

    // 请求 2 倍单目分辨率：left_right → 宽×2，top_bottom → 高×2，
    // automatic 先试宽×2 失败再试高×2
    const int w = mono_size.width;
    const int h = mono_size.height;
    const bool try_wide = (layout == stereo_layout::left_right || layout == stereo_layout::automatic);
    const bool try_tall = (layout == stereo_layout::top_bottom || layout == stereo_layout::automatic);

    // 读回实际分辨率，与本次请求的拼接几何直接比对判定方向，而非按 2:1 宽高比猜测。
    // 历史 bug：旧逻辑按 fw ≈ 2*fh 判左右、fh ≈ 2*fw 判上下，仅对正方形单目成立；
    // 16:9 等非方形单目的左右拼接帧（如 1280x720 单目 → 2560x720，32:9）会被误判
    // 为"无法判定"而拒绝。现改为：请求哪方向就按该方向的拼接尺寸直接比对读回值，
    // 容差取请求维度的 1/8（宽高各自算），兼容设备轻微调整；明显不匹配（如请求
    // 1920 实际读回 2560）仍会被拒绝。
    auto classify = [this](int ew, int eh) -> int {  // 0=不匹配 1=命中本次请求的拼接几何
        const int fw = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH));
        const int fh = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT));
        if (fw <= 0 || fh <= 0) return 0;
        const int tol_w = std::max(4, ew / 8);
        const int tol_h = std::max(4, eh / 8);
        if (std::abs(fw - ew) <= tol_w && std::abs(fh - eh) <= tol_h) return 1;
        return 0;
    };

    int cls = 0;
    if (try_wide) {
        // 左右拼接：请求拼接帧 2w×h，读回一致 → left_right
        m_cap->set(cv::CAP_PROP_FRAME_WIDTH, 2 * w);
        m_cap->set(cv::CAP_PROP_FRAME_HEIGHT, h);
        cls = classify(2 * w, h);
    }
    if (cls == 0 && try_tall) {
        // 上下拼接：请求拼接帧 w×2h，读回一致 → top_bottom
        //（classify 命中本次请求的几何返回 1，此处映射回方向编号 2）
        m_cap->set(cv::CAP_PROP_FRAME_WIDTH, w);
        m_cap->set(cv::CAP_PROP_FRAME_HEIGHT, 2 * h);
        cls = (classify(w, 2 * h) == 1) ? 2 : 0;
    }
    if (cls == 0) {
        print(MES::_err, "<StereoCamera> 设备 {} 不支持双目拼接分辨率 {}x{}（实际 {}x{}）",
              device_id, w, h,
              static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH)),
              static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT)));
        m_cap.reset();
        return false;
    }

    // 显式布局：强制按指定方向校验
    if (layout == stereo_layout::left_right && cls != 1) {
        print(MES::_err, "<StereoCamera> 设备 {} 实际为上下拼接，与请求的 left_right 不符", device_id);
        m_cap.reset();
        return false;
    }
    if (layout == stereo_layout::top_bottom && cls != 2) {
        print(MES::_err, "<StereoCamera> 设备 {} 实际为左右拼接，与请求的 top_bottom 不符", device_id);
        m_cap.reset();
        return false;
    }

    m_resolved_layout = (cls == 1) ? stereo_layout::left_right : stereo_layout::top_bottom;
    m_layout_resolved = true;

    // 读回实际分辨率，推导单目尺寸
    const int fw = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH));
    const int fh = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT));
    m_mono_size = (cls == 1) ? cv::Size(fw / 2, fh) : cv::Size(fw, fh / 2);
    if (m_mono_size != mono_size) {
        print(MES::_war, "<StereoCamera> 实际单目分辨率 {}x{} 与请求 {}x{} 不一致，按实际值处理",
              m_mono_size.width, m_mono_size.height, mono_size.width, mono_size.height);
    }

    // 探测一帧：确认设备可用并确定帧类型（内存池按单目图字节数分块）
    cv::Mat probe;
    if (!m_cap->read(probe) || probe.empty()) {
        print(MES::_err, "<StereoCamera> 设备 {} 打开后无有效帧", device_id);
        m_cap.reset();
        return false;
    }
    m_frame_type = probe.type();

    // 内存池：块大小 = 单目图字节数；预算覆盖 拆分缓存 2 + 拆分在途 2 + 深度中间 2 + 余量
    const size_t mono_bytes =
        static_cast<size_t>(m_mono_size.area()) * static_cast<size_t>(probe.elemSize());
    const size_t needed_budget = mono_bytes * 10;
    if (m_mem_token.budget() < needed_budget) {
        m_mem_token.expand_budget(needed_budget - m_mem_token.budget());
    }
    m_pool = std::make_unique<runtime::memory::BufferPool>(m_mem_token, mono_bytes, 8);

    m_is_initialized = true;

    // 启动专用深度计算线程：GL 上下文线程亲和，GL 调用独占本线程
    m_depth_thread = std::thread(&StereoCamera::depth_thread_func, this);

    print(MES::_inf, "<StereoCamera> 初始化成功: 设备 {} 布局 {} 单目 {}x{}",
          device_id,
          (m_resolved_layout == stereo_layout::left_right ? "left_right" : "top_bottom"),
          m_mono_size.width, m_mono_size.height);
    return true;
}

bool StereoCamera::init_dual(int left_device_id, int right_device_id, int fps, bool show) {
    (void)left_device_id;
    (void)right_device_id;
    (void)fps;
    (void)show;
    print(MES::_war, "<StereoCamera> init_dual 未实现");
    return false;
}

// ==================== 图像获取 ====================

bool StereoCamera::get_left_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_pair_mutex);
    if (m_pair.left.empty()) return false;
    output = m_pair.left.clone();  // 深拷贝出池
    return true;
}

bool StereoCamera::get_right_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_pair_mutex);
    if (m_pair.right.empty()) return false;
    output = m_pair.right.clone();  // 深拷贝出池
    return true;
}

bool StereoCamera::get_depth_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_depth_mutex);
    if (m_depth_image.empty()) return false;
    output = m_depth_image.clone();
    return true;
}

// ==================== 采集 ====================

bool StereoCamera::cap_ture_frame(cv::Mat& color, cv::Mat& depth) {
    if (!m_cap || !m_cap->isOpened()) return false;
    (void)depth;  // 深度由专用线程异步计算写入 m_depth_image，本函数不触碰（基类约定）

    cv::Mat frame;
    if (!m_cap->read(frame) || frame.empty()) return false;

    // 按已判定布局计算左右 ROI
    const int mw = m_mono_size.width;
    const int mh = m_mono_size.height;
    if (mw <= 0 || mh <= 0) return false;
    const cv::Rect left_rect(0, 0, mw, mh);
    const cv::Rect right_rect = (m_resolved_layout == stereo_layout::left_right)
        ? cv::Rect(mw, 0, mw, mh)
        : cv::Rect(0, mh, mw, mh);
    if (frame.cols < right_rect.x + right_rect.width ||
        frame.rows < right_rect.y + right_rect.height) {
        return false;  // 拼接帧分辨率与布局不符
    }

    // 拆分到中间缓冲（池优先，耗尽回退堆）
    pool_mat_guard left_guard, right_guard;
    left_guard.pool = right_guard.pool = m_pool.get();
    left_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;
    right_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;

    cv::Mat left_buf, right_buf;
    if (left_guard.ptr) left_buf = cv::Mat(mh, mw, m_frame_type, left_guard.ptr);
    else left_buf.create(mh, mw, m_frame_type);
    if (right_guard.ptr) right_buf = cv::Mat(mh, mw, m_frame_type, right_guard.ptr);
    else right_buf.create(mh, mw, m_frame_type);

    frame(left_rect).copyTo(left_buf);
    frame(right_rect).copyTo(right_buf);

    // color 对外输出左目（约定）：深拷贝出池，基类会换入 m_color_image 缓存
    color = left_buf.clone();

    // 左右目成对入缓存（单一互斥锁：替换与读取都以对为单位，保证左右快照同帧），旧池块归还
    {
        std::lock_guard<std::mutex> lock(m_pair_mutex);
        void* old_left = m_pair.left_pool_ptr;
        void* old_right = m_pair.right_pool_ptr;
        m_pair.left = left_buf;
        m_pair.right = right_buf;
        m_pair.left_pool_ptr = left_guard.ptr;
        m_pair.right_pool_ptr = right_guard.ptr;
        left_guard.ptr = nullptr;   // 所有权转移给缓存
        right_guard.ptr = nullptr;
        if (old_left && m_pool) m_pool->release_buffer(old_left);
        if (old_right && m_pool) m_pool->release_buffer(old_right);
    }

    // 唤醒专用深度线程（has_work 合并：计算慢于采集时自动连续处理最新一帧）
    {
        std::lock_guard<std::mutex> lock(m_depth_wake_mutex);
        m_depth_has_work = true;
    }
    m_depth_wake_cv.notify_one();
    return true;
}

// ==================== 深度线程 ====================

void StereoCamera::depth_thread_func() {
    m_depth_thread_id = std::this_thread::get_id();  // 首行写入，供 GL 亲和校验
    while (true) {
        std::unique_lock<std::mutex> lock(m_depth_wake_mutex);
        m_depth_wake_cv.wait(lock, [this] { return m_depth_quit || m_depth_has_work; });
        const bool quit = m_depth_quit;
        const bool work = m_depth_has_work && !quit;
        m_depth_has_work = false;
        lock.unlock();
        if (quit) break;
        if (work) depth_compute_once();
    }
    // 退出前解除 GL 上下文当前绑定：上下文与线程亲和，须在本线程解绑后再由析构线程销毁
    if (m_gpu_context) {
        auto* gl_ctx = dynamic_cast<rhi::opengl::gl_context*>(m_gpu_context.get());
        if (gl_ctx) gl_ctx->done_current();
    }
}

// ==================== 深度计算 ====================

void StereoCamera::depth_compute_once() {
    if (!m_is_initialized || m_mono_size.width <= 0 || m_mono_size.height <= 0) return;

    // 每帧开始取参数快照（与 set_depth_params 互斥，本帧内参数一致）
    stereo_depth_params p;
    {
        std::lock_guard<std::mutex> lock(m_depth_params_mutex);
        p = m_depth_params;
    }

    // 深度中间缓冲（池优先，耗尽回退堆）
    pool_mat_guard left_guard, right_guard;
    left_guard.pool = right_guard.pool = m_pool.get();
    left_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;
    right_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;

    cv::Mat left_gray, right_gray;
    if (left_guard.ptr) left_gray = cv::Mat(m_mono_size.height, m_mono_size.width, CV_8UC1, left_guard.ptr);
    else left_gray.create(m_mono_size.height, m_mono_size.width, CV_8UC1);
    if (right_guard.ptr) right_gray = cv::Mat(m_mono_size.height, m_mono_size.width, CV_8UC1, right_guard.ptr);
    else right_gray.create(m_mono_size.height, m_mono_size.width, CV_8UC1);

    // 成对快照左右目并转灰度（单一锁内完成，保证左右来自同一帧）
    {
        std::lock_guard<std::mutex> lock(m_pair_mutex);
        if (m_pair.left.empty() || m_pair.right.empty() ||
            m_pair.left.size() != m_mono_size || m_pair.right.size() != m_mono_size) {
            return;
        }
        convert_to_gray(m_pair.left, left_gray);
        convert_to_gray(m_pair.right, right_gray);
    }

    cv::Mat disparity;
    bool ok = false;
    static bool gpu_fallback_logged = false;  // 回退告警只打一次，避免逐帧刷屏
    if (p.prefer_gpu) {
        ok = stereo_depth_gpu(p, left_gray, right_gray, disparity);
        if (!ok && !gpu_fallback_logged) {
            print(MES::_war, "<StereoCamera> GPU 深度计算不可用，回退 CPU SGBM");
            gpu_fallback_logged = true;
        }
    }
    if (!ok) {
        ok = stereo_depth_cpu(p, left_gray, right_gray, disparity);
    }

    if (ok && !disparity.empty()) {
        std::lock_guard<std::mutex> lock(m_depth_mutex);
        std::swap(m_depth_image, disparity);  // 交换避免拷贝
    }
}

bool StereoCamera::stereo_depth_cpu(const stereo_depth_params& p,
                                    const cv::Mat& left_gray, const cv::Mat& right_gray,
                                    cv::Mat& disparity) {
    if (left_gray.empty() || right_gray.empty() || left_gray.size() != right_gray.size()) {
        return false;
    }

    // 参数清洗：SGBM 要求 num_disparities > 0 且为 16 的倍数、block_size 为 >=3 的奇数、P2 > P1
    stereo_depth_params q = p;
    if (q.num_disparities <= 0) q.num_disparities = 96;
    q.num_disparities = ((q.num_disparities + 15) / 16) * 16;
    if (q.block_size < 3) q.block_size = 3;   // block=1 时块内无样本，SAD 恒 0
    if (q.block_size % 2 == 0) ++q.block_size;
    if (q.p2 <= q.p1) q.p2 = q.p1 + 1;

    cv::Ptr<cv::StereoSGBM> sgbm = cv::StereoSGBM::create(
        q.min_disparity, q.num_disparities, q.block_size,
        q.p1, q.p2,
        /*disp12MaxDiff=*/1, /*preFilterCap=*/63,
        q.uniqueness_ratio, q.speckle_window_size, q.speckle_range,
        cv::StereoSGBM::MODE_SGBM);

    cv::Mat disp16;
    sgbm->compute(left_gray, right_gray, disp16);
    if (disp16.empty()) return false;

    // 定点视差（实际值 = raw/16）转 CV_32FC1，与 GPU 路径输出格式一致
    disparity.create(left_gray.size(), CV_32FC1);
    disp16.convertTo(disparity, CV_32F, 1.0 / 16.0);
    return true;
}

bool StereoCamera::stereo_depth_gpu(const stereo_depth_params& p,
                                    const cv::Mat& left_gray, const cv::Mat& right_gray,
                                    cv::Mat& disparity) {
    if (left_gray.empty() || right_gray.empty() || left_gray.size() != right_gray.size()) {
        return false;
    }
    // 参数须满足着色器共享内存上限约束（越界直接走 CPU 回退）
    if (p.num_disparities <= 0 || p.num_disparities > 96) return false;
    if (p.block_size < 3 || p.block_size > 16) return false;

    if (!ensure_gpu_pipeline()) return false;
    const int w = left_gray.cols;
    const int h = left_gray.rows;

    static bool gpu_error_logged = false;  // GPU 路径错误只打一次，避免逐帧刷屏
    try {
        // RHI 纹理（GL 后端实现）：左/右灰度 r8 上传，输出 r32f
        const rhi::extents3d ext{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        auto left_tex = m_depth_dispatcher->create_texture(
            rhi::texture_type::texture_2d, rhi::texture_format::r8_unorm,
            ext, 1, 1, rhi::texture_usage::storage);
        auto right_tex = left_tex ? m_depth_dispatcher->create_texture(
            rhi::texture_type::texture_2d, rhi::texture_format::r8_unorm,
            ext, 1, 1, rhi::texture_usage::storage) : nullptr;
        auto disp_tex = (left_tex && right_tex) ? m_depth_dispatcher->create_texture(
            rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
            ext, 1, 1, rhi::texture_usage::storage) : nullptr;
        if (!left_tex || !right_tex || !disp_tex) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 创建 RHI 纹理失败，回退 CPU SGBM");
                gpu_error_logged = true;
            }
            return false;
        }
        left_tex->upload_data(left_gray.data);   // r8_unorm ← CV_8UC1 逐字节
        right_tex->upload_data(right_gray.data);

        // dispatch 前必须创建并绑定描述符集：3 个 storage image（对应着色器 binding 0/1/2）
        const std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, 0},
            {1, rhi::descriptor_type::storage_image, 1, 0},
            {2, rhi::descriptor_type::storage_image, 1, 0}
        };
        if (!m_depth_dispatcher->create_and_bind_descriptor_set(bindings)) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 创建描述符集失败，回退 CPU SGBM");
                gpu_error_logged = true;
            }
            return false;
        }
        m_depth_dispatcher->bind_storage_image(0, &left_tex);
        m_depth_dispatcher->bind_storage_image(1, &right_tex);
        m_depth_dispatcher->bind_storage_image(2, &disp_tex);

        // push_constant_1_N（GLSL 侧按 int 解读，位模式经 uint32 上传）：
        // [0]=width [1]=height [2]=block_size [3]=min_disparity [4]=max_disparity
        m_depth_dispatcher->set_push_constants({
            static_cast<uint32_t>(w),
            static_cast<uint32_t>(h),
            static_cast<uint32_t>(p.block_size),
            static_cast<uint32_t>(p.min_disparity),
            static_cast<uint32_t>(p.min_disparity + p.num_disparities)
        });

        auto result = m_depth_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                          static_cast<uint32_t>(h));
        if (!result.success) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 立体匹配 dispatch 失败: {}，回退 CPU SGBM", result.error_message);
                gpu_error_logged = true;
            }
            return false;
        }

        // 计算着色器写 image unit，CPU 读回前须保证写结果可见
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

        disparity.create(h, w, CV_32FC1);
        if (!disp_tex->readback_pixels(disparity.data, rhi::texture_format::r32_float,
                                       0, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h))) {
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        if (!gpu_error_logged) {
            print(MES::_err, "<StereoCamera> GPU 深度计算异常: {}，回退 CPU SGBM", e.what());
            gpu_error_logged = true;
        }
        return false;
    }
}

bool StereoCamera::ensure_gpu_pipeline() {
    // GL 上下文与创建线程亲和：管线只允许在专用深度线程上创建与使用
    if (std::this_thread::get_id() != m_depth_thread_id) return false;
    if (m_gpu_ready) return true;
    if (m_gpu_failed) return false;  // 已判定不可用，避免每帧重试

    if (!rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::opengl)) {
        print(MES::_war, "<StereoCamera> OpenGL 后端未注册，深度计算使用 CPU SGBM");
        m_gpu_failed = true;
        return false;
    }

    // 优先 opengl 后端：context → device → compute dispatcher → 立体匹配管线
    // （本函数仅在深度线程内被调用，context 在该线程创建并 makeContextCurrent）
    m_gpu_context = rhi::create_context(rhi::backend_type::opengl);
    if (!m_gpu_context) {
        print(MES::_war, "<StereoCamera> 创建 OpenGL 上下文失败，深度计算使用 CPU SGBM");
        m_gpu_failed = true;
        return false;
    }
    if (!m_gpu_context->initialize()) {
        print(MES::_war, "<StereoCamera> OpenGL 上下文初始化失败，深度计算使用 CPU SGBM");
        m_gpu_context.reset();
        m_gpu_failed = true;
        return false;
    }
    m_gpu_device = m_gpu_context->get_device();
    if (!m_gpu_device) {
        print(MES::_war, "<StereoCamera> 获取 OpenGL 设备失败，深度计算使用 CPU SGBM");
        m_gpu_context.reset();
        m_gpu_failed = true;
        return false;
    }

    m_depth_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_depth_dispatcher->initialize(m_gpu_device)) {
        print(MES::_war, "<StereoCamera> 初始化计算调度器失败，深度计算使用 CPU SGBM");
        m_depth_dispatcher.reset();
        m_gpu_device.reset();
        m_gpu_context.reset();
        m_gpu_failed = true;
        return false;
    }

    rhi::compute_shader_config config;
    config.shader_source = CV::gpu::shaders::k_stereo_depth_glsl;
    config.local_size_x = 16;
    config.local_size_y = 16;
    config.name = "stereo_depth";
    if (!m_depth_dispatcher->set_shader(config)) {
        print(MES::_war, "<StereoCamera> 编译立体匹配着色器失败，深度计算使用 CPU SGBM");
        m_depth_dispatcher.reset();
        m_gpu_device.reset();
        m_gpu_context.reset();
        m_gpu_failed = true;
        return false;
    }

    m_gpu_ready = true;
    print(MES::_inf, "<StereoCamera> RHI OpenGL 深度计算管线就绪");
    return true;
}

// ==================== 停止与资源释放 ====================

void StereoCamera::shutdown_depth_compute() {
    // stop() 返回后采集循环已退出、不再有新投递；单次深度计算有界必然结束，
    // 故置退出标志后无限等待 join（无超时路径），防止析构后线程访问悬空 this（UAF）
    {
        std::lock_guard<std::mutex> lock(m_depth_wake_mutex);
        m_depth_quit = true;
    }
    m_depth_wake_cv.notify_all();
    if (m_depth_thread.joinable()) {
        m_depth_thread.join();
    }
}

void StereoCamera::shutdown_gpu_pipeline() {
    m_gpu_ready = false;
    m_depth_dispatcher.reset();
    m_gpu_device.reset();
    m_gpu_context.reset();  // 上下文析构时自行释放 GL 资源（深度线程退出前已解除当前绑定）
}

} // namespace CV
