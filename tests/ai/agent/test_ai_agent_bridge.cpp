// tests/ai/agent/test_ai_agent_bridge.cpp
// 桥接文件唯一性测试：json_value ↔ nlohmann 的转换只允许出现在
// src/AI/agent/tool_bridge.cpp（方案 §6 C16 约束的确定性断言落地）。
//
// 装置有效性：
//   - 源码根目录由 add_test 显式传参（${CMAKE_SOURCE_DIR}），不依赖 CWD；
//   - 测试进程内遍历 src/AI/agent/*.cpp 与 include/AI/agent/*.hpp，
//     读文件用二进制方式（UTF-8 中文注释安全，不做编码假设）；
//   - 目录不存在 / 文件数过少 / tool_bridge.cpp 未命中 json_value 都判 FAIL，
//     杜绝「扫了个空目录全绿」的假绿。

#include "debug/test.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

    // 源码根目录：main() 里从 argv[1] 捕获（add_test 传 ${CMAKE_SOURCE_DIR}）
    std::string g_source_root;

    // 二进制读整个文件（不去 BOM、不做编码转换：只做子串匹配）
    bool read_file_bytes(const std::filesystem::path& path, std::string& out) {
        std::ifstream stream(path, std::ios::binary);
        if (!stream.is_open()) return false;
        out.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        return true;
    }

    // 枚举目录下的一层 *.cpp / *.hpp 文件（按路径字典序，结果确定）
    std::vector<std::filesystem::path> list_sources(const std::filesystem::path& dir,
                                                    const std::string& extension) {
        std::vector<std::filesystem::path> files;
        if (!std::filesystem::exists(dir)) return files;
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() == extension) files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        return files;
    }

}  // namespace

// 测试 1：json_value 只出现在 tool_bridge.cpp；其余 agent 源码与头文件零命中
DEBUG_TEST(ai_agent_bridge, json_value_only_in_tool_bridge) {
    const std::filesystem::path root = g_source_root;
    DEBUG_ASSERT_FALSE(root.empty());

    const std::filesystem::path src_dir = root / "src" / "AI" / "agent";
    const std::filesystem::path include_dir = root / "include" / "AI" / "agent";
    DEBUG_ASSERT_TRUE(std::filesystem::exists(src_dir));
    DEBUG_ASSERT_TRUE(std::filesystem::exists(include_dir));

    const std::vector<std::filesystem::path> sources = list_sources(src_dir, ".cpp");
    const std::vector<std::filesystem::path> headers = list_sources(include_dir, ".hpp");

    // 目录内容前提：T1–T8 交付的 7 源 + 6 头必须在场（防扫空目录假绿）
    DEBUG_ASSERT_TRUE(sources.size() >= 7);
    DEBUG_ASSERT_TRUE(headers.size() >= 6);

    const std::filesystem::path bridge_file = src_dir / "tool_bridge.cpp";
    DEBUG_ASSERT_TRUE(std::filesystem::exists(bridge_file));

    std::size_t bridge_hits = 0;
    std::size_t scanned = 0;

    auto scan_one = [&scanned, &bridge_hits](const std::filesystem::path& path) {
        std::string content;
        DEBUG_ASSERT_TRUE(read_file_bytes(path, content));
        // 文件必须非空：读空 = 装置失效，不能当作「零命中」通过
        DEBUG_ASSERT_TRUE(!content.empty());
        ++scanned;
        if (path.filename() == "tool_bridge.cpp") {
            // 正向对照：桥接文件本身必须真的在做转换（防止关键词失效后测试空转）
            std::size_t at = content.find("json_value");
            while (at != std::string::npos) {
                ++bridge_hits;
                at = content.find("json_value", at + 1);
            }
            DEBUG_ASSERT_TRUE(bridge_hits > 0);
            return;
        }
        // 其余文件：json_value 零命中（含 include 与注释，C16 只允许桥接文件出现）
        DEBUG_ASSERT_TRUE(content.find("json_value") == std::string::npos);
    };

    for (const std::filesystem::path& path : sources) scan_one(path);
    for (const std::filesystem::path& path : headers) scan_one(path);

    // 至少扫过 13 个文件（7 源 + 6 头），确认遍历真的发生
    DEBUG_ASSERT_TRUE(scanned >= 13);
    DEBUG_ASSERT_TRUE(bridge_hits > 0);
}

int main(int argc, char** argv) {
    // 先取位置参数再 init：debug::test::init 会解析自己的 --debug_* 开关
    if (argc > 1 && argv[1] != nullptr) {
        g_source_root = argv[1];
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
