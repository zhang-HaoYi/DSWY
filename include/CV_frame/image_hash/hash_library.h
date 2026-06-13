#pragma once

#include <vector>
#include <string>
#include <filesystem>
#include <nlohmann/json.hpp>
#include "hash_database.h"
#include "hash_types.h"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace CV::image_hash {

    struct library_info {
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

    class hash_library {
    public:
        explicit hash_library(const std::string& name, const library_info& info = {});

        bool load_from_folder(const fs::path& folder_path, bool recursive = true);
        bool load();
        bool save() const;

        uid::UID add_image(const cv::Mat& image, const std::string& category = "");
        uid::UID add_image(const cv::Mat& image, uid::UID uid, const std::string& category = "");
        void add_images_from_folder(const fs::path& folder_path, bool recursive = true);

        std::vector<search_result> search(const cv::Mat& image,
            double threshold = 0.85) const;

        const library_info& info() const;
        void set_viewport(int width, int height);
        void add_category(const std::string& category);
        void remove_category(const std::string& category);

        const hash_database& database() const;
        hash_database& database();

        size_t size() const;
        const std::string& name() const;
        fs::path path() const;

    private:
        library_info info_;
        hash_database db_;
        fs::path lib_path_;

        void load_info();
        void save_info() const;
        uid::UID import_image_file(const fs::path& file_path);
        static bool is_image_file(const fs::path& path);
    };

    json to_json(const library_info& info);
    library_info from_json(const json& j);

} // namespace CV::image_hash
