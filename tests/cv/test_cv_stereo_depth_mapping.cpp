// test_cv_stereo_depth_mapping.cpp
// StereoCamera 深度参数的库侧行为测试（T5 修复轮 D3）。
//
// 背景：Census 路径唯一性阈值的兼容映射（census_effective_uniqueness）与哨兵
// 自动推断（census_uniqueness_explicit）是两处真实的库行为变更，此前全仓测试
// 零覆盖——STANDARDS §4.1 要求「变更库行为必须补/改测试钉住新口径」，§7 第 6 项
// 自查因此不通过。本文件把四条映射规则、哨兵推断、快照往返不固化三类语义逐条
// 钉死，且不依赖相机硬件与 GL 上下文（纯参数逻辑，可在 CTest 无人值守环境跑）。
//
// 覆盖清单：
//   1) 映射规则一：census_uniqueness_explicit == true 时原样返回（含负数钳 0）
//   2) 映射规则二：census_uniqueness_ratio != 库默认 20 时原样返回（含负数钳 0）
//   3) 映射规则三：== 20 且未显式且 uniqueness_ratio == 0 时映射为 0
//   4) 映射规则四：其余（== 20、未显式、uniqueness_ratio != 0）保持 20
//   5) 哨兵自动推断：set_depth_params 对非默认值置 explicit=true，默认值保留入参
//   6) 逃生通道：显式置 explicit=true 且 ratio == 20 时钉住 20（不被映射成 0）
//   7) 快照往返不固化：depth_params() 返回的仍是入参原值，映射值不写回
//   8) block_size 钳正与哨兵推断在同一把锁内共存（既有行为不回归）
//
// 本用例只用 StereoCamera 的公开接口与静态纯函数，不建 GL 上下文、不开相机；
// 但 StereoCamera 的构造/析构在 stereo_camera.cpp 里引用 RHI 与 GLEW 符号，
// 故目标仍需补链（见 tests/cv/CMakeLists.txt）。

#include <cstdlib>   // std::_Exit
#include <iostream>
#include <string>

#include "CV/camera/stereo_camera.h"

#include "rhi/shader_loader.h"       // 静态析构规避：见 main 的说明

#include "debug/test.hpp"

namespace {

    using params = CV::StereoCamera::stereo_depth_params;

    // 库默认常量必须与映射判定共用同一个来源（头文件 k_default_census_uniqueness_ratio）
    constexpr int k_lib_default_census = CV::k_default_census_uniqueness_ratio;
    constexpr int k_lib_default_sad = 5;  // stereo_depth_params::uniqueness_ratio 默认值

    // ==========================================================================
    // 规则一 / 二：显式值原样返回
    // ==========================================================================

