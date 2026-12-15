#pragma once

/**
 * @file run_common.h
 * @brief 推理侧公共辅助声明（相机类型串、窗口标题/路径转码、模型扫描、后处理元数据填充、
 *        临时融合形态文件、框内深度中位数、编码与路径助手）
 */

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/models/model_manager.h"
#include "CV/camera/camera_base.h"
#include "message/print.hpp"

#include "app_config.h"

namespace app {

/// 相机类型转字符串
std::string camera_kind_to_string(CameraKind kind);
/// UTF-8 路径 -> 系统 ANSI 代码页（Windows；按 CP_ACP 解窄路径的边界用）
std::string path_utf8_to_acp(const std::string& utf8);
/// highgui 窗口标题 UTF-8 -> 系统 ANSI 代码页（Windows）
std::string win_title_to_ansi(const std::string& utf8);
/// 扫描可用模型（ModelManager::list_models，_best 优先）
std::vector<AI::neural_network::ModelManager::ModelInfo> scan_models();
/// 列出模型目录下的模型名（去重后的目录名）
std::vector<std::string> scan_model_names();
/// 从 config.json 读出的 NetworkConfig（detect_head params）直接填充 PostProcessConfig
void fill_postprocess_from_config(AI::neural_network::inference::PostProcessConfig& pcfg,
                                  const AI::neural_network::NetworkConfig& net_cfg);
/// 按 detect_head 的输入依赖顺序填充各尺度特征图尺寸
void fill_feature_map_sizes(AI::neural_network::inference::PostProcessConfig& pcfg,
                            const AI::neural_network::NetworkConfig& net_cfg);
/// 当前进程号（仅用于临时路径唯一化，跨平台取法）
long long current_process_id();
/// 进程内单调计数器（同一毫秒内多次调用也不重名）
unsigned long long next_temp_seq();
/// 检测框区域内深度中位数（保留 z > 0 的有效深度；无有效深度返回 false）
bool box_depth_median(const cv::Mat& depth,
                      int x1, int y1, int x2, int y2,
                      float& median_out);
/// 进程命令行/菜单文本（窄字节）-> UTF-8
std::string demo_ansi_to_utf8(const char* s);
/// UTF-8 字符串 -> 宽路径（Windows 中文路径安全）
std::filesystem::path v3_path_from_utf8(const std::string& utf8);
/// 宽路径 -> UTF-8（仅用于日志）
std::string v3_path_to_utf8(const std::filesystem::path& p);

// ==================== 临时融合形态文件（RAII） ====================

/// 官方直出 ONNX 经 T3 识别器还原后，要落一份「库内融合形态」临时文件再复用
/// engine->load 的既有校验路径。这里一次处理三个隐患：
/// 1) 文件名唯一化：pid + 系统时钟 + 进程内单调计数器，并放进独立临时子目录，
///    并发/重复运行不会互相覆盖；
/// 2) RAII 清理：析构时删除文件与子目录（正常/异常/早退路径统一走析构），
///    删除失败只告警不抛（不影响本次推理结论）；
/// 3) temp_directory_path 的 error_code 必须检查：取不到临时目录时给出明确
///    原因，绝不把空/无效路径交给 save_recognized_onnx。
class TempFusedOnnx {
public:
    TempFusedOnnx() = default;
    ~TempFusedOnnx() { cleanup(); }

    TempFusedOnnx(const TempFusedOnnx&) = delete;
    TempFusedOnnx& operator=(const TempFusedOnnx&) = delete;

    /// 创建唯一临时子目录并给出 <dir>/<model>_mylib_fused.onnx。
    /// @return false 表示临时目录不可用（err 写明原因），调用方走失败出口
    bool create(const std::string& model_name, std::string& out_path, std::string& err) {
        std::error_code tmp_ec;
        const auto tmp_root = std::filesystem::temp_directory_path(tmp_ec);
        if (tmp_ec) {
            err = "无法获取系统临时目录: " + tmp_ec.message();
            return false;
        }
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        const std::string tag = "mylib_yolov8_fused_" + std::to_string(current_process_id())
            + "_" + std::to_string(stamp) + "_" + std::to_string(next_temp_seq());
        std::error_code dir_ec;
        const auto dir = tmp_root / tag;
        std::filesystem::create_directories(dir, dir_ec);
        if (dir_ec) {
            err = "无法创建临时子目录 " + dir.string() + ": " + dir_ec.message();
            return false;
        }
        dir_ = dir;
        path_ = dir / (model_name + "_mylib_fused.onnx");
        out_path = path_.string();
        return true;
    }

private:
    void cleanup() {
        if (dir_.empty() && path_.empty()) return;
        std::error_code file_ec;
        if (!path_.empty()) std::filesystem::remove(path_, file_ec);
        if (file_ec) {
            LOG_WARN("临时融合形态文件清理失败（不影响本次推理）: {}（{}）",
                     path_.string(), file_ec.message());
        }
        // 子目录是本对象独占的唯一路径（pid + 时钟 + 进程内单调计数），因此用
        // remove_all 兜底：写盘失败可能留下半成品/旁路临时文件，单纯 remove(空目录)
        // 会因目录非空而失败、把垃圾留在 %TEMP%。成功/失败/早退路径都由本析构统一收尾。
        std::error_code dir_ec;
        if (!dir_.empty()) std::filesystem::remove_all(dir_, dir_ec);
        if (dir_ec) {
            LOG_WARN("临时融合形态子目录清理失败（不影响本次推理）: {}（{}）",
                     dir_.string(), dir_ec.message());
        }
        path_.clear();
        dir_.clear();
    }

    std::filesystem::path dir_;   // 唯一子目录
    std::filesystem::path path_;  // 融合形态临时文件
};

}  // namespace app
