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

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

#include "camera_base.h"
#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include "runtime/memory/buffer_pool.hpp"
#include <opencv2/core.hpp>      ///< T-C1：stereo_calibration 新增字段用 cv::Matx / cv::Vec / cv::Mat

// RHI 类型前向声明（成员为 unique_ptr，完整类型仅在本模块 cpp 中可见）
namespace rhi {
class context;
class device;
class compute_shader_dispatcher;
class texture;
}

namespace CV {

// Census 路径唯一性阈值的库默认值（用户裁定：SAD 5 / Census 20 分开给）。
// T5 修复：它同时是「未显式设置 census_uniqueness_ratio」时兼容映射的回退基准，
// 使 SAD 侧显式关检验（uniqueness_ratio == 0）能迁移到 Census 侧。
constexpr int k_default_census_uniqueness_ratio = 20;

// T5 C2 实跑用例的受控友元：只为钉死 census_enabled=false 与原 SAD 路径
// 逐像素一致，允许测试直接驱动私有 GPU 管线（不引入新的公有 API）。
struct stereo_c2_test_access;

/**
 * @class StereoCamera
 * @brief 双目相机实现，基于 OpenCV VideoCapture 的拼接帧 + SAD 立体匹配
 *
 * 继承 CameraBase，采集循环内把拼接帧拆分为左右目（color 输出左目），
 * 深度视差图由专用深度线程写入 m_depth_image 缓存，经 get_depth_image 获取。
 */
class DSWY_API StereoCamera : public CameraBase {
    friend struct stereo_c2_test_access;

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
        bool census_enabled = true;     ///< Census+Hamming 主匹配开关（仅 GPU 路径消费）：true 走 k_stereo_depth_census_glsl
                                        ///< （先做左右两次 census 预计算），false 走原 SAD 路径 k_stereo_depth_glsl，行为与旧版逐像素一致
        int census_uniqueness_ratio = k_default_census_uniqueness_ratio; ///< Census 路径专用唯一性阈值（着色器按绝对余量 x 10 解读，单位 Hamming 位）；
                                        ///< 默认 20 对应 min_cost_margin = 2 位，与 SAD 路径的百分比默认 5 分开给。
                                         ///< T5 修复：当用户未显式设置本字段、却显式把 uniqueness_ratio 置 0
                                         ///< （关唯一性检验）时，Census 路径会把本字段一并映射为 0，
                                         ///< 使 Census 路径真正关闭剔除；显式设置本字段则以本字段为准。
                                         ///< 负数仍按 0 解读（关闭检验）。生效值见
                                         ///< StereoCamera::census_effective_uniqueness。
        bool census_uniqueness_explicit = false;
                                         ///< 哨兵：本字段是否由用户显式设置。由 set_depth_params 自动推断：
                                         ///< 入参 census_uniqueness_ratio 不等于库默认值（k_default_census_uniqueness_ratio）
                                         ///< 时置 true（非默认值即视为显式设置）；等于默认值时保持调用方给的值。
                                         ///< 要把阈值钉在 20 而不参与兼容映射，须同时置本字段为 true
                                         ///< （「显式设 20 钉住 20」的逃生通道）。默认构造与
                                         ///< depth_params 快照在未显式设置时均为 false。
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

        // 以下字段为 T-C1 标定数据结构扩展，服务后续 T-C2 的极线校正通路。
        // 沿用本结构既有蛇形 public 字段风格（与 intrinsics / baseline_m 一致），
        // 不加成员尾下划线：本结构是 POD 标定快照，字段直接参与逐字段比较与
        // 聚合初始化，保持与 CameraIntrinsics 的同构风格，不引入成员访问器。

