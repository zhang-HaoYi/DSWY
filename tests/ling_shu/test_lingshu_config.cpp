/// @file test_lingshu_config.cpp
/// @brief 灵枢 config.json 读写单元测试（debug::test 框架，T9 口径）
///
/// 覆盖 T9 质量门的 config 口径（推翻 T4 缺省不生成 + 键白名单归一）：
/// - 三档优先级 resolve_port（--port > config.json > 默认 8765）
/// - load_config 只读不写；自动生成分离到 ensure_default_config（首次运行口径）
/// - ensure_default_config：缺文件生成默认内容；已有文件（哪怕损坏）不重写
/// - models/models_dir 同义互认；models_dir 优先；双键同现以 models_dir 为准
/// - 键白名单：未知键报错、models 别名归一、models_dir 正常写入
/// - 损坏 JSON 回默认不崩（C10）
/// - 原子写后可读回、既有其他键保留、非法 port 写入被拒
/// - UTF-8 中文路径 models_dir 键 round-trip（path_text.h 通道）
///
/// C10：本 TU 不包含任何 JSON 头（JSON 细节封装在 lingshu_config.cpp 内）。
/// 测试目录用 temp_directory_path 下的独立目录，不污染 exe 目录与仓库树。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "config/lingshu_config.h"
#include "config/path_text.h"

namespace fs = std::filesystem;

namespace {

// 清空并重建独立临时目录（每次用例从干净状态开始）
fs::path make_test_dir() {
    const fs::path dir = fs::temp_directory_path() / "lingshu_config_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 清空并重建带中文名的独立临时目录（UTF-8 路径用例）
fs::path make_chinese_test_dir() {
    const fs::path dir =
        fs::temp_directory_path() / lingshu::path_from_utf8("lingshu_config_test_灵枢中文目录");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 直接写文本文件（用于构造损坏的 config.json）
void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

// 三档优先级：cli_port > 0 直接生效（档 1）；否则用 config 值（档 2）；
// config 未取到文件时其默认 8765 生效（档 3）；cli_port <= 0 一律不进档 1。
DEBUG_TEST(lingshu_config, resolve_port_three_tiers) {
    lingshu::LingshuConfig from_file;
    from_file.port = 8766;
    DEBUG_EXPECT_EQ(lingshu::resolve_port(9099, from_file), 9099);
    DEBUG_EXPECT_EQ(lingshu::resolve_port(0, from_file), 8766);

    const lingshu::LingshuConfig defaults;
    DEBUG_EXPECT_EQ(defaults.port, 8765);
    DEBUG_EXPECT_EQ(lingshu::resolve_port(0, defaults), 8765);
    DEBUG_EXPECT_EQ(lingshu::resolve_port(-1, defaults), 8765);
}

// load_config 只读不写（T9 口径：自动生成不在 load 内）：缺文件回默认且不创建
DEBUG_TEST(lingshu_config, load_config_missing_file_keeps_defaults_and_creates_nothing) {
    const fs::path dir = make_test_dir();
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);

    DEBUG_EXPECT_TRUE(!fs::exists(lingshu::config_file_path(dir)));
    DEBUG_EXPECT_FALSE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 8765);
    DEBUG_EXPECT_EQ(cfg.models_dir, lingshu::to_utf8(dir / lingshu::path_from_utf8("models")));
    DEBUG_EXPECT_TRUE(!cfg.warnings.empty());
}

// T9 首次自动生成：缺文件时生成含 port 与 models_dir 默认值；已有文件不重写
DEBUG_TEST(lingshu_config, ensure_default_config_generates_once) {
    const fs::path dir = make_test_dir();
    std::string error;

    // 缺文件：生成成功且内容为默认值（port 8765 + models_dir exe 旁 models）
    DEBUG_EXPECT_TRUE(lingshu::ensure_default_config(dir, error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(fs::exists(lingshu::config_file_path(dir)));
    const lingshu::LingshuConfig generated = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(generated.from_file);
    DEBUG_EXPECT_EQ(generated.port, 8765);
    DEBUG_EXPECT_EQ(generated.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("models")));

    // 已有文件：ensure 不重写（改掉 port 再调，值保持不变）
    DEBUG_EXPECT_TRUE(
        lingshu::write_config_pairs(dir, {{"port", "9111"}}, error));
    DEBUG_EXPECT_TRUE(lingshu::ensure_default_config(dir, error));
    const lingshu::LingshuConfig kept = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(kept.port, 9111);
}

// T9 首次自动生成：已有文件哪怕损坏也不自动重写（修复语义只走 --set）
DEBUG_TEST(lingshu_config, ensure_default_config_never_overwrites_corrupted) {
    const fs::path dir = make_test_dir();
    const fs::path path = lingshu::config_file_path(dir);
    write_text(path, "{\"port\": 9999, truncated");

    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::ensure_default_config(dir, error));  // 文件存在即不重写
    DEBUG_EXPECT_TRUE(error.empty());

    // 损坏内容原样保留（load 回默认，但文件未被改写）
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_FALSE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 8765);
    bool kept = false;
    std::ifstream in(path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    kept = content.find("truncated") != std::string::npos;
    DEBUG_EXPECT_TRUE(kept);
}

// T9 键归一：models 与 models_dir 同义互认；models_dir 优先；双键同现以 models_dir 为准
DEBUG_TEST(lingshu_config, models_alias_normalization) {
    const fs::path dir = make_test_dir();
    std::string error;

    // 旧口径 models 键读取侧同义互认
    write_text(lingshu::config_file_path(dir), "{\"models\": \"legacy_models\"}");
    const lingshu::LingshuConfig via_models = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(via_models.from_file);
    DEBUG_EXPECT_EQ(via_models.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("legacy_models")));

