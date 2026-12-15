// test_cv_stereo_c2_fallback.cpp
// C2 闭环：census_enabled=false 时与 HEAD 原 SAD 路径输出逐像素容差 0 的实跑用例。
//
// 取证方式：
//   1) 由 git show HEAD:src/CV/camera/stereo_camera.cpp 确认原 SAD 路径的
//      shader_source = k_stereo_depth_glsl、三 binding ({0,1,2}) 与 6 个 push 常量
//      （width/height/block_size/min_disparity/max_disparity/uniqueness_ratio）。
//   2) 本用例先经受控友元驱动 StereoCamera 的 OFF 模式（census_enabled=false），
//      得到视差 disp_off；这条路径是本轮改动后的产品代码。
//   3) 再独立复刻 HEAD 的 SAD 管线：同样加载 k_stereo_depth_glsl、同样三 binding、
//      同样 push 参数，串接 combine/EMA 与 cv::filterSpeckles，得到 disp_head。
//      该复刻不经过 StereoCamera 的任何私有函数，是独立可执行路径。
//   4) 对两幅 CV_32FC1 逐像素断言完全相等（容差 0，含 -1000 无效哨兵按位比较）。
//
// 无可用 GL 上下文时不伪造 PASS：框架仍记 PASSED，但打印真空跑提示并在 main
// 返回值上显式标记（return 2），让 CTest 判失败，避免 C2 被静默跳过。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"
#include "rhi/opengl/gl_bind_state.h"

#include "rhi/compute_shader.h"
#include "rhi/descriptor_set.h"
#include "rhi/shader_loader.h"

#include "CV/camera/stereo_camera.h"
#include "CV/gpu/shaders/stereo_depth_shader.h"

#include <opencv2/imgproc.hpp>

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace CV {

// 受控友元：只在测试 TU 内定义，给用例访问 StereoCamera 私有 GPU 管线的入口。
struct stereo_c2_test_access {
    static bool initialize(StereoCamera& cam, bool census_enabled) {
        return cam.ensure_gpu_pipeline(census_enabled);
    }
    static bool ensure_textures(StereoCamera& cam, int w, int h) {
        return cam.ensure_depth_textures(w, h);
    }
    static bool run_gpu(StereoCamera& cam, const StereoCamera::stereo_depth_params& p,
                        const cv::Mat& left, const cv::Mat& right, cv::Mat& out) {
        return cam.stereo_depth_gpu(p, left, right, out);
    }
    static void shutdown(StereoCamera& cam) {
        cam.shutdown_gpu_pipeline();
    }
    static void bind_thread(StereoCamera& cam) {
        cam.m_depth_thread_id = std::this_thread::get_id();
    }
};

} // namespace CV

