/**
 * @file test_terminal_layout.cpp
 * @brief 终端布局分区工具测试：比例钳制与矩形二分（debug::test 框架）
 *
 * 覆盖：
 *   1. clamp_split_ratio：默认口径 [0.1, 0.9] 与自定义上下限
 *   2. split_bounds 左右分栏：比例侧宽度、1 列分隔条、铺满主区、非零原点
 *   3. split_bounds 上下分栏：对称口径（1 行分隔条）
 *   4. 退化输入：长边不足 3 或另一维不为正时两侧给原点处零尺寸矩形
 * 反哺验收：examples/灵枢 的 tui_split_bounds / tui_clamp_nav_ratio 即本模块薄包装，
 * 项目侧行为等价性在 tests/ling_shu/test_lingshu_tui_pages.cpp 钉住。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/layout.h"

using namespace ui::terminal;

// ============================================================
// 1. 比例钳制
// ============================================================
DEBUG_TEST(terminal_layout, ratio_clamp) {
    DEBUG_EXPECT_TRUE(clamp_split_ratio(-1.0f) == kSplitRatioMin);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(0.0f) == kSplitRatioMin);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(0.35f) == 0.35f);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(5.0f) == kSplitRatioMax);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(kSplitRatioMin) == kSplitRatioMin);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(kSplitRatioMax) == kSplitRatioMax);
    // 与 split_panel 的比例口径一致（0.1 - 0.9）
    DEBUG_EXPECT_TRUE(kSplitRatioMin == 0.1f);
    DEBUG_EXPECT_TRUE(kSplitRatioMax == 0.9f);
    // 自定义上下限
    DEBUG_EXPECT_TRUE(clamp_split_ratio(0.2f, 0.3f, 0.6f) == 0.3f);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(0.5f, 0.3f, 0.6f) == 0.5f);
    DEBUG_EXPECT_TRUE(clamp_split_ratio(0.9f, 0.3f, 0.6f) == 0.6f);
}

// ============================================================
// 2. 左右分栏
// ============================================================
DEBUG_TEST(terminal_layout, split_left_right) {
    const rect area{0, 1, 80, 20};
    const SplitBounds s = split_bounds(area, 0.11f);
    DEBUG_EXPECT_EQ(0, s.first_.x);
    DEBUG_EXPECT_EQ(1, s.first_.y);
    DEBUG_EXPECT_EQ(8, s.first_.width);    // (int)(80 * 0.11) = 8
    DEBUG_EXPECT_EQ(20, s.first_.height);
    DEBUG_EXPECT_EQ(s.first_.x + s.first_.width + 1, s.second_.x);  // 1 列分隔条
    DEBUG_EXPECT_EQ(71, s.second_.width);  // 80 - 8 - 1
    DEBUG_EXPECT_EQ(20, s.second_.height);
    // 铺满主区：两块 + 分隔条 = 主区宽度
    DEBUG_EXPECT_EQ(80, s.first_.width + 1 + s.second_.width);

    // 比例越界先钳到 [0.1, 0.9] 再算分界
    const SplitBounds low = split_bounds(area, -5.0f);
    DEBUG_EXPECT_EQ(8, low.first_.width);   // 80 * 0.1
    DEBUG_EXPECT_EQ(71, low.second_.width);
    const SplitBounds high = split_bounds(area, 9.0f);
    DEBUG_EXPECT_EQ(72, high.first_.width);  // 80 * 0.9
    DEBUG_EXPECT_EQ(7, high.second_.width);

    // 非零原点保持坐标
    const SplitBounds origin = split_bounds(rect{10, 3, 40, 12}, 0.5f);
    DEBUG_EXPECT_EQ(10, origin.first_.x);
    DEBUG_EXPECT_EQ(3, origin.first_.y);
    DEBUG_EXPECT_EQ(20, origin.first_.width);   // (int)(40 * 0.5)
    DEBUG_EXPECT_EQ(31, origin.second_.x);      // 10 + 20 + 1
    DEBUG_EXPECT_EQ(19, origin.second_.width);  // 40 - 20 - 1
    DEBUG_EXPECT_EQ(12, origin.second_.height);
}

// ============================================================
// 3. 上下分栏（对称口径）
// ============================================================
DEBUG_TEST(terminal_layout, split_top_bottom) {
    const rect area{10, 3, 40, 20};
    const SplitBounds s =
        split_bounds(area, 0.5f, split_axis::top_bottom);
    DEBUG_EXPECT_EQ(10, s.first_.x);
    DEBUG_EXPECT_EQ(3, s.first_.y);
    DEBUG_EXPECT_EQ(40, s.first_.width);
    DEBUG_EXPECT_EQ(10, s.first_.height);   // (int)(20 * 0.5)
    DEBUG_EXPECT_EQ(s.first_.y + s.first_.height + 1, s.second_.y);  // 1 行分隔条
    DEBUG_EXPECT_EQ(9, s.second_.height);   // 20 - 10 - 1
    DEBUG_EXPECT_EQ(40, s.second_.width);
    DEBUG_EXPECT_EQ(20, s.first_.height + 1 + s.second_.height);

    // 比例越界同样先钳制
    const SplitBounds high = split_bounds(area, 9.0f, split_axis::top_bottom);
    DEBUG_EXPECT_EQ(18, high.first_.height);  // 20 * 0.9
    DEBUG_EXPECT_EQ(1, high.second_.height);  // 20 - 18 - 1
    const SplitBounds low = split_bounds(area, -1.0f, split_axis::top_bottom);
    DEBUG_EXPECT_EQ(2, low.first_.height);    // 20 * 0.1 = 2
    DEBUG_EXPECT_EQ(17, low.second_.height);
}

// ============================================================
// 4. 退化输入
// ============================================================
DEBUG_TEST(terminal_layout, split_degenerate) {
    // 左右分栏：宽度不足 3 或高度不为正，两侧给原点处零尺寸矩形
    const SplitBounds narrow = split_bounds(rect{0, 0, 2, 5}, 0.5f);
    DEBUG_EXPECT_EQ(0, narrow.first_.width);
    DEBUG_EXPECT_EQ(0, narrow.second_.width);
    DEBUG_EXPECT_EQ(0, narrow.first_.x);
    DEBUG_EXPECT_EQ(0, narrow.first_.y);
    const SplitBounds offset = split_bounds(rect{5, 7, 2, 5}, 0.5f);
    DEBUG_EXPECT_EQ(5, offset.first_.x);
    DEBUG_EXPECT_EQ(7, offset.first_.y);
    DEBUG_EXPECT_EQ(0, offset.first_.width);
    const SplitBounds flat = split_bounds(rect{0, 0, 0, 0}, 0.5f);
    DEBUG_EXPECT_EQ(0, flat.first_.width);
    const SplitBounds no_height = split_bounds(rect{3, 3, 40, 0}, 0.5f);
    DEBUG_EXPECT_EQ(0, no_height.first_.width);

    // 上下分栏：高度不足 3 或宽度不为正，同样退化
    const SplitBounds short_area = split_bounds(rect{0, 0, 40, 2},
                                                0.5f, split_axis::top_bottom);
    DEBUG_EXPECT_EQ(0, short_area.first_.height);
    DEBUG_EXPECT_EQ(0, short_area.second_.height);
    const SplitBounds no_width = split_bounds(rect{0, 0, 0, 20},
                                              0.5f, split_axis::top_bottom);
    DEBUG_EXPECT_EQ(0, no_width.first_.height);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