        // 畸变系数：顺序与 OpenCV calibrateCamera / stereoCalibrate 的输出一致，
        // 即 k1, k2, p1, p2, k3。k1/k2/k3 为径向畸变（无量纲），p1/p2 为切向
        // 畸变（无量纲）。左右目畸变系数真机可能不同，故分别保存；两组默认
        // 全零表示无畸变。若真机标定只给出一组共享畸变，调用方把同一组值
        // 拷贝到 left_distortion 与 right_distortion 即可。
        cv::Vec<float, 5> left_distortion{0.0f, 0.0f, 0.0f, 0.0f, 0.0f};  ///< 左目畸变 [k1,k2,p1,p2,k3]
        cv::Vec<float, 5> right_distortion{0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; ///< 右目畸变 [k1,k2,p1,p2,k3]

        // 右目相对左目的外参：R 为 3x3 旋转矩阵（行优先，无量纲），
        // T 为 3x1 平移向量（单位：米，与 baseline_m 同口径）。默认值对应
        // 「右目仅在 x 正向平移 baseline_m」的理想双目：R=I、T=(baseline_m,0,0)。
        // T 的默认成员初始化引用同结构内先声明的 baseline_m，故聚合初始化
        // 传入自定义基线时 T.x 会同步取该基线值；默认构造（baseline_m=0）时
        // T=(0,0,0)。R 用 cv::Matx33f、T 用 cv::Vec3f 直接贴合 cv::stereoRectify 入参类型。
        cv::Matx33f R{cv::Matx33f::eye()};          ///< 右目相对左目旋转（3x3，默认单位阵）
        cv::Vec3f T{baseline_m, 0.0f, 0.0f};        ///< 右目相对左目平移（米，默认 x=baseline_m）

        // 极线校正输出（cv::stereoRectify 的 R1/R2/P1/P2/Q）：
        // R1/R2 为左右目 3x3 旋转矩阵；P1/P2 为左右目 3x4 投影矩阵；
        // Q 为 4x4 重投影矩阵（仅保存，本专项不做 Q 重投影换算）。
        // R1/R2 默认单位阵，P1/P2/Q 默认全 0：尚未由 stereoRectify 填充。
        // 注意 Q 的单位为米制，与 baseline_m / T 口径一致。
        cv::Matx33f R1{cv::Matx33f::eye()};         ///< 左目校正旋转（3x3，默认单位阵）
        cv::Matx33f R2{cv::Matx33f::eye()};         ///< 右目校正旋转（3x3，默认单位阵）
        cv::Matx<float, 3, 4> P1{};                 ///< 左目校正投影（3x4，默认全 0）
        cv::Matx<float, 3, 4> P2{};                 ///< 右目校正投影（3x4，默认全 0）
        cv::Matx44f Q{};                            ///< 重投影矩阵（4x4，米制，默认全 0）

        // rectified 为校正输出是否就绪的显式标记，由 T-C2 在 stereorectify 成功
        // 并填好 R1/R2/P1/P2/Q 后置 true；默认 false 表示非 rectify 状态。
        // 用显式标记而非对 Q 做数值启发式判定，避免真实标定恰好产生某个为 0 的
        // Q 元素时误判，且语义与「是否算过校正」一一对应。
        bool rectified = false;                     ///< 是否已由 stereoRectify 填充校正输出（默认 false）

        /// 有效极线校正判定：标定有效且校正输出已就绪
        bool valid_rectify() const {
            return valid() && rectified;
        }

        /// 有效标定判定：内参有效且基线为正
        /// 语义保持原样：不检查畸变、外参与 rectify 输出，故默认标定与缺参行为逐像素不变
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

    /**
     * @brief 设置深度计算参数（互斥；运行中修改下一次计算生效）
     *
     * 两处就地纠正，均在锁内完成：
     * - block_size 非法（<3 或偶数）时钳正并告警（1 时 SAD 恒 0）；
     * - 哨兵 census_uniqueness_explicit 自动推断：入参 census_uniqueness_ratio
     *   不等于库默认值 20 时视为用户显式设置，置 true；等于默认值时保留调用方
     *   传入的 explicit 值（默认 false = 未显式，参与兼容映射）。
     *
     * 推断口径的理由：C++ 结构体成员无法区分「用户显式写了 20」与「没写、取默认
     * 20」，故只能以「是否等于库默认值」近似；真正要把阈值钉在 20 且不参与映射
     * 的调用方，须显式把 explicit 置 true（逃生通道，已在开发手册登记）。
     */
    void set_depth_params(const stereo_depth_params& params);

    /**
     * @brief Census 路径实际生效的唯一性阈值（兼容映射的唯一权威实现）
     *
     * 纯函数：只读入参、不改任何状态，depth_params() 快照往返不会把隐式映射
     * 固化成显式值。规则按优先级从上到下命中即止：
     * 1. census_uniqueness_explicit 为 true：用户显式钉住，原样返回（负数钳 0）；
     * 2. census_uniqueness_ratio 不等于库默认 20：视为显式设置，原样返回（负数钳 0）；
     * 3. 等于 20 且未显式，同时 uniqueness_ratio == 0（SAD 侧显式关检验，
     *    0 不等于 SAD 默认 5，是可靠信号）：返回 0，使 Census 侧同样关闭剔除；
     * 4. 其余：返回库默认 20（margin = 2 位）。
     *
     * 公开为 static 成员而非匿名命名空间函数，是为了让单元测试能直接钉住这四条
     * 规则（匿名命名空间不可达，探针内联重写等价表达式不构成库侧验证）。
     */
    static int census_effective_uniqueness(const stereo_depth_params& params);

    /**
     * @brief 由标定生成极线校正 map（纯计算，不改相机状态；供 set_calibration 与单测共用）
     *
     * 库侧唯一实现，公开为 static 成员与 census_effective_uniqueness 同款理由：
     * 单元测试可直接钉住退化恒等、畸变/外参非恒等与尺寸不匹配三种口径，
     * 不需要构造 StereoCamera、开相机或建 GL 上下文。
     *
     * 流程：尺寸一致性检查（intrinsics.width/height 必须等于 image_size，
     * 不一致直接返回 false，不改 out）→ 由 fx/fy/cx/cy 构 K1=K2 →
     * cv::stereoRectify（D1/D2 取左右畸变，R/T 取外参）→
     * cv::initUndistortRectifyMap（用 R1/R2 与新投影 P1/P2，保证像素坐标
     * 不偏移；新 P1 恒为 [fx 0 cx 0]，与未校正原生坐标同构）。
     *
     * 默认退化（R=I、零畸变、同内参、T=(B,0,0)）时 stereoRectify 产出
     * R1=R2=I、P1=[fx 0 cx 0]、P2 含 fx*B 平移列（符号随 OpenCV 版本约定），
     * initUndistortRectifyMap 得到逐像素恒等 map（map 只用 3x3 投影部分），
     * 默认灰度图 remap 后与未校正逐像素一致（像素值逐像素相等）。
     *
     * @param calib 标定快照（只读，不被本函数修改）
     * @param image_size 期望的灰度图尺寸（与 m_mono_size 一致才应用）
     * @param left_map_x 输出左目 x 重映射图（CV_32FC1，尺寸 image_size）
     * @param left_map_y 输出左目 y 重映射图（CV_32FC1，尺寸 image_size）
     * @param right_map_x 输出右目 x 重映射图（CV_32FC1，尺寸 image_size）
     * @param right_map_y 输出右目 y 重映射图（CV_32FC1，尺寸 image_size）
     * @param out 非空时填入 R1/R2/P1/P2/Q 并置 rectified=true；失败时保持原样
     * @return 尺寸匹配且 OpenCV 校正/map 计算成功返回 true，否则 false
     */
    static bool build_rectify_maps(const stereo_calibration& calib, cv::Size image_size,
                                   cv::Mat& left_map_x, cv::Mat& left_map_y,
                                   cv::Mat& right_map_x, cv::Mat& right_map_y,
                                   stereo_calibration* out);

    /**
     * @brief 单目退化重载：只产出左目 map，右目 map 丢弃（单测钉恒等/非恒等用）
     *
     * 内部委托上面的七参数实现，逻辑同源；保留五参数签名与方案 §9.3 示例一致，
     * 便于测试直接写 build_rectify_maps(calib, size, map_x, map_y, &out)。
     */
    static bool build_rectify_maps(const stereo_calibration& calib, cv::Size image_size,
                                   cv::Mat& map_x, cv::Mat& map_y,
                                   stereo_calibration* out) {
        cv::Mat ignored_right_x, ignored_right_y;
        return build_rectify_maps(calib, image_size, map_x, map_y,
                                  ignored_right_x, ignored_right_y, out);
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

    /** @brief 懒初始化 RHI OpenGL 管线（context + compute dispatcher），失败置永久失败标记；仅深度线程可调（GL 线程亲和）
     *
     * census_enabled 决定主匹配着色器编译为 Census+Hamming 版还是原 SAD 版；
     * 运行期切换开关时本函数会就地重编译主着色器（同一 dispatcher 调 set_shader）。
     */
    bool ensure_gpu_pipeline(bool census_enabled);

    /**
     * @brief 确保 9 张常驻深度纹理存在且尺寸匹配（尺寸不变时零重建开销）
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

    /** @brief 异常/失败路径下的安全释放：吞掉二次异常，保证不再向外抛；供 ensure_gpu_pipeline 各失败分支调用 */
    void shutdown_gpu_pipeline_safe();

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
    // T-C2 极线校正 map 缓存：与 m_calibration 同一把锁、同一次临界区内更新，
    // 保证深度线程取到的标定快照与 map 永远同属一次 set_calibration。
    // cv::Mat 为引用计数浅拷贝，深度线程持快照期间 set_calibration 置换缓存
    // 不会释放仍在使用的像素数据。默认空 map 表示未校正，depth_compute_once
    // 依 calib.valid_rectify() 判据决定是否 remap（默认完全跳过）。
    cv::Mat m_rectify_left_map_x;           ///< 左目极线校正 x map（m_calibration_mutex 保护）
    cv::Mat m_rectify_left_map_y;           ///< 左目极线校正 y map（m_calibration_mutex 保护）
    cv::Mat m_rectify_right_map_x;          ///< 右目极线校正 x map（m_calibration_mutex 保护）
    cv::Mat m_rectify_right_map_y;          ///< 右目极线校正 y map（m_calibration_mutex 保护）
    mutable std::mutex m_calibration_mutex; ///< m_calibration 与 rectify map 互斥锁（深度线程每帧取快照）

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
    bool m_gpu_census_shader_active = false; ///< 当前主匹配着色器是否为 Census 版（运行期切换开关时触发重编译）
    bool m_gpu_lds_census_blocked = false;  ///< LDS 低于 Census 5×5 聚合实测需求 23680 B，Census 路径须 CPU 回退（SSBO 降级着色器 T8 前提供）
    bool m_gpu_census_shader_blocked = false; ///< Census 主着色器编译/链接失败后永久降级到 SAD 的标记（如 AMD 610M 实测），避免每帧重试失败着色器
    std::unique_ptr<rhi::context> m_gpu_context;
    std::shared_ptr<rhi::device> m_gpu_device;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_depth_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_combine_dispatcher;  ///< combine 调度器（R2.2 左右一致性检验 pass；一个 dispatcher 只绑一个着色器，同一 device 的第二实例）

    // ---- 以下 GPU 资源均为深度线程独占（GL 上下文线程亲和），采集线程不可触碰 ----
    std::unique_ptr<rhi::compute_shader_dispatcher> m_ema_dispatcher;  ///< EMA 时域平滑调度器（第三段独立着色器，一个 dispatcher 只绑一个着色器）
    std::unique_ptr<rhi::compute_shader_dispatcher> m_census_dispatcher;  ///< Census 预计算调度器（census_enabled=true 时启用，左右目各 dispatch 一次）

    // 9 张常驻深度纹理：尺寸不变时逐帧复用，消除原"每帧建/销 5 张纹理"的
    // GL 对象开销；左右灰度每帧 upload（数据逐帧变），视差图由 shader 全覆盖写
    std::unique_ptr<rhi::texture> m_left_tex;        ///< 左目灰度（r8，每帧 upload）
    std::unique_ptr<rhi::texture> m_right_tex;       ///< 右目灰度（r8，每帧 upload）
    std::unique_ptr<rhi::texture> m_left_census_tex;  ///< 左目 48 位描述子（rg32ui，census dispatch 写）
    std::unique_ptr<rhi::texture> m_right_census_tex; ///< 右目 48 位描述子（rg32ui，census dispatch 写；主匹配 binding=2 读）
    std::unique_ptr<rhi::texture> m_fwd_disp_tex;    ///< 正向视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_rwd_disp_tex;    ///< 反向视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_final_disp_tex;  ///< 一致性合成视差（r32f，shader 写）
    std::unique_ptr<rhi::texture> m_ema_tex_a;       ///< EMA 历史 ping-pong A（r32f，重建后置无效哨兵）
    std::unique_ptr<rhi::texture> m_ema_tex_b;       ///< EMA 历史 ping-pong B（r32f，双纹理轮换使"上一帧输出"可作本帧输入读）

    uint32_t m_gpu_tex_w = 0;  ///< 常驻纹理缓存宽（与请求不符才重建）
    uint32_t m_gpu_tex_h = 0;  ///< 常驻纹理缓存高
    bool m_ema_flip = false;   ///< ping-pong 历史侧选择：true 时 hist=B/out=A，readback 成功后翻转

    // ---- 深度单帧耗时打点（仅深度线程读写，无跨线程访问，故不加锁）----
    // depth_compute_once 用 steady_clock 打点（帧开始/匹配前/匹配后/滤波后），
    // 按 30 帧一个窗口累积后打一条 [depth-timing]，给出该窗口的均值。采集 fps 不能
    // 反推深度耗时（深度线程与采集解耦，m_depth_has_work 布尔合并），故必须内部打点。
    // T5：census 与 match 分段计时由 stereo_depth_gpu 内部回填，只统计实际走到的段：
    // census_enabled=false 时 census 段恒 0，match 段即原 SAD 路径整段耗时。
    int m_depth_frame_seq = 0;              ///< 深度计算成功帧序号（1 起，跨窗口连续）
    double m_depth_census_ms_sum = 0.0;     ///< 当前窗口 Census 预计算两次 dispatch 耗时累加（毫秒）
    double m_depth_census_ms_last = 0.0;    ///< 本帧 Census 预计算耗时（stereo_depth_gpu 写入，depth_compute_once 消费）
    double m_depth_match_ms_sum = 0.0;      ///< 当前窗口匹配阶段耗时累加（毫秒；T5 起不含 census 段）
    double m_depth_filter_ms_sum = 0.0;     ///< 当前窗口滤波阶段耗时累加（毫秒，T1 恒 0）
    double m_depth_total_ms_sum = 0.0;      ///< 当前窗口单帧合计耗时累加（毫秒）
};

} // namespace CV
