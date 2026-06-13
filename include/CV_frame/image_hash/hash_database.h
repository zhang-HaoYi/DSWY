#pragma once

#include <vector>
#include <unordered_map>
#include <filesystem>
#include <string>
#include <opencv2/opencv.hpp>
#include "hash_types.h"
#include "../../thread/pool.hpp"

namespace fs = std::filesystem;

namespace CV::image_hash {

    class hash_database {
    public:
        explicit hash_database(const std::string& name = "default");
        ~hash_database() = default;

        hash_database(const hash_database&) = default;
        hash_database& operator=(const hash_database&) = default;
        hash_database(hash_database&&) = default;
        hash_database& operator=(hash_database&&) = default;

        uid::UID add(const cv::Mat& image);
        uid::UID add(const cv::Mat& image, uid::UID uid);
        void add_batch(const std::vector<std::pair<cv::Mat, uid::UID>>& images);

        std::vector<search_result> find_exact(hash_value hash, hash_type type) const;
        std::vector<search_result> find_similar(
            const cv::Mat& image, int threshold = 5,
            hash_type type = hash_type::perceptual) const;
        std::vector<search_result> find_combined(
            const cv::Mat& image, double threshold = 0.85) const;

        void remove(uid::UID uid);

        void save() const;
        void load();

        size_t size() const;
        const std::string& name() const;

    private:
        std::string name_;
        std::vector<hash_entry> entries_;
        std::unordered_map<hash_value, std::vector<size_t>> index_[4];
        fs::path db_path_;

        void rebuild_index();
        void save_binary(const fs::path& path) const;
        void load_binary(const fs::path& path);
    };

} // namespace CV::image_hash
