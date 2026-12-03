// stereo_camera.h
// 双目相机实现：读取宽×2 或高×2 拼接帧，拆分左右目并计算视差深度图
//
// - 拼接模式：单个 VideoCapture 打开双目 USB 设备，请求 2 倍单目分辨率，
//   按读回的实际宽高比自动判定（或强制校验）left_right / top_bottom 布局
// - 深度计算：采集循环每帧把左右目成对存入缓存并唤醒专用深度线程；
//   优先 RHI OpenGL 计算着色器路径（stereo_depth_shader），失败回退 CPU StereoSGBM。
//   GL 上下文与创建线程亲和，故管线在专用深度线程上创建/使用/销毁（线程独占）
// - 内存池：左右拆分与深度计算的中间缓冲来自 runtime::memory BufferPool，
//   对外交付的 cv::Mat 一律深拷贝出池
#pragma once
#include "camera_base.h"
#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include "runtime/memory/buffer_pool.hpp"

// RHI 类型前向声明（成员为 unique_ptr，完整类型仅在本模块 cpp 中可见）
namespace rhi {
class context;
class device;
class compute_shader_dispatcher;
class texture;
}

namespace CV {

/**
 * @class StereoCamera
 * @brief 双目相机实现，基于 OpenCV VideoCapture 的拼接帧 + SAD 立体匹配
 *
 * 继承 CameraBase，采集循环内把拼接帧拆分为左右目（color 输出左目），
 * 深度视差图由专用深度线程写入 m_depth_image 缓存，经 get_depth_image 获取。
 */
class StereoCamera : public CameraBase {
public:
    /**
     * @brief 双目画面布局
     */
    enum class stereo_layout {
        automatic,   ///< 自动探测：先试宽×2，失败再试高×2
        top_bottom,  ///< 上下拼接（设备请求 高×2）
        left_right,  ///< 左右拼接（设备请求 宽×2）
        dual_device  ///< 双独立设备（预留，暂未实现）
    };

    /**
     * @brief 深度计算参数（CPU StereoSGBM 与 GPU 路径共用）
     */
    struct stereo_depth_params {
        int min_disparity = 0;          ///< 最小视差（可为负）
        int num_disparities = 96;       ///< 视差数（CPU 路径要求 >0 且为 16 的倍数；GPU 路径为 max = min + num）
        int block_size = 9;             ///< 匹配块边长（奇数且 >=3，1 时 SAD 恒 0；非法值在 set_depth_params 中钳正并告警）
        int p1 = 200;                   ///< SGBM 平滑惩罚项 1（控制视差近邻跳变小惩罚）
        int p2 = 800;                   ///< SGBM 平滑惩罚项 2（控制视差大跳变惩罚，须 > p1）
        int uniqueness_ratio = 5;       ///< 最优与次优代价唯一性比率（%，GPU 路径作用于视差轴平滑后的代价曲线）
                                        ///< 真机 A/B：raw SAD 曲线经平滑后噪声下降，5% 已足够剔除歧义；
                                        ///< 10% 在杂乱场景过度剔除有效视差（原默认 10 偏严）
        int speckle_window_size = 100;  ///< 散斑过滤窗口（≤0 关闭）
        int speckle_range = 32;         ///< 散斑过滤视差连通范围（≤0 关闭）
        bool prefer_gpu = true;         ///< 优先 RHI OpenGL 计算着色器路径，失败自动回退 CPU
        bool lr_check = true;           ///< 左右一致性检验开关（仅 GPU 路径消费；关闭后跳过反向匹配与 combine 段，输出正向视差）
                                        ///< 诊断/调优旋钮：真机过度剔除时逐层定位（唯一性/一致性/散斑三层），bool 无需校验钳正
    };

    /**
     * @brief 双目标定（单目内参 + 基线），决定深度输出是视差还是公制米
     *
     * 命名沿用本模块既有蛇形类型（stereo_depth_params / stereo_layout），
     * 按 STANDARDS §1.4 存量容忍与同模块一致性优先，不改成大驼峰；
     * 内部字段类型 CameraIntrinsics 是 T1 新建的公共类型，按规范用大驼峰。
     *
     * 单位口径：baseline_m 为米，fx/fy 为像素，换算公式 Z(m) = fx * baseline_m / d
     * （d 为视差，像素）。标定有效时 get_depth_image 返米（无效像素 0.0f），
     * 无效时返视差（无效像素保留 -1000.0f 哨兵），由 depth_unit() 判定。
     */
    struct stereo_calibration {
        CameraIntrinsics intrinsics;  ///< 单目内参
        float baseline_m = 0.0f;      ///< 双目基线（米）