    DEBUG_TEST(stereo_depth_mapping, explicit_flag_returns_raw_value) {
        // explicit=true 时映射完全让位：连「SAD 侧关检验」也不再联动
        params p;
        p.census_uniqueness_ratio = k_lib_default_census;
        p.census_uniqueness_explicit = true;
        p.uniqueness_ratio = 0;  // SAD 侧显式关检验，但本字段被钉住
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), k_lib_default_census);

        // 非默认值 + explicit=true 同样原样返回
        p.census_uniqueness_ratio = 50;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 50);

        // 负数钳 0（关闭检验的另一种写法）
        p.census_uniqueness_ratio = -7;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 0);
    }

    DEBUG_TEST(stereo_depth_mapping, non_default_value_returns_raw_value) {
        // 非默认值即视为用户显式设置，即使 explicit 标志仍是 false
        params p;
        p.census_uniqueness_explicit = false;
        p.census_uniqueness_ratio = 35;
        p.uniqueness_ratio = 0;  // 不联动
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 35);

        // 负数同样钳 0，且不被「SAD 关检验」覆盖成别的值
        p.census_uniqueness_ratio = -1;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 0);

        // 0 也是非默认值：用户显式写 0 = 显式关检验
        p.census_uniqueness_ratio = 0;
        p.uniqueness_ratio = k_lib_default_sad;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 0);
    }

    // ==========================================================================
    // 规则三 / 四：默认值 + 未显式时的联动判定
    // ==========================================================================

    DEBUG_TEST(stereo_depth_mapping, sad_zero_maps_census_to_zero) {
        // SAD 侧显式关检验（uniqueness_ratio = 0，0 不等于 SAD 默认 5，是可靠信号）
        params p;
        p.census_uniqueness_ratio = k_lib_default_census;
        p.census_uniqueness_explicit = false;
        p.uniqueness_ratio = 0;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), 0);
    }

    DEBUG_TEST(stereo_depth_mapping, default_stays_default_when_sad_not_zero) {
        // SAD 侧不是 0：保持库默认 20（margin = 2 位）
        params p;
        p.census_uniqueness_ratio = k_lib_default_census;
        p.census_uniqueness_explicit = false;

        p.uniqueness_ratio = k_lib_default_sad;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), k_lib_default_census);

        // 负的 SAD 值不算「关检验」信号（只有精确的 0 才是），仍保持默认
        p.uniqueness_ratio = -3;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), k_lib_default_census);

        p.uniqueness_ratio = 10;
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(p), k_lib_default_census);
    }

    // ==========================================================================
    // 哨兵自动推断（D1：set_depth_params 真正实现推断）
    // ==========================================================================

    DEBUG_TEST(stereo_depth_mapping, set_depth_params_infers_explicit_flag) {
        CV::StereoCamera cam;

        // 默认参数：ratio 等于库默认 20，explicit 保持 false（未显式，参与映射）
        params p;
        DEBUG_EXPECT_EQ(p.census_uniqueness_ratio, k_lib_default_census);
        DEBUG_EXPECT_FALSE(p.census_uniqueness_explicit);
        cam.set_depth_params(p);
        DEBUG_EXPECT_FALSE(cam.depth_params().census_uniqueness_explicit);

        // 非默认值：推断为显式
        p.census_uniqueness_ratio = 40;
        cam.set_depth_params(p);
        DEBUG_EXPECT_TRUE(cam.depth_params().census_uniqueness_explicit);
        DEBUG_EXPECT_EQ(cam.depth_params().census_uniqueness_ratio, 40);

        // 换回默认值：入参 explicit 为 false，推断不强行置 true
        p.census_uniqueness_ratio = k_lib_default_census;
        cam.set_depth_params(p);
        DEBUG_EXPECT_FALSE(cam.depth_params().census_uniqueness_explicit);
    }

    DEBUG_TEST(stereo_depth_mapping, explicit_twenty_escape_hatch_is_reachable) {
        // 「显式设 20 钉住 20」的逃生通道：ratio 等于默认 20，但 explicit 手动置 true
        CV::StereoCamera cam;
        params p;
        p.census_uniqueness_ratio = k_lib_default_census;
        p.census_uniqueness_explicit = true;
        p.uniqueness_ratio = 0;  // SAD 侧要求关检验
        cam.set_depth_params(p);

        // 推断不得把已经为 true 的哨兵抹掉
        DEBUG_EXPECT_TRUE(cam.depth_params().census_uniqueness_explicit);
        // 生效值必须是 20（钉住），不能被映射成 0
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(cam.depth_params()),
                        k_lib_default_census);
    }

    // ==========================================================================
    // 快照往返不固化
    // ==========================================================================

    DEBUG_TEST(stereo_depth_mapping, snapshot_roundtrip_does_not_freeze_mapping) {
        // demo 热键的用法：取快照 → 改单字段 → 写回。映射值不得被固化成显式值，
        // 否则热键把 uniqueness_ratio 调回 5 后 Census 侧会永远停在 0。
        CV::StereoCamera cam;
        params p;
        p.uniqueness_ratio = 0;  // SAD 侧关检验
        cam.set_depth_params(p);

        // 第一步：快照仍是入参原值（20 / 未显式），映射只在取值时算
        params snap = cam.depth_params();
        DEBUG_EXPECT_EQ(snap.census_uniqueness_ratio, k_lib_default_census);
        DEBUG_EXPECT_FALSE(snap.census_uniqueness_explicit);
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(snap), 0);

        // 第二步：以快照为基底把 SAD 侧调回 5 再写回，Census 侧必须自然恢复 20
        snap.uniqueness_ratio = k_lib_default_sad;
        cam.set_depth_params(snap);
        DEBUG_EXPECT_EQ(CV::StereoCamera::census_effective_uniqueness(cam.depth_params()),
                        k_lib_default_census);
        DEBUG_EXPECT_FALSE(cam.depth_params().census_uniqueness_explicit);
    }

    // ==========================================================================
    // 既有行为不回归：block_size 钳正与哨兵推断共存
    // ==========================================================================

    DEBUG_TEST(stereo_depth_mapping, block_size_clamp_coexists_with_inference) {
        CV::StereoCamera cam;

        params p;
        p.block_size = 1;  // 非法（<3）
        p.census_uniqueness_ratio = 40;
        cam.set_depth_params(p);
        DEBUG_EXPECT_EQ(cam.depth_params().block_size, 3);
        DEBUG_EXPECT_TRUE(cam.depth_params().census_uniqueness_explicit);

        params q;
        q.block_size = 8;  // 偶数 → +1
        cam.set_depth_params(q);
        DEBUG_EXPECT_EQ(cam.depth_params().block_size, 9);
        DEBUG_EXPECT_FALSE(cam.depth_params().census_uniqueness_explicit);

        params r;
        r.block_size = 15;  // 合法奇数，不动
        cam.set_depth_params(r);
        DEBUG_EXPECT_EQ(cam.depth_params().block_size, 15);

        // 既有口径复述：偶数一律 +1，没有上界钳正（16 会变成 17，GPU 路径随后
        // 因 block_size > 16 自行回退 CPU）。本用例只钉住「钳正不改哨兵推断」。
        params s;
        s.block_size = 16;
        s.census_uniqueness_ratio = 40;
        cam.set_depth_params(s);
        DEBUG_EXPECT_EQ(cam.depth_params().block_size, 17);
        DEBUG_EXPECT_TRUE(cam.depth_params().census_uniqueness_explicit);
    }

} // namespace

int main(int argc, char** argv) {
    const ::debug::test::runner_config config = ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests(config);
    // 静态析构期 shader_loader 的 shutdown 会经 MES::print 打日志；此时 fmt 内部
    // 静态表已析构导致崩溃（与本用例断言无关，是 RHI 侧既有缺陷）。在 main 内
    // 显式关闭避开 atexit 顺序，再用 _Exit 跳过整条 atexit 链，保留测试真实退出码
    // 供 CTest 判定（与 tests/cv/test_cv_stereo_c2_fallback.cpp 同款处置）。
    rhi::shader_loader::get_instance().shutdown();
    std::_Exit(rc);
}
