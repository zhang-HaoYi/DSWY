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
#include <unordered_map>
#include <filesystem>
#include <string>
#include <opencv2/opencv.hpp>
#include "hash_types.h"
#include "../../thread/pool.hpp"

namespace fs = std::filesystem;

namespace CV::hash {

    class DSWY_API HashDatabase {
    public:
        explicit HashDatabase(const std::string& name = "default");
        ~HashDatabase() = default;

        HashDatabase(const HashDatabase&) = default;
        HashDatabase& operator=(const HashDatabase&) = default;
        HashDatabase(HashDatabase&&) = default;
        HashDatabase& operator=(HashDatabase&&) = default;

        uid::UID add(const cv::Mat& image);
        uid::UID add(const cv::Mat& image, uid::UID uid);
        void add_batch(const std::vector<std::pair<cv::Mat, uid::UID>>& images);

        std::vector<SearchResult> find_exact(hash_value hash, hash_type type) const;
        std::vector<SearchResult> find_similar(
            const cv::Mat& image, int threshold = 5,
            hash_type type = hash_type::perceptual) const;
        std::vector<SearchResult> find_combined(
            const cv::Mat& image, double threshold = 0.85) const;

        void remove(uid::UID uid);

        void save() const;
        void load();

        size_t size() const;
        const std::string& name() const;

    private:
        std::string name_;
        std::vector<HashEntry> entries_;
        std::unordered_map<hash_value, std::vector<size_t>> index_[4];
        fs::path db_path_;

        void rebuild_index();
        void save_binary(const fs::path& path) const;
        void load_binary(const fs::path& path);
    };

} // namespace CV::hash