    // 双键同现：models_dir 优先并记告警
    write_text(lingshu::config_file_path(dir),
               "{\"models\": \"legacy_models\", \"models_dir\": \"primary_models\"}");
    const lingshu::LingshuConfig both = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(both.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("primary_models")));
    bool dual_warned = false;
    for (const std::string& w : both.warnings) {
        if (w.find("models_dir") != std::string::npos) {
            dual_warned = true;
        }
    }
    DEBUG_EXPECT_TRUE(dual_warned);
}

// T9 键白名单：未知键报错退 1（不写文件）；models 别名归一写入为 models_dir
DEBUG_TEST(lingshu_config, write_rejects_unknown_key_and_normalizes_alias) {
    const fs::path dir = make_test_dir();
    std::string error;

    // 未知键：拒绝且不落盘
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"custom", "keep"}}, error));
    DEBUG_EXPECT_TRUE(error.find("models_dir") != std::string::npos);
    DEBUG_EXPECT_TRUE(!fs::exists(lingshu::config_file_path(dir)));

    // models 别名：写入侧归一为 models_dir（文件内不再出现 models 键）
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"models", "aliased"}}, error));
    DEBUG_EXPECT_TRUE(error.empty());
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("aliased")));
    {
        // 作用域内读完即关：Windows 上打开的句柄会阻塞后续原子写的 rename
        std::ifstream in(lingshu::config_file_path(dir), std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        DEBUG_EXPECT_TRUE(content.find("models_dir") != std::string::npos);
        DEBUG_EXPECT_TRUE(content.find("\"models\"") == std::string::npos);
    }

    // models_dir 正常写入
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"models_dir", "direct"}}, error));
    const lingshu::LingshuConfig direct = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(direct.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("direct")));
}

// 损坏 JSON 回默认不崩：截断 JSON / 根非对象 / 空文件都不抛异常，
// 一律回默认并记告警，且 load 过程不写任何文件。
DEBUG_TEST(lingshu_config, corrupted_json_falls_back_to_defaults) {
    const fs::path dir = make_test_dir();
    const fs::path path = lingshu::config_file_path(dir);

    write_text(path, "{\"port\": 8799, ");
    const lingshu::LingshuConfig truncated = lingshu::load_config(dir);
    DEBUG_EXPECT_FALSE(truncated.from_file);
    DEBUG_EXPECT_EQ(truncated.port, 8765);
    DEBUG_EXPECT_TRUE(!truncated.warnings.empty());

    write_text(path, "[1, 2, 3]");
    const lingshu::LingshuConfig non_object = lingshu::load_config(dir);
    DEBUG_EXPECT_FALSE(non_object.from_file);
    DEBUG_EXPECT_EQ(non_object.port, 8765);

    write_text(path, "");
    const lingshu::LingshuConfig empty_file = lingshu::load_config(dir);
    DEBUG_EXPECT_FALSE(empty_file.from_file);
    DEBUG_EXPECT_EQ(empty_file.port, 8765);
}

// 非法 port 值回默认并告警：越界（0 / 70000）与类型错（字符串）都不采纳
DEBUG_TEST(lingshu_config, invalid_port_falls_back_with_warning) {
    const fs::path dir = make_test_dir();
    const fs::path path = lingshu::config_file_path(dir);

    write_text(path, "{\"port\": 70000}");
    const lingshu::LingshuConfig out_of_range = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(out_of_range.port, 8765);
    bool warned = false;
    for (const std::string& w : out_of_range.warnings) {
        if (w.find("port") != std::string::npos) {
            warned = true;
        }
    }
    DEBUG_EXPECT_TRUE(warned);

    write_text(path, "{\"port\": \"8799\"}");
    const lingshu::LingshuConfig wrong_type = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(wrong_type.port, 8765);
}

