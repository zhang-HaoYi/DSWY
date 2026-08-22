/**
 * @file test_ffmpeg_error.cpp
 * @brief FFmpeg错误处理测试
 */

#include <iostream>
#include "communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "message/print.hpp"

using namespace ffmpeg;

void test_error_handling() {
    print(MES::_inf, "========== 测试错误处理机制 ==========");
    
    FFmpegWrapper ffmpeg;
    
    // 测试1：文件不存在（使用execute直接测试）
    print(MES::_log, "\n测试1：文件不存在");
    auto result1 = ffmpeg.execute({"-i", "nonexistent.mp4", "output.avi"});
    print(MES::_inf, "退出码: " + std::to_string(result1.exit_code));
    print(MES::_inf, "成功状态: " + std::string(result1.success ? "true" : "false"));
    print(MES::_inf, "错误信息: " + result1.error_message);
    if (!result1.error_output.empty()) {
        size_t len = std::min(result1.error_output.length(), size_t(200));
        print(MES::_inf, "错误输出（前200字符）: " + result1.error_output.substr(0, len));
    }
    
    // 测试2：无效参数
    print(MES::_log, "\n测试2：无效参数");
    auto result2 = ffmpeg.execute({"-invalid_param"});
    print(MES::_inf, "退出码: " + std::to_string(result2.exit_code));
    print(MES::_inf, "成功状态: " + std::string(result2.success ? "true" : "false"));
    print(MES::_inf, "错误信息: " + result2.error_message);
    if (!result2.error_output.empty()) {
        size_t len = std::min(result2.error_output.length(), size_t(200));
        print(MES::_inf, "错误输出（前200字符）: " + result2.error_output.substr(0, len));
    }
    
    // 测试3：正常命令
    print(MES::_log, "\n测试3：正常命令（-version）");
    auto result3 = ffmpeg.execute({"-version"});
    print(MES::_inf, "退出码: " + std::to_string(result3.exit_code));
    print(MES::_inf, "成功状态: " + std::string(result3.success ? "true" : "false"));
    print(MES::_inf, "错误信息: " + result3.error_message);
    if (!result3.output.empty()) {
        size_t len = std::min(result3.output.length(), size_t(200));
        print(MES::_inf, "标准输出（前200字符）: " + result3.output.substr(0, len));
    }
    
    // 总结
    print(MES::_inf, "\n========== 测试总结 ==========");
    print(MES::_inf, "测试1（文件不存在）: " + std::string(result1.exit_code == 1 ? "✓ 正确返回退出码1" : "✗ 退出码错误"));
    print(MES::_inf, "测试2（无效参数）: " + std::string(result2.exit_code == 1 ? "✓ 正确返回退出码1" : "✗ 退出码错误"));
    print(MES::_inf, "测试3（正常命令）: " + std::string(result3.exit_code == 0 ? "✓ 正确返回退出码0" : "✗ 退出码错误"));
}

int main() {
    test_error_handling();
    return 0;
}