        /// 有效标定判定：内参有效且基线为正
        bool valid() const {
            return intrinsics.valid() && baseline_m > 0.0f;
        }
    };

    StereoCamera();
    ~StereoCamera() override;  ///< stop() + join 深度线程 + 释放 RHI 资源（实现在 cpp）

    /**
     * @brief 拼接模式初始化
     * @param device_id 设备ID
     * @param layout 布局：automatic 自动探测，显式布局则强制按指定方向校验
     * @param mono_size 单目分辨率（设备按其 2 倍请求，读回实际值后自适应）
     * @param fps 帧率，默认30
     * @param show 是否显示预览窗口，默认false
     * @return 初始化是否成功
     */
    bool init(int device_id, stereo_layout layout, cv::Size mono_size,
              int fps = 30, bool show = false);

    /**
     * @brief 基类纯虚 init 适配重载（使本类可实例化）
     *
     * CameraBase::init(int, int, bool) 为纯虚，本类原 init 重载签名不同未覆写它，
     * 导致 StereoCamera 为抽象类无法实例化。此重载以默认参数转发完整 init：
     * automatic 自动布局探测 + 默认单目分辨率 640×480；
     * 需要显式指定布局/单目分辨率时请使用上方完整重载。
     */
    bool init(int device_id, int fps = 30, bool show = false) override {
        return init(device_id, stereo_layout::automatic, cv::Size(640, 480), fps, show);
    }

    /**
     * @brief 双设备初始化（仅预留，暂未实现）
     */
    bool init_dual(int left_device_id, int right_device_id, int fps = 30, bool show = false);

    /**
     * @brief 获取左目图像（mutex + 缓存读取，深拷贝出池）
     */
    bool get_left_image(cv::Mat& output);

    /**
     * @brief 获取右目图像（mutex + 缓存读取，深拷贝出池）
     */
    bool get_right_image(cv::Mat& output);

    /**
     * @brief 获取深度图（标定有效时 CV_32FC1 公制米，无效像素 0.0f；
     *        标定无效时 CV_32FC1 视差，无效像素 -1000.0f 哨兵）
     *
     * 本函数只 clone 缓存，不做单位换算：换算已在深度线程的 depth_compute_once
     * 写缓存之前完成，故返回值的单位恒等于 depth_unit() 的返回值，不存在
     * 声明米而缓存仍是视差的中间窗口期。
     */
    bool get_depth_image(cv::Mat& output) override;

    /** @brief 当前布局 */
    stereo_layout layout() const { return m_layout; }

    /** @brief 深度计算参数快照（拷贝返回，与 set_depth_params / 深度线程互斥） */
    stereo_depth_params depth_params() const {
        std::lock_guard<std::mutex> lock(m_depth_params_mutex);
        return m_depth_params;
    }

    /** @brief 设置深度计算参数（互斥；block_size 非法（<3 或偶数）时钳正并告警，运行中修改下一次计算生效） */
    void set_depth_params(const stereo_depth_params& params) {
        std::lock_guard<std::mutex> lock(m_depth_params_mutex);
        m_depth_params = params;
        if (m_depth_params.block_size < 3) {
            print(MES::_war, "<StereoCamera> block_size={} 非法（须 >=3 且奇数，1 时 SAD 恒 0），已钳到 3", m_depth_params.block_size);
            m_depth_params.block_size = 3;
        } else if (m_depth_params.block_size % 2 == 0) {
            ++m_depth_params.block_size;
            print(MES::_war, "<StereoCamera> block_size 须为奇数，已调整为 {}", m_depth_params.block_size);
        }
    }

    /**
     * @brief 设置双目标定（互斥；下一次深度计算生效）
     *
     * 传全 0（内参全零或 baseline_m <= 0）即退回视差模式，深度缓存恢复
     * 原始视差与 -1000.0f 哨兵。只影响换算，不改视差计算管线本身。
     * 与 set_depth_params 用独立互斥锁：标定与视差参数的生命周期无关，
     * 共用一把锁会让用户的标定查询被每帧参数快照阻塞。
     */
    void set_calibration(const stereo_calibration& calib);

    /** @brief 标定快照（拷贝返回，与 set_calibration / 深度线程互斥） */
    stereo_calibration calibration() const;