// 原子写后可读回：写入落盘、不留 .tmp、读回一致；二次写入合并且既有键原样保留
DEBUG_TEST(lingshu_config, atomic_write_roundtrip_and_merge) {
    const fs::path dir = make_test_dir();
    std::string error;

    const bool ok = lingshu::write_config_pairs(
        dir, {{"port", "9042"}, {"models_dir", "models"}}, error);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(error.empty());
    const std::string tmp_path = lingshu::config_file_path(dir).string() + ".tmp";
    DEBUG_EXPECT_TRUE(!fs::exists(fs::path(tmp_path)));

    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 9042);
    DEBUG_EXPECT_EQ(cfg.models_dir, lingshu::to_utf8(dir / lingshu::path_from_utf8("models")));

    // 二次写入：改 port 不丢 models_dir；未知键写入侧已被白名单拒绝（T9），
    // 读取侧对文件里既有的未知键仍只告警不报错（扩展位）
    const bool ok2 = lingshu::write_config_pairs(dir, {{"port", "9043"}}, error);
    DEBUG_EXPECT_TRUE(ok2);
    const lingshu::LingshuConfig cfg2 = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(cfg2.port, 9043);
    DEBUG_EXPECT_EQ(cfg2.models_dir, lingshu::to_utf8(dir / lingshu::path_from_utf8("models")));
}

// 写入侧把关：非法 port（0 / 70000 / 非整数）与空键被拒且原文件不被破坏
DEBUG_TEST(lingshu_config, write_rejects_invalid_port) {
    const fs::path dir = make_test_dir();
    std::string error;

    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"port", "9044"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"port", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"port", "70000"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"port", "abc"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"", "x"}}, error));

    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 9044);
}

// UTF-8 中文路径：目录本体为中文、models_dir 键中文相对路径，写读 round-trip 不丢字
DEBUG_TEST(lingshu_config, utf8_chinese_models_path) {
    const fs::path dir = make_chinese_test_dir();
    DEBUG_EXPECT_TRUE(fs::exists(dir));

    std::string error;
    DEBUG_EXPECT_TRUE(
        lingshu::write_config_pairs(dir, {{"models_dir", "模型库/中文模型"}}, error));
    DEBUG_EXPECT_TRUE(error.empty());

    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("模型库/中文模型")));

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// T3 llama_backend：五值白名单往返、未知值拒绝、默认 auto、ensure_default_config 生成。
DEBUG_TEST(lingshu_config, llama_backend_write_roundtrip_and_validate) {
    const fs::path dir = make_test_dir();
    std::string error;
    const char* const values[] = {"auto", "cuda", "rocm", "vk", "cpu"};
    for (const char* value : values) {
        std::string validate_error;
        DEBUG_EXPECT_TRUE(lingshu::validate_config_value("llama_backend", value, validate_error));
        DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"llama_backend", value}}, error));
        const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
        DEBUG_EXPECT_TRUE(cfg.from_file);
        DEBUG_EXPECT_EQ(cfg.llama_backend, std::string(value));
    }
    // 未知值：校验拒绝、写入侧也拒绝（不落盘）
    std::string bad_error;
    DEBUG_EXPECT_FALSE(lingshu::validate_config_value("llama_backend", "metal", bad_error));
    DEBUG_EXPECT_FALSE(bad_error.empty());
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"llama_backend", "metal"}}, error));
    const lingshu::LingshuConfig kept = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(kept.llama_backend, std::string("cpu"));
}

DEBUG_TEST(lingshu_config, llama_backend_default_and_generated) {
    const fs::path dir = make_test_dir();
    const lingshu::LingshuConfig defaults;
    DEBUG_EXPECT_EQ(defaults.llama_backend, std::string("auto"));

    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::ensure_default_config(dir, error));
    const lingshu::LingshuConfig generated = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(generated.llama_backend, std::string("auto"));
    // 文件里确有该键，且损坏值回默认 auto 并告警
    write_text(lingshu::config_file_path(dir), "{\"llama_backend\": \"metal\"}");
    const lingshu::LingshuConfig invalid = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(invalid.llama_backend, std::string("auto"));
    bool warned = false;
    for (const std::string& warning : invalid.warnings) {
        if (warning.find("llama_backend") != std::string::npos) {
            warned = true;
        }
    }
    DEBUG_EXPECT_TRUE(warned);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
