// ==============================================================================
// test_depth_backproject_cv.cpp —— engine CV 内参适配头验收测试（T7）
//
// 被测对象：include/engine/core/depth_backproject_cv.h
//   to_engine_intrinsics / to_cv_intrinsics / backproject_depth（CV 内参重载）
//
// 覆盖用例：
//   ① adapter.to_engine_fields          CV → engine：六个字段逐项搬运正确
//   ② adapter.to_cv_fields              engine → CV：六个字段逐项搬运正确
//   ③ adapter.round_trip_fields         CV → engine → CV：六个字段与原值逐项相等
//   ④ adapter.convenience_overload_parity 便捷重载与 engine 重载同数据逐点一致
//      （同时钉死它是转发而非递归：两边点数、逐点坐标都相等）
//   ⑤ adapter.zero_intrinsics_no_dirty  全 0 内参 valid()==false，转换后仍全 0，
//      不产生脏值；用它反投影得到空点云（无效内参口径）
//
// 用例取值刻意做成非对称（fx≠fy、cx/cy 带小数、宽高不等），避免源与目标
// 恰好相同而蒙对；反向用例另换一组数值，防止两个方向的拷贝语句互相掩盖。
//
// 口径：DEBUG_TEST(snake_case, snake_case) + DEBUG_EXPECT_*；纯 CPU、无窗口/
// GPU/相机硬件依赖（只用 CameraIntrinsics 这个 POD 与纯数学反投影）。
// 链接面：本 TU 需要 CV 头（CV::CameraIntrinsics 定义处 camera_base.h），故测试
// 目标链接 mylib_CV 取得其 include 路径（OpenCV/message/runtime 连带）。C8 只
// 约束 mylib_engine 库本身零依赖，不约束测试目标。
// ==============================================================================

#include <engine/core/depth_backproject.h>
#include <engine/core/depth_backproject_cv.h>

#include <debug/test.hpp>

#include <glm/glm.hpp>

#include <vector>

// 守卫钉死：本测试的全部用例都要求适配层在场。若 include 路径没配到 CV 头，
// __has_include 为假、适配层被整块裁掉，下面会出现「找不到 to_engine_intrinsics」
// 的编译错误；这里用 #error 把原因直接写在报错面上。
#if !defined(__has_include)
#error "test_depth_backproject_cv 需要支持 __has_include 的编译器"
#endif
#if !__has_include(<CV/camera/camera_base.h>)
#error "test_depth_backproject_cv 需要 CV 头在 include 路径里（目标须链接 mylib_CV）；否则适配层被 __has_include 裁掉"
#endif

namespace {

constexpr float kEps = 1e-6f;

/// CV 侧非对称内参样本（fx≠fy、主点带小数、宽高不等）
CV::CameraIntrinsics make_cv_intrinsics() {
    CV::CameraIntrinsics k;
    k.fx = 1000.0f;
    k.fy = 1002.0f;
    k.cx = 640.5f;
    k.cy = 360.5f;
    k.width = 1280;
    k.height = 720;
    return k;
}

/// engine 侧另一组非对称内参样本（与上面数值不同，防止两向拷贝互相掩盖）
engine::core::camera_intrinsics make_engine_intrinsics() {
    engine::core::camera_intrinsics k;
    k.fx = 615.0f;
    k.fy = 616.0f;
    k.cx = 320.5f;
    k.cy = 240.5f;
    k.width = 640;
    k.height = 480;
    return k;
}

} // namespace

// ── ① CV → engine：六个字段逐项搬运 ──────────────────────────────────────────
DEBUG_TEST(adapter, to_engine_fields) {
    const CV::CameraIntrinsics src = make_cv_intrinsics();
    DEBUG_EXPECT_TRUE(src.valid());

    const engine::core::camera_intrinsics dst = engine::core::to_engine_intrinsics(src);

    // 逐字段：六个都要断言（少一个就漏掉一类静默丢弃）
    DEBUG_EXPECT_FLOAT_EQ(dst.fx, 1000.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.fy, 1002.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.cx, 640.5f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.cy, 360.5f, kEps);
    DEBUG_EXPECT_EQ(dst.width, 1280);
    DEBUG_EXPECT_EQ(dst.height, 720);

    // 有效性语义两侧一致
    DEBUG_EXPECT_TRUE(dst.valid());
}