    /**
     * @brief 当前深度图单位（与 get_depth_image 的像素值单位严格一致）
     *
     * 标定有效返 DepthUnit::meters，标定无效返 DepthUnit::disparity。
     * 消费方须先查本函数再解释像素值：米制按 z > 0 过滤，视差按 > -999 过滤。
     *
     * 基类 CameraBase 没有 depth_unit()（只有 DepthUnit 枚举类型），故本函数
     * 不是覆写、不加 override 与 virtual：双目是唯一需要按标定切换单位的相机，
     * 在基类放虚函数会把 RealSenseCamera 也拖进"可变单位"的语义里。
     */
    DepthUnit depth_unit() const;

private:
    /**
     * @brief 采集一帧：读拼接帧 → 拆分左右目 → color 输出左目（深拷贝），
     *        不触碰 depth（视差由专用深度线程异步计算）→ 唤醒深度线程
     */
    bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override;

    /** @brief 深度计算线程主函数：等待唤醒 → 单次深度计算；GL 上下文在本线程创建/使用/销毁 */
    void depth_thread_func();

    /** @brief 单次深度计算（仅在专用深度线程执行）：成对快照左右目 → GPU 优先 / CPU 回退 → 写 m_depth_image */
    void depth_compute_once();

    /** @brief 停止深度线程：置退出标志并无限等待 join（stop() 后无新投递，单次计算有界必然结束，防 UAF） */
    void shutdown_depth_compute();

    /** @brief CPU 路径：cv::StereoSGBM，输出 CV_32FC1 视差 */
    bool stereo_depth_cpu(const stereo_depth_params& p, const cv::Mat& left_gray,
                          const cv::Mat& right_gray, cv::Mat& disparity);

    /** @brief RHI 路径：OpenGL 计算着色器（DX12 后续实现），输出 CV_32FC1 视差，失败返回 false 由上层回退 CPU */
    bool stereo_depth_gpu(const stereo_depth_params& p, const cv::Mat& left_gray,
                          const cv::Mat& right_gray, cv::Mat& disparity);

    /** @brief 懒初始化 RHI OpenGL 管线（context + compute dispatcher），失败置永久失败标记；仅深度线程可调（GL 线程亲和） */
    bool ensure_gpu_pipeline();

    /**
     * @brief 确保 7 张常驻深度纹理存在且尺寸匹配（尺寸不变时零重建开销）
     *
     * 原实现每帧 create_texture 5 次、帧末随 unique_ptr 析构销毁——每帧一次
     * 建/销纹理的 GL 对象开销纯属浪费。改为常驻复用：仅当任一张为 null 或
     * 缓存尺寸 m_gpu_tex_w/h 与请求不符时才整批重建（含 EMA ping-pong 两张，
     * 重建后历史置无效哨兵，EMA 分支自然按"无历史"起步）。仅深度线程可调。
     * @return 是否可用（false = 创建失败，上层回退 CPU）
     */
    bool ensure_depth_textures(int w, int h);

    /** @brief 释放 RHI 资源（dispatcher / device / context） */
    void shutdown_gpu_pipeline();

private:
    int m_device_id = 0;                    ///< 设备ID
    stereo_layout m_layout = stereo_layout::automatic; ///< 布局（automatic 已解析为实际方向）
    stereo_layout m_resolved_layout = stereo_layout::left_right; ///< 实际判定出的拼接方向
    bool m_layout_resolved = false;         ///< 是否已完成布局判定
    bool m_is_dual = false;                 ///< 是否双设备模式（预留）
    cv::Size m_mono_size;                   ///< 单目分辨率（以读回实际值为准）
    int m_frame_type = CV_8UC3;             ///< 拼接帧类型（初始化时探测，内存池按此分块）
    stereo_depth_params m_depth_params;     ///< 深度计算参数（m_depth_params_mutex 保护）
    mutable std::mutex m_depth_params_mutex; ///< m_depth_params 互斥锁（深度线程每帧取快照）

    // 双目标定：默认值为目标设备 HBVCAM-W2280U3-2 V22 的规格推算名义值——
    // fx = fy = EFL 3.0mm / 像素尺寸 3μm = 1000px，cx/cy 取 1280x720 的中心，
    // baseline_m = 用户实测两相机中心间距 60mm。换算 Z(m) = 1000 * 0.06 / d = 60 / d。
    // 注意：这是规格推算值，不是实测标定结果；镜头畸变、装配误差与真实基线都会
    // 带来系统偏差，生产使用前必须实测标定后经 set_calibration 覆盖。
    // 单独一把锁：标定查询不应被每帧的参数快照（m_depth_params_mutex）阻塞。
    stereo_calibration m_calibration{
        CameraIntrinsics{1000.0f, 1000.0f, 640.0f, 360.0f, 1280, 720},
        0.06f
    };                                      ///< 双目标定（m_calibration_mutex 保护）
    mutable std::mutex m_calibration_mutex; ///< m_calibration 互斥锁（深度线程每帧取快照）

