// tests/ai/agent/test_ai_agent_main.cpp
// test_ai_agent 的统一测试入口：context / parser / loop 三个翻译单元的用例
// 经 debug::test 自动注册表汇总后一次性运行。
//
// 用法：
//   test_ai_agent                        # 全量
//   test_ai_agent --debug_filter=ai_agent_loop   # 按套件/用例过滤
#include "debug/test.hpp"

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