// ── ② engine → CV：六个字段逐项搬运（换一组数值）────────────────────────────
DEBUG_TEST(adapter, to_cv_fields) {
    const engine::core::camera_intrinsics src = make_engine_intrinsics();
    DEBUG_EXPECT_TRUE(src.valid());

    const CV::CameraIntrinsics dst = engine::core::to_cv_intrinsics(src);

    DEBUG_EXPECT_FLOAT_EQ(dst.fx, 615.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.fy, 616.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.cx, 320.5f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(dst.cy, 240.5f, kEps);
    DEBUG_EXPECT_EQ(dst.width, 640);
    DEBUG_EXPECT_EQ(dst.height, 480);

    DEBUG_EXPECT_TRUE(dst.valid());
}

// ── ③ 往返一致：CV → engine → CV 六个字段与原值相等 ─────────────────────────
DEBUG_TEST(adapter, round_trip_fields) {
    const CV::CameraIntrinsics original = make_cv_intrinsics();

    const engine::core::camera_intrinsics mid = engine::core::to_engine_intrinsics(original);
    const CV::CameraIntrinsics back = engine::core::to_cv_intrinsics(mid);

    // 与「原始常量」比，而不是只与 mid 比：只与 mid 比会在两个方向同时错时蒙对
    DEBUG_EXPECT_FLOAT_EQ(back.fx, original.fx, kEps);
    DEBUG_EXPECT_FLOAT_EQ(back.fy, original.fy, kEps);
    DEBUG_EXPECT_FLOAT_EQ(back.cx, original.cx, kEps);
    DEBUG_EXPECT_FLOAT_EQ(back.cy, original.cy, kEps);
    DEBUG_EXPECT_EQ(back.width, original.width);
    DEBUG_EXPECT_EQ(back.height, original.height);

    // 逐位相等（float/int 的拷贝不应有精度损失）
    DEBUG_EXPECT_FLOAT_EQ(back.fx, 1000.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.fy, 1002.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.cx, 640.5f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.cy, 360.5f, 0.0f);
    DEBUG_EXPECT_EQ(back.width, 1280);
    DEBUG_EXPECT_EQ(back.height, 720);

    // 反方向也往返一次：engine → CV → engine
    const engine::core::camera_intrinsics original_e = make_engine_intrinsics();
    const engine::core::camera_intrinsics back_e =
        engine::core::to_engine_intrinsics(engine::core::to_cv_intrinsics(original_e));
    DEBUG_EXPECT_FLOAT_EQ(back_e.fx, original_e.fx, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back_e.fy, original_e.fy, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back_e.cx, original_e.cx, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back_e.cy, original_e.cy, 0.0f);
    DEBUG_EXPECT_EQ(back_e.width, original_e.width);
    DEBUG_EXPECT_EQ(back_e.height, original_e.height);
}

// ── ④ 便捷重载与 engine 重载：同数据下输出逐点一致 ──────────────────────────
DEBUG_TEST(adapter, convenience_overload_parity) {
    const CV::CameraIntrinsics cv_k = make_cv_intrinsics();
    const engine::core::camera_intrinsics ek = engine::core::to_engine_intrinsics(cv_k);

    // 深度缓冲只给前 32 个像素（count=32），内参宽高仍是 1280×720 ⇒ 实际只扫
    // 第一行的 u=0..31（行主序，idx>=count 即 break）。含小数深度值检验 float 通路
    const size_t depth_count = 32;
    std::vector<float> depth(depth_count, 2.0f);
    depth[3] = 1.75f;
    depth[9] = 0.0f;      // 无效值：两条通路都应跳过
    depth[17] = 3.25f;

    const auto via_cv = engine::core::backproject_depth(cv_k, depth.data(), depth.size(), 0.0f, 1);
    const auto via_engine =
        engine::core::backproject_depth(ek, depth.data(), depth.size(), 0.0f, 1);

    // 点数相等（0.0f 那个像素被跳过 ⇒ 期望 32 - 1 = 31）
    DEBUG_EXPECT_EQ(via_cv.size(), via_engine.size());
    DEBUG_EXPECT_EQ(via_cv.size(), static_cast<size_t>(31));

    // 逐点逐分量一致
    const size_t n = via_cv.size() < via_engine.size() ? via_cv.size() : via_engine.size();
    for (size_t i = 0; i < n; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(via_cv[i].x, via_engine[i].x, 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(via_cv[i].y, via_engine[i].y, 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(via_cv[i].z, via_engine[i].z, 0.0f);
    }

    // 首点数值手算钉死：像素 (0,0)、z=2 ⇒ x=(0-640.5)*2/1000=-1.281、y=(0-360.5)*2/1002
    if (!via_cv.empty()) {
        DEBUG_EXPECT_FLOAT_EQ(via_cv[0].x, -1.281f, 1e-5f);
        DEBUG_EXPECT_FLOAT_EQ(via_cv[0].y, -0.7195608f, 1e-5f);
        DEBUG_EXPECT_FLOAT_EQ(via_cv[0].z, 2.0f, 0.0f);
    }

    // max_range / stride_px 转发正确：4.5m 上限不砍 2m/1.75m/3.25m ⇒ 仍 31
    const auto ranged = engine::core::backproject_depth(cv_k, depth.data(), depth.size(), 4.5f, 1);
    DEBUG_EXPECT_EQ(ranged.size(), static_cast<size_t>(31));

    const auto strided = engine::core::backproject_depth(cv_k, depth.data(), depth.size(), 0.0f, 2);
    const auto strided_engine =
        engine::core::backproject_depth(ek, depth.data(), depth.size(), 0.0f, 2);
    DEBUG_EXPECT_EQ(strided.size(), strided_engine.size());
    // 隔点采样：内参 width=1280、height=720 而 depth 只有 32 个值，行主序下
    // v=0 行的 u=0,2,…,30 恰好 16 位落在 count 内；v=2 行首个 idx=2560 已越界即
    // break。depth[9]（奇数位）不在采样点 ⇒ 16 个采样位全有效。
    DEBUG_EXPECT_EQ(strided.size(), static_cast<size_t>(16));
}

// ── ⑤ 全 0 内参：valid()==false，转换后仍全 0，不产生脏值 ────────────────────
DEBUG_TEST(adapter, zero_intrinsics_no_dirty) {
    const CV::CameraIntrinsics zero_cv{};
    DEBUG_EXPECT_FALSE(zero_cv.valid());

    const engine::core::camera_intrinsics ek = engine::core::to_engine_intrinsics(zero_cv);
    DEBUG_EXPECT_FLOAT_EQ(ek.fx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(ek.fy, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(ek.cx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(ek.cy, 0.0f, 0.0f);
    DEBUG_EXPECT_EQ(ek.width, 0);
    DEBUG_EXPECT_EQ(ek.height, 0);
    DEBUG_EXPECT_FALSE(ek.valid());

    // 反向同样不产生脏值
    const CV::CameraIntrinsics back = engine::core::to_cv_intrinsics(engine::core::camera_intrinsics{});
    DEBUG_EXPECT_FLOAT_EQ(back.fx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.fy, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.cx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(back.cy, 0.0f, 0.0f);
    DEBUG_EXPECT_EQ(back.width, 0);
    DEBUG_EXPECT_EQ(back.height, 0);
    DEBUG_EXPECT_FALSE(back.valid());

    // 无效内参反投影：空点云（与 depth_backproject.h 的无效内参口径一致）
    std::vector<float> depth(16, 2.0f);
    const auto cloud = engine::core::backproject_depth(zero_cv, depth.data(), depth.size());
    DEBUG_EXPECT_TRUE(cloud.empty());

    // 空指针同样不产出点云（转发口径与 engine 重载一致）
    const auto null_cloud = engine::core::backproject_depth(zero_cv, nullptr, 0);
    DEBUG_EXPECT_TRUE(null_cloud.empty());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