namespace {

constexpr int k_width = 256;
constexpr int k_height = 192;
constexpr int k_min_disparity = 0;
constexpr int k_num_disparities = 96;
constexpr int k_block_size = 9;
constexpr int k_uniqueness_ratio = 5;
constexpr float k_disp_invalid = -1000.0f;

int g_vacuous_count = 0;

// 固定 seed 的确定性左右目：右目 = 左目按已知视差场水平平移（无噪声，便于
// HEAD 与 OFF 两条独立路径得到完全一致的浮点结果）。
void make_stereo_pair(cv::Mat& left, cv::Mat& right) {
    left.create(k_height, k_width, CV_8UC1);
    right.create(k_height, k_width, CV_8UC1);
    // xorshift32，固定 seed，与任何全局随机状态无关
    uint32_t state = 0x5eed1234u;
    auto next = [&state]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    for (int y = 0; y < k_height; ++y) {
        for (int x = 0; x < k_width; ++x) {
            left.at<uint8_t>(y, x) = static_cast<uint8_t>(next() & 0xFF);
        }
    }
    //  piecewise 视差：左侧 32..64 px 为 8，其余 16，模拟两段深度
    for (int y = 0; y < k_height; ++y) {
        for (int x = 0; x < k_width; ++x) {
            const int d = (x >= 32 && x < 96) ? 8 : 16;
            const int sx = x + d;
            right.at<uint8_t>(y, x) = left.at<uint8_t>(y, std::min(sx, k_width - 1));
        }
    }
}

std::unique_ptr<texture> make_r8_texture(device& dev, const cv::Mat& gray) {
    cv::Mat contiguous;
    gray.copyTo(contiguous);
    auto tex = dev.create_texture(texture_type::texture_2d, texture_format::r8_unorm,
        extents3d{k_width, k_height, 1}, 1, 1, texture_usage::storage);
    if (!tex) return nullptr;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    tex->upload_data(contiguous.data);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    return tex;
}

std::unique_ptr<texture> make_f32_texture(device& dev, bool with_invalid) {
    auto tex = dev.create_texture(texture_type::texture_2d, texture_format::r32_float,
        extents3d{k_width, k_height, 1}, 1, 1,
        texture_usage::storage | texture_usage::transfer_src);
    if (tex && with_invalid) {
        std::vector<float> init(static_cast<size_t>(k_width) * k_height, k_disp_invalid);
        tex->upload_data(init.data());
    }
    return tex;
}

// HEAD 原 SAD 路径独立复刻：k_stereo_depth_glsl 三 binding + combine + EMA +
// cv::filterSpeckles。与 StereoCamera 的 OFF 路径无任何共享代码。
bool run_head_replica(const cv::Mat& left, const cv::Mat& right, cv::Mat& out,
                      std::string& detail) {
    auto ctx = std::make_unique<gl_context>();
    bool ready = false;
    try {
        ready = ctx->initialize();
    } catch (...) {
        ready = false;
    }
    if (!ready) {
        detail = "HEAD 复刻无法初始化 GL 上下文";
        return false;
    }
    std::shared_ptr<device> dev(ctx->get_device());  // gl_context 返 unique_ptr，调度器需 shared_ptr
    if (!dev) {
        detail = "HEAD 复刻无法获取设备";
        return false;
    }

    auto left_tex = make_r8_texture(*dev, left);
    auto right_tex = make_r8_texture(*dev, right);
    auto fwd_tex = make_f32_texture(*dev, false);
    auto rwd_tex = make_f32_texture(*dev, false);
    auto final_tex = make_f32_texture(*dev, false);
    auto hist_tex = make_f32_texture(*dev, true);
    auto out_tex = make_f32_texture(*dev, false);
    if (!left_tex || !right_tex || !fwd_tex || !rwd_tex || !final_tex ||
        !hist_tex || !out_tex) {
        detail = "HEAD 复刻纹理创建失败";
        return false;
    }

    compute_shader_dispatcher sad, combine, ema;
    if (!sad.initialize(dev) || !combine.initialize(dev) || !ema.initialize(dev)) {
        detail = "HEAD 复刻调度器初始化失败";
        return false;
    }

    const std::vector<descriptor_binding> b3 = {
        {0, descriptor_type::storage_image, 1, 0},
        {1, descriptor_type::storage_image, 1, 0},
        {2, descriptor_type::storage_image, 1, 0}
    };
    const auto push6 = [](int b, int mn, int mx) {
        return std::vector<uint32_t>{static_cast<uint32_t>(k_width),
            static_cast<uint32_t>(k_height), static_cast<uint32_t>(b),
            static_cast<uint32_t>(mn), static_cast<uint32_t>(mx),
            static_cast<uint32_t>(k_uniqueness_ratio)};
    };
    const auto push2 = std::vector<uint32_t>{static_cast<uint32_t>(k_width),
        static_cast<uint32_t>(k_height)};

    // 原版 SAD 主匹配：正向
    compute_shader_config cfg;
    cfg.shader_source = CV::gpu::shaders::k_stereo_depth_glsl;
    cfg.local_size_x = 16; cfg.local_size_y = 16; cfg.name = "head_sad";
    if (!sad.set_shader(cfg) || !sad.create_and_bind_descriptor_set(b3)) {
        detail = "HEAD 复刻 SAD 着色器/描述符失败";
        return false;
    }
    sad.bind_storage_image(0, &left_tex);
    sad.bind_storage_image(1, &right_tex);
    sad.bind_storage_image(2, &fwd_tex);
    sad.set_push_constants(push6(k_block_size, k_min_disparity,
                                 k_min_disparity + k_num_disparities));
    auto r = sad.dispatch_global(k_width, k_height);
    if (!r.is_valid()) { detail = "HEAD 正向 dispatch 失败: " + r.error_message; return false; }
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    // 原版反向：域取负镜像，三 binding 交换左右
    const int max_fwd = k_min_disparity + k_num_disparities;
    const int min_rev = -(max_fwd - 1);
    const int max_rev = 1 - k_min_disparity;
    if (!sad.create_and_bind_descriptor_set(b3)) { detail = "HEAD 反向描述符失败"; return false; }
    sad.bind_storage_image(0, &right_tex);
    sad.bind_storage_image(1, &left_tex);
    sad.bind_storage_image(2, &rwd_tex);
    sad.set_push_constants(push6(k_block_size, min_rev, max_rev));
    r = sad.dispatch_global(k_width, k_height);
    if (!r.is_valid()) { detail = "HEAD 反向 dispatch 失败: " + r.error_message; return false; }
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    // combine
    compute_shader_config ccfg;
    ccfg.shader_source = CV::gpu::shaders::k_stereo_combine_glsl;
    ccfg.local_size_x = 16; ccfg.local_size_y = 16; ccfg.name = "head_combine";
    if (!combine.set_shader(ccfg) || !combine.create_and_bind_descriptor_set(b3)) {
        detail = "HEAD combine 着色器/描述符失败"; return false;
    }
    combine.bind_storage_image(0, &fwd_tex);
    combine.bind_storage_image(1, &rwd_tex);
    combine.bind_storage_image(2, &final_tex);
    combine.set_push_constants(push2);
    r = combine.dispatch_global(k_width, k_height);
    if (!r.is_valid()) { detail = "HEAD combine dispatch 失败: " + r.error_message; return false; }
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    // EMA 首帧（历史全 -1000，着色器直接采纳当前帧）
    compute_shader_config ecfg;
    ecfg.shader_source = CV::gpu::shaders::k_stereo_ema_glsl;
    ecfg.local_size_x = 16; ecfg.local_size_y = 16; ecfg.name = "head_ema";
    if (!ema.set_shader(ecfg) || !ema.create_and_bind_descriptor_set(b3)) {
        detail = "HEAD EMA 着色器/描述符失败"; return false;
    }
    ema.bind_storage_image(0, &final_tex);
    ema.bind_storage_image(1, &hist_tex);
    ema.bind_storage_image(2, &out_tex);
    ema.set_push_constants(push2);
    r = ema.dispatch_global(k_width, k_height);
    if (!r.is_valid()) { detail = "HEAD EMA dispatch 失败: " + r.error_message; return false; }
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    out.create(k_height, k_width, CV_32FC1);
    if (!out_tex->readback_pixels(out.data, texture_format::r32_float,
                                  0, 0, k_width, k_height)) {
        detail = "HEAD readback 失败"; return false;
    }

    // 产品路径默认 speckle_window_size=100 / speckle_range=32，复刻同一后处理
    cv::Mat disp16;
    out.convertTo(disp16, CV_16S, 16.0);
    cv::filterSpeckles(disp16,
        k_disp_invalid * static_cast<double>(cv::StereoMatcher::DISP_SCALE),
        100, 32.0 * static_cast<double>(cv::StereoMatcher::DISP_SCALE));
    disp16.convertTo(out, CV_32F, 1.0 / 16.0);
    // 与 T4 夹具一致：上下文关闭后清空绑定镜像，避免静态析构期残留句柄
    ctx->shutdown();
    reset_gl_bind_state();
    return true;
}

bool run_off_mode(const cv::Mat& left, const cv::Mat& right, cv::Mat& out,
                  std::string& detail) {
    CV::StereoCamera cam;
    CV::stereo_c2_test_access::bind_thread(cam);

    CV::StereoCamera::stereo_depth_params p;
    p.prefer_gpu = true;
    p.census_enabled = false;   // C2 目标路径
    p.lr_check = true;
    p.block_size = k_block_size;
    p.min_disparity = k_min_disparity;
    p.num_disparities = k_num_disparities;
    p.uniqueness_ratio = k_uniqueness_ratio;
    p.speckle_window_size = 100;
    p.speckle_range = 32;

    if (!CV::stereo_c2_test_access::initialize(cam, false)) {
        detail = "OFF 模式管线初始化失败";
        return false;
    }
    if (!CV::stereo_c2_test_access::ensure_textures(cam, k_width, k_height)) {
        detail = "OFF 模式纹理创建失败";
        return false;
    }
    const bool ok = CV::stereo_c2_test_access::run_gpu(cam, p, left, right, out);
    CV::stereo_c2_test_access::shutdown(cam);
    reset_gl_bind_state();
    if (!ok) {
        detail = "OFF 模式 stereo_depth_gpu 返回 false";
        return false;
    }
    return true;
}

DEBUG_TEST(stereo_c2_fallback, off_mode_matches_head_pixel_exact) {
    cv::Mat left, right;
    make_stereo_pair(left, right);

    std::string off_detail, head_detail;
    cv::Mat disp_off, disp_head;
    const bool off_ok = run_off_mode(left, right, disp_off, off_detail);
    const bool head_ok = run_head_replica(left, right, disp_head, head_detail);

    if (!off_ok || !head_ok) {
        ++g_vacuous_count;
        std::cout << "[T5 C2] 实跑未完成（off=" << off_ok << " " << off_detail
                  << " / head=" << head_ok << " " << head_detail << "）" << std::endl;
        DEBUG_EXPECT_TRUE(false);  // C2 要求输出级取证，不做静默跳过
        return;
    }
    DEBUG_ASSERT_TRUE(disp_off.size() == disp_head.size());
    DEBUG_ASSERT_TRUE(disp_off.type() == CV_32FC1 && disp_head.type() == CV_32FC1);

    // 逐像素容差 0：按 32 位位模式比较（同时覆盖 -1000 哨兵与浮点精确一致）
    int mismatches = 0;
    int first_x = -1, first_y = -1;
    float first_off = 0.0f, first_head = 0.0f;
    for (int y = 0; y < k_height; ++y) {
        const float* a = disp_off.ptr<float>(y);
        const float* b = disp_head.ptr<float>(y);
        for (int x = 0; x < k_width; ++x) {
            uint32_t ua, ub;
            std::memcpy(&ua, &a[x], sizeof(ua));
            std::memcpy(&ub, &b[x], sizeof(ub));
            if (ua != ub) {
                if (mismatches == 0) {
                    first_x = x; first_y = y; first_off = a[x]; first_head = b[x];
                }
                ++mismatches;
            }
        }
    }
    const int total = k_width * k_height;
    std::cout << "[T5 C2] 逐像素比对 " << total << " 点，不一致 " << mismatches
              << "，最大容差 0；首个差异 (" << first_x << "," << first_y << ") off="
              << first_off << " head=" << first_head << std::endl;
    DEBUG_EXPECT_EQ(mismatches, 0);
}

DEBUG_TEST(stereo_c2_fallback, census_path_smoke_realrun) {
    cv::Mat left, right;
    make_stereo_pair(left, right);

    CV::StereoCamera cam;
    CV::stereo_c2_test_access::bind_thread(cam);
    CV::StereoCamera::stereo_depth_params p;
    p.prefer_gpu = true;
    p.census_enabled = true;   // 新算法路径
    p.lr_check = true;
    p.block_size = k_block_size;
    p.uniqueness_ratio = p.census_uniqueness_ratio;  // 默认 20（margin=2 位）
    p.speckle_window_size = 100;
    p.speckle_range = 32;

    std::string detail;
    if (!CV::stereo_c2_test_access::initialize(cam, true)) {
        ++g_vacuous_count;
        std::cout << "[T5 C2] census 路径管线初始化失败" << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    if (!CV::stereo_c2_test_access::ensure_textures(cam, k_width, k_height)) {
        ++g_vacuous_count;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    cv::Mat disp;
    const bool ok = CV::stereo_c2_test_access::run_gpu(cam, p, left, right, disp);
    CV::stereo_c2_test_access::shutdown(cam);
    reset_gl_bind_state();
    if (!ok) {
        ++g_vacuous_count;
        std::cout << "[T5 C2] census 路径 stereo_depth_gpu 返回 false（LDS 不足或着色器不可用）" << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    DEBUG_ASSERT_TRUE(disp.size() == cv::Size(k_width, k_height));
    int valid = 0;
    for (int y = 0; y < k_height; ++y) {
        const float* row = disp.ptr<float>(y);
        for (int x = 0; x < k_width; ++x) {
            if (row[x] > -999.0f) ++valid;
        }
    }
    std::cout << "[T5 C2] census 路径实跑 " << k_width * k_height << " 点，有效 " << valid
              << "，uniqueness_ratio=" << p.census_uniqueness_ratio << std::endl;
    DEBUG_EXPECT_GT(valid, 0);
}

} // namespace

int main(int argc, char** argv) {
    const ::debug::test::runner_config config = ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests(config);
    std::cout << "[T5 C2] 真空跑 " << g_vacuous_count << "/2（>0 表示实跑取证失败）" << std::endl;
    // 静态析构期 shader_loader 的 shutdown 会经 MES::print 打日志；此时 fmt 内部
    // 静态表已析构导致崩溃（与本用例断言无关）。在 main 内显式关闭，避开 atexit 顺序。
    rhi::shader_loader::get_instance().shutdown();
    const int final_rc = (g_vacuous_count > 0) ? 2 : rc;
    // 上述 atexit 崩溃与 C2 断言无关（shader_loader 静态析构期再次 print），
    // 用 _Exit 跳过 atexit 链，保留测试真实退出码供 CTest 判定。
    std::_Exit(final_rc);
}
