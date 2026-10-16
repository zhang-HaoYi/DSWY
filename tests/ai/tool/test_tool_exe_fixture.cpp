// test_tool_exe_fixture.cpp
// exe 格式测试工具 fixture（编译为 main.exe，作为 res/tools/test_tool_exe 的入口）
// 协议：--requirements / --help / argv[1]=参数 JSON 文件路径（UTF-8）
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

// 整文件读入（二进制）
static std::string read_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    return std::string((std::istreambuf_iterator<char>(ifs)),
                       std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf(R"({"status":"error","error":"missing argument"})");
        return 1;
    }

    const std::string arg = argv[1];

    if (arg == "--requirements") {
        std::printf(R"({"dependencies":[],"resident":false})");
        return 0;
    }

    if (arg == "--help") {
        std::printf(R"({"name":"test_tool_exe","description":"exe format test tool","parameters":{"query":{"type":"string","description":"input query text"}}})");
        return 0;
    }

    // 执行模式：argv[1] 为参数 JSON 文件路径（UTF-8），原样透传
    std::string content = read_file(arg);
    if (content.empty() && !std::filesystem::exists(arg)) {
        std::printf(R"({"status":"error","error":"missing arg file"})");
        return 1;
    }

    std::printf(R"({"status":"success","data":{"received":%s}})", content.c_str());
    return 0;
}
