// test_joint_debug_layer.cpp - T4 两层同开不变量 + 证据复用验收
//
// 方案：docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md §6 T4 / C2。
//
// 覆盖：
//   1. 派生链 RHI_DEBUG_ENABLE == DSWY_DEBUG_PROFILE == DSWY_V3_PROFILE（静态 + 运行时断言，
//      两态都编得过、都通过）——这是 T2 移交、C2 硬性要求的三宏相等 CTest 用例。
//   2. 开态双产出：RHI 资源追踪记录带分配点栈、NN 回退台账带发生点栈、NN profile 层产出
//      v3_profile.json；三者在同一进程内同时成立，证明两层同开而非互斥。
//   3. 关闭态零输出反证：三宏全 0、调试层不可用、profile 插桩宏不产出任何文件。
//
// 两态策略：宏层头两态都存在；重头类型/函数只在 #if RHI_DEBUG_ENABLE 分支内引用，
// 保证 Release 关闭构型编过且不产生调试符号。

#include "debug/debug_config.hpp"
#include "debug/test.hpp"

#include "rhi/debug/rhi_debug_config.h"
#include "mylib/debug_profile.h"
#include "AI/neural_network/v3/run/profile_layer.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>

#if RHI_DEBUG_ENABLE
#  include "rhi/debug/debug_resource.h"
#endif

namespace v3prof = AI::neural_network::v3::profile;
namespace nn_diag = AI::neural_network::diagnostics;

namespace {

// 派生链相等：编译期钉死，运行期再断言一次（防止预处理期被外部 -D 改写后仍被误认为通过）。
static_assert(RHI_DEBUG_ENABLE == DSWY_DEBUG_PROFILE,
              "RHI_DEBUG_ENABLE must equal DSWY_DEBUG_PROFILE");
static_assert(DSWY_DEBUG_PROFILE == DSWY_V3_PROFILE,
              "DSWY_DEBUG_PROFILE must equal DSWY_V3_PROFILE");

const char* joint_profile_dir() {
    static const std::string dir =
        (std::filesystem::temp_directory_path() / "mylib_joint_debug_layer").string();
    return dir.c_str();
}

}  // namespace

// ==============================================================================
// ① 三宏相等（C2；两态都通过，值随构型）
// ==============================================================================
DEBUG_TEST(joint_debug_layer, three_macros_derive_equal) {
    DEBUG_EXPECT_EQ(RHI_DEBUG_ENABLE, DSWY_DEBUG_PROFILE);
    DEBUG_EXPECT_EQ(DSWY_DEBUG_PROFILE, DSWY_V3_PROFILE);
    DEBUG_EXPECT_EQ(RHI_DEBUG_ENABLE, DSWY_V3_PROFILE);
    DEBUG_EXPECT_TRUE(RHI_DEBUG_ENABLE == 0 || RHI_DEBUG_ENABLE == 1);
}

// ==============================================================================
// ② 开态双产出：RHI 追踪 + NN profile 同时产出，两类记录都带栈帧
// ==============================================================================
#if RHI_DEBUG_ENABLE
DEBUG_TEST(joint_debug_layer, on_state_both_layers_produce_with_stacks) {
    // RHI 侧：注册一个资源即产生追踪记录；分配点栈须被捕获。
    auto& tracker = rhi::debug::resource_tracker::get_instance();
    tracker.clear();
    int sentinel = 0;
    tracker.register_resource("joint_probe", &sentinel);
    DEBUG_EXPECT_EQ(tracker.get_statistics().total_count, static_cast<std::size_t>(1));

    const std::string rhi_stack = tracker.allocation_stack_of("joint_probe", &sentinel);
    DEBUG_EXPECT_FALSE(rhi_stack.empty());
    DEBUG_EXPECT_TRUE(rhi_stack.find('[') != std::string::npos);
    tracker.unregister_resource("joint_probe", &sentinel);
    DEBUG_EXPECT_EQ(tracker.get_statistics().total_count, static_cast<std::size_t>(0));

    // NN 侧：回退台账记首次发生点栈。
    nn_diag::reset_gpu_telemetry();
    nn_diag::note_gpu_fallback("joint_probe", "invariant_test", "joint");
    const std::string nn_stack = nn_diag::gpu_fallback_stack("joint_probe", "invariant_test");
    DEBUG_EXPECT_FALSE(nn_stack.empty());
    DEBUG_EXPECT_TRUE(nn_stack.find('[') != std::string::npos);
    DEBUG_EXPECT_EQ(nn_diag::gpu_fallback_count("joint_probe", "invariant_test"),
                    static_cast<std::uint64_t>(1));

    // NN profile 侧：active layer 的 flush_now 产出 v3_profile.json。
    namespace fs = std::filesystem;
    const fs::path dir(joint_profile_dir());
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path json_path = dir / "v3_profile.json";
    fs::remove(json_path, ec);
    {
        v3prof::layer active_layer(dir.string().c_str());
        DEBUG_EXPECT_EQ(active_layer.flush_now(), 0);
    }
    DEBUG_EXPECT_TRUE(fs::exists(json_path));
    fs::remove(json_path, ec);
}
#endif  // RHI_DEBUG_ENABLE

// ==============================================================================
// ③ 关闭态零输出反证：三宏全 0、调试层不可用、profile 插桩不产出文件
// ==============================================================================
#if !RHI_DEBUG_ENABLE
DEBUG_TEST(joint_debug_layer, off_state_zero_output) {
    DEBUG_EXPECT_EQ(RHI_DEBUG_ENABLE, 0);
    DEBUG_EXPECT_EQ(DSWY_DEBUG_PROFILE, 0);
    DEBUG_EXPECT_EQ(DSWY_V3_PROFILE, 0);
    DEBUG_EXPECT_FALSE(rhi::debug::is_debug_enabled());

    namespace fs = std::filesystem;
    const fs::path dir(joint_profile_dir());
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path json_path = dir / "v3_profile.json";
    fs::remove(json_path, ec);
    // 关闭态插桩宏整体展开为 (void)0：调用后不应有任何产物。
    V3PROF_FRAME_COMPLETED(0, 16.0);
    DEBUG_EXPECT_FALSE(fs::exists(json_path));
}
#endif  // !RHI_DEBUG_ENABLE

// ==============================================================================
// main：debug::test 标准入口（init + run_all_tests）
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    std::cout << "[JOINT_DEBUG] RHI_DEBUG_ENABLE=" << RHI_DEBUG_ENABLE
              << " DSWY_DEBUG_PROFILE=" << DSWY_DEBUG_PROFILE
              << " DSWY_V3_PROFILE=" << DSWY_V3_PROFILE << std::endl;

    return debug::test::run_all_tests(config);
}