    std::unique_ptr<cv::VideoCapture> m_cap;        ///< 拼接模式视频捕获
    std::unique_ptr<cv::VideoCapture> m_cap_right;  ///< 双设备模式右目捕获（预留）

    // 左右目成对缓存（同一拼接帧拆分，单锁成对替换保证左右快照同帧；对外深拷贝）
    struct stereo_pair {
        cv::Mat left;                   ///< 左目缓存
        cv::Mat right;                  ///< 右目缓存（与 left 同帧）
        void* left_pool_ptr = nullptr;  ///< left 关联的池块（nullptr = 非池内存）
        void* right_pool_ptr = nullptr; ///< right 关联的池块
    };
    stereo_pair m_pair;                 ///< 左右目缓存（m_pair_mutex 保护）
    mutable std::mutex m_pair_mutex;    ///< 左右目成对缓存互斥锁

    // 专用深度计算线程：GL 上下文与线程亲和，所有 GL 调用独占本线程；
    // 采集线程经条件变量唤醒（has_work 合并，计算慢于采集时自动连续处理最新帧）
    std::thread m_depth_thread;             ///< 深度线程（init 成功后启动，析构 join）
    std::thread::id m_depth_thread_id;      ///< 深度线程 id（线程入口首行写入，供 GL 亲和校验）
    std::mutex m_depth_wake_mutex;          ///< 唤醒条件变量互斥锁
    std::condition_variable m_depth_wake_cv; ///< 唤醒条件变量
    bool m_depth_has_work = false;          ///< 待计算标记（m_depth_wake_mutex 保护）
    bool m_depth_quit = false;              ///< 退出标记（析构置位，m_depth_wake_mutex 保护）

    // runtime 内存池（块大小 = 单目图字节数，init 时创建）
    runtime::memory::MemoryToken m_mem_token;
    std::unique_ptr<runtime::memory::BufferPool> m_pool;

    // RHI 资源（懒初始化，仅在专用深度线程上创建/使用；DX12 后续实现）
    bool m_gpu_ready = false;               ///< 管线是否就绪
    bool m_gpu_failed = false;              ///< 是否已判定不可用（避免每帧重试）
    std::unique_ptr<rhi::context> m_gpu_context;
    std::shared_ptr<rhi::device> m_gpu_device;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_depth_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_combine_dispatcher;  ///< combine 调度器（R2.2 左右一致性检验 pass；一个 dispatcher 只绑一个着色器，同一 device 的第二实例）

    // ---- 以下 GPU 资源均为深度线程独占（GL 上下文线程亲和），采集线程不可触碰 ----
    std::unique_ptr<rhi::compute_shader_dispatcher> m_ema_dispatcher;  ///< EMA 时域平滑调度器（第三段独立着色器，一个 dispatcher 只绑一个着色器）

    // 7 张常驻深度纹理：尺寸不变时逐帧复用，消除原"每帧建/销 5 张纹理"的
    // GL 对象开销；左右灰度每帧 upload（数据逐帧变），视差图由 shader 全覆盖写
    std::unique_ptr<rhi::texture> m_left_tex;        ///< 左目灰度（r8，每帧 upload）
    std::unique_ptr<rhi::texture> m_right_tex;       ///< 右目灰度（r8，每帧 upload）
    std::unique_ptr<rhi::texture> m_fwd_disp_tex;    ///< 正向视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_rwd_disp_tex;    ///< 反向视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_final_disp_tex;  ///< 一致性合成视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_ema_tex_a;       ///< EMA 历史 ping-pong A（r32f，重建后置无效哨兵）
    std::unique_ptr<rhi::texture> m_ema_tex_b;       ///< EMA 历史 ping-pong B（r32f，双纹理轮换使"上一帧输出"可作本帧输入读）

    uint32_t m_gpu_tex_w = 0;  ///< 常驻纹理缓存宽（与请求不符才重建）
    uint32_t m_gpu_tex_h = 0;  ///< 常驻纹理缓存高
    bool m_ema_flip = false;   ///< ping-pong 历史侧选择：true 时 hist=B/out=A，readback 成功后翻转
};

} // namespace CV
