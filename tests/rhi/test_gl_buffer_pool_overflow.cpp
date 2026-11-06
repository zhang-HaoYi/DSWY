// test_gl_buffer_pool_overflow.cpp —— GL 显存缓冲池「溢出模式」状态机单元测试
//
// 回归背景（2026-11-01 GL 显存假告警）：
//   monitor 在无当前 GL 上下文的推理线程上采样时 glGetIntegerv(NVX) 为空操作，
//   avail 保持 0 被旧实现误读为「可用=0」⇒ used=total ⇒ 恰好 100% ⇒ 进溢出模式；
//   下次真实采样又回落 ⇒ 85/80 滞回被采样失败脉冲自激振荡。实测当时 GL 上下文
//   在 RTX 5060、NVX 专用容量 8151MB / 已用 ~33%，告警却报 100%——纯假告警。
//
// 本文件锁死状态机语义（gl_buffer_pool::next_overflow_state + update_overflow_state）：
//   · 采样失败（pct<0）永不改变状态（既不进也不出）
//   · 未激活：>=85 进入，<85 保持；激活中：<80 退出，80..84 滞回带保持
// 纯逻辑用例不需要 GL 上下文/显卡（无真空跑问题，全部为真实覆盖）。
//
// 用例：
//   1. enter_at_threshold            —— 84 不进 / 85 进
//   2. hysteresis_band               —— 激活中 80..84 保持，79 退出
//   3. sample_failure_never_flips    —— pct=-1 在两种状态下都保持
//   4. no_oscillation_under_failures —— 失败与真实采样交替序列不误进/不误出
//   5. scripted_update_path          —— 经 update_overflow_state 驱动完整事故序列：
//      100% 进入 → 失败脉冲不退出 → 真实 33% 回落退出 → 失败脉冲不重进

#include <debug/test.hpp>
#include "message/print.hpp"
#include "rhi/opengl/gl_buffer_pool.h"

#include <deque>
#include <vector>

namespace {

using rhi::opengl::gl_buffer_pool;

// 脚本化驱动池：覆写 vram_usage_pct 按脚本吐使用率（脚本耗尽后重复最后一个值），
// 经 update_overflow_state（protected，公有化转发）驱动真实状态机路径。
// 不触发任何 GL 调用（acquire/retire 均不进入），无上下文也能真跑。
class scripted_pool : public gl_buffer_pool {
public:
    void step() { update_overflow_state(); }  // 提升 protected
    bool overflow() const { return m_overflow_active; }
    void feed(std::vector<int> seq) { script_.assign(seq.begin(), seq.end()); }

protected:
    int vram_usage_pct() override {
        if (script_.empty()) return last_;
        last_ = script_.front();
        script_.pop_front();
        return last_;
    }

private:
    std::deque<int> script_;
    int last_ = -1;
};

} // namespace

// 用例1：阈值边界——84 不进入，85 进入
DEBUG_TEST(gl_pool_overflow, enter_at_threshold) {
    DEBUG_EXPECT_TRUE(!gl_buffer_pool::next_overflow_state(false, 84));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(false, 85));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(false, 100));
}

// 用例2：滞回带——激活中 100/85/84/80 保持，79 退出
DEBUG_TEST(gl_pool_overflow, hysteresis_band) {
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(true, 100));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(true, 85));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(true, 84));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(true, 80));   // 带内保持
    DEBUG_EXPECT_TRUE(!gl_buffer_pool::next_overflow_state(true, 79));  // <80 退出
}

// 用例3：采样失败（pct=-1）中性——两种状态下均不翻转
DEBUG_TEST(gl_pool_overflow, sample_failure_never_flips) {
    DEBUG_EXPECT_TRUE(!gl_buffer_pool::next_overflow_state(false, -1));
    DEBUG_EXPECT_TRUE(gl_buffer_pool::next_overflow_state(true, -1));
}

// 用例4：失败与真实采样交替——失败脉冲不得驱动进出（回归自激振荡）
DEBUG_TEST(gl_pool_overflow, no_oscillation_under_failures) {
    // 未激活起点：{失败, 82, 失败, 50, 失败, 79, 失败, 84} 折叠，全程不得进入
    //（旧事故链里失败被伪装成 100% ⇒ 此处会误进；现在失败必须中性）
    bool active = false;
    for (int pct : {-1, 82, -1, 50, -1, 79, -1, 84}) {
        active = gl_buffer_pool::next_overflow_state(active, pct);
        DEBUG_EXPECT_TRUE(!active);
    }
    // 激活起点：{82, 失败, 80, 失败, 85} 期间保持；只有 <80 的真实采样才退出
    active = true;
    for (int pct : {82, -1, 80, -1, 85}) {
        active = gl_buffer_pool::next_overflow_state(active, pct);
        DEBUG_EXPECT_TRUE(active);
    }
    active = gl_buffer_pool::next_overflow_state(active, 79);
    DEBUG_EXPECT_TRUE(!active);
    // 退出后失败脉冲（-1）不得再次进入
    DEBUG_EXPECT_TRUE(!gl_buffer_pool::next_overflow_state(false, -1));
}

// 用例5：经 update_overflow_state 的完整路径——事故序列复刻
DEBUG_TEST(gl_pool_overflow, scripted_update_path) {
    scripted_pool p;

    // ① 100%：进入（真实 100% 本就该进；进的路径与旧行为一致）
    p.feed({100});
    p.step();
    DEBUG_EXPECT_TRUE(p.overflow());

    // ② 采样失败脉冲 ×3：保持激活（不退出、不振荡翻转）
    p.feed({-1, -1, -1});
    p.step(); p.step(); p.step();
    DEBUG_EXPECT_TRUE(p.overflow());

    // ③ 真实 33%（事故机实测水位）：回落退出
    p.feed({33});
    p.step();
    DEBUG_EXPECT_TRUE(!p.overflow());

    // ④ 失败脉冲：不重新进入
    p.feed({-1, -1});
    p.step(); p.step();
    DEBUG_EXPECT_TRUE(!p.overflow());

    // ⑤ 滞回带 84 不进入；85 才进入
    p.feed({84});
    p.step();
    DEBUG_EXPECT_TRUE(!p.overflow());
    p.feed({85});
    p.step();
    DEBUG_EXPECT_TRUE(p.overflow());
}

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== GL 缓冲池溢出模式状态机测试 ===");
    return debug::test::run_all_tests(config);
}
