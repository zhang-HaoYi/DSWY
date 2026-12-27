#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <vector>
#include <string>
#include <filesystem>
#include <nlohmann/json.hpp>
#include "hash_database.h"
#include "hash_types.h"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace CV::hash {

    struct LibraryInfo {
        std::string name;
        std::string description;
        int version = 1;
        size_t image_count = 0;
        std::vector<std::string> categories;
        size_t category_count = 0;
        struct {
            std::string aspect_ratio;
            int width = 0;
            int height = 0;
        } viewport;
        std::string created_at;
        std::string updated_at;
    };

    class DSWY_API HashLibrary {
    public:
        explicit HashLibrary(const std::string& name, const LibraryInfo& info = {});

        bool load_from_folder(const fs::path& folder_path, bool recursive = true);
        bool load();
        bool save() const;

        uid::UID add_image(const cv::Mat& image, const std::string& category = "");
        uid::UID add_image(const cv::Mat& image, uid::UID uid, const std::string& category = "");
        void add_images_from_folder(const fs::path& folder_path, bool recursive = true);

        std::vector<SearchResult> search(const cv::Mat& image,
            double threshold = 0.85) const;

        const LibraryInfo& info() const;
        void set_viewport(int width, int height);
        void add_category(const std::string& category);
        void remove_category(const std::string& category);

        const HashDatabase& database() const;
        HashDatabase& database();

        size_t size() const;
        const std::string& name() const;
        fs::path path() const;

    private:
        LibraryInfo info_;
        HashDatabase db_;
        fs::path lib_path_;

        void load_info();
        void save_info() const;
        uid::UID import_image_file(const fs::path& file_path);
        static bool is_image_file(const fs::path& path);
    };

    json to_json(const LibraryInfo& info);
    LibraryInfo from_json(const json& j);

} // namespace CV::hash
