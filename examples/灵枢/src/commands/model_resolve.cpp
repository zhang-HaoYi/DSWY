/**
 * @file model_resolve.cpp
 * @brief 模型名 → 本地模型目录的唯一解析口径（三处调用方共用，见头文件语义 1–5）
 *
 * 该 TU 只依赖 config/path_text.h（UTF-8 ↔ path）、commands/model_inventory.h
 * （一层清单扫描）与 model_scope/model_scope_client.h（仓库相对路径规则），
 * 不引入 JSON、不依赖 MES，因此可被单元测试直接链接与断言。
 */

#include "commands/model_resolve.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "commands/model_inventory.h"
#include "config/path_text.h"
#include "model_scope/model_scope_client.h"

namespace fs = std::filesystem;

namespace lingshu {

fs::path resolve_model_dir(const std::string& models_dir_utf8, const std::string& model_name) {
    if (model_name.empty()) return fs::path();

    const fs::path root = path_from_utf8(models_dir_utf8);
    if (root.empty()) return fs::path();

    // 口径 1：models_dir + 仓库相对路径直连（单层 = 目录名，两层 = publisher/model）
    const std::string rel = ModelScopeClient::model_dir_name(model_name);
    if (rel.empty()) {
        // 畸形名（"."、".."、空段组合等，model_dir_name 判为空）视为无法解析：
        // 绝不能退化成 root，否则会把模型根目录本身当成某个模型目录去扫权重。
        return fs::path();
    }
    const fs::path direct = root / path_from_utf8(rel);
    std::error_code ec;
    if (fs::is_directory(direct, ec) && !ec) {
        return direct;
    }

    // 口径 2：只对「不含 '/' 的裸名」做清单兜底（两层目录按复合名或裸末段命中）；
    // 含 '/' 的输入若直连未命中，说明用户指的层级本身不存在，不做跨层猜测。
    if (model_name.find('/') == std::string::npos) {
        std::vector<InstalledModel> models;
        scan_installed_models(models_dir_utf8, models);
        for (const InstalledModel& model : models) {
            const std::string::size_type slash = model.name.find('/');
            const std::string bare =
                slash == std::string::npos ? model.name : model.name.substr(slash + 1);
            if (model.name == model_name || bare == model_name) {
                return path_from_utf8(model.dir_utf8);
            }
        }
    }

    // 口径 3：未命中返回候选路径（不返回空）——保持 resource_api 的 400 语义
    return direct;
}

}  // namespace lingshu
