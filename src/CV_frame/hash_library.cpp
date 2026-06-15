#include "CV_frame/image_hash/hash_library.h"
#include "CV_frame/image_hash/hash_algorithms.h"
#include "file/path.hpp"
#include "message/print.hpp"
#include <fstream>
#include <ctime>
#include <algorithm>
#include <numeric>

namespace CV::image_hash {

static std::string current_time_string() {
    std::time_t now = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", std::localtime(&now));
    return buf;
}

json to_json(const library_info& info) {
    json j;
    j["name"] = info.name;
    j["description"] = info.description;
    j["version"] = info.version;
    j["image_count"] = info.image_count;
    j["categories"] = info.categories;
    j["category_count"] = info.category_count;
    j["viewport"]["aspect_ratio"] = info.viewport.aspect_ratio;
    j["viewport"]["width"] = info.viewport.width;
    j["viewport"]["height"] = info.viewport.height;
    j["created_at"] = info.created_at;
    j["updated_at"] = info.updated_at;
    return j;
}

library_info from_json(const json& j) {
    library_info info;
    if (j.contains("name"))            info.name = j["name"].get<std::string>();
    if (j.contains("description"))     info.description = j["description"].get<std::string>();
    if (j.contains("version"))         info.version = j["version"].get<int>();
    if (j.contains("image_count"))     info.image_count = j["image_count"].get<size_t>();
    if (j.contains("categories"))      info.categories = j["categories"].get<std::vector<std::string>>();
    if (j.contains("category_count"))  info.category_count = j["category_count"].get<size_t>();
    if (j.contains("viewport")) {
        auto& v = j["viewport"];
        if (v.contains("aspect_ratio")) info.viewport.aspect_ratio = v["aspect_ratio"].get<std::string>();
        if (v.contains("width"))        info.viewport.width = v["width"].get<int>();
        if (v.contains("height"))       info.viewport.height = v["height"].get<int>();
    }
    if (j.contains("created_at")) info.created_at = j["created_at"].get<std::string>();
    if (j.contains("updated_at")) info.updated_at = j["updated_at"].get<std::string>();
    return info;
}

hash_library::hash_library(const std::string& name, const library_info& info)
    : db_(name) {
    lib_path_ = file::get_executable_path().parent_path() / "res" / "hash_data" / name;
    if (!fs::exists(lib_path_)) {
        fs::create_directories(lib_path_);
    }

    if (!info.name.empty()) {
        info_ = info;
        info_.name = name;
        info_.created_at = current_time_string();
        info_.updated_at = info_.created_at;
    } else {
        info_.name = name;
        load_info();
    }
}

bool hash_library::load_from_folder(const fs::path& folder_path, bool recursive) {
    if (!fs::exists(folder_path) || !fs::is_directory(folder_path)) {
        print(MES::_err, "[image_hash] 无效文件夹: " + folder_path.string());
        return false;
    }

    std::vector<std::pair<cv::Mat, uid::UID>> images;
    std::vector<std::pair<fs::path, uid::UID>> image_files;

    auto options = fs::directory_options::skip_permission_denied;

    if (recursive) {
        for (auto& entry : fs::recursive_directory_iterator(folder_path, options)) {
            if (!entry.is_regular_file()) continue;
            if (!is_image_file(entry.path())) continue;

            cv::Mat img = cv::imread(entry.path().string(), cv::IMREAD_COLOR);
            if (img.empty()) continue;

            uid::UID uid;
            uid.generate();
            images.push_back({img, uid});
            image_files.push_back({entry.path(), uid});
        }
    } else {
        for (auto& entry : fs::directory_iterator(folder_path, options)) {
            if (!entry.is_regular_file()) continue;
            if (!is_image_file(entry.path())) continue;

            cv::Mat img = cv::imread(entry.path().string(), cv::IMREAD_COLOR);
            if (img.empty()) continue;

            uid::UID uid;
            uid.generate();
            images.push_back({img, uid});
            image_files.push_back({entry.path(), uid});
        }
    }

    if (images.empty()) {
        print(MES::_err, "[image_hash] 文件夹中未找到图片: " + folder_path.string());
        return false;
    }

    db_.add_batch(images);

    auto images_dir = lib_path_ / "images";
    if (!fs::exists(images_dir)) {
        fs::create_directories(images_dir);
    }

    for (auto& [path, uid] : image_files) {
        auto dest = images_dir / (uid.get_uuid() + path.extension().string());
        fs::copy_file(path, dest, fs::copy_options::overwrite_existing);
    }

    std::set<std::string> cats;
    info_.image_count = db_.size();
    info_.category_count = cats.size();
    info_.categories.assign(cats.begin(), cats.end());
    info_.updated_at = current_time_string();

    save();
    print(MES::_inf, "[image_hash] 从文件夹加载 " + std::to_string(images.size()) +
          " 张图片到素材库 '" + info_.name + "'");
    return true;
}

bool hash_library::load() {
    load_info();
    db_.load();
    return true;
}

bool hash_library::save() const {
    if (!fs::exists(lib_path_)) {
        fs::create_directories(lib_path_);
    }
    const_cast<hash_library*>(this)->save_info();
    db_.save();
    return true;
}

uid::UID hash_library::add_image(const cv::Mat& image, const std::string& category) {
    uid::UID uid;
    uid.generate();
    db_.add(image, uid);

    if (!category.empty()) add_category(category);

    info_.image_count = db_.size();
    info_.updated_at = current_time_string();
    return uid;
}

uid::UID hash_library::add_image(const cv::Mat& image, uid::UID uid, const std::string& category) {
    db_.add(image, uid);

    if (!category.empty()) add_category(category);

    info_.image_count = db_.size();
    info_.updated_at = current_time_string();
    return uid;
}

void hash_library::add_images_from_folder(const fs::path& folder_path, bool recursive) {
    if (!fs::exists(folder_path) || !fs::is_directory(folder_path)) {
        print(MES::_err, "[image_hash] 无效文件夹: " + folder_path.string());
        return;
    }

    std::vector<std::pair<cv::Mat, uid::UID>> images;

    auto options = fs::directory_options::skip_permission_denied;

    if (recursive) {
        for (auto& entry : fs::recursive_directory_iterator(folder_path, options)) {
            if (!entry.is_regular_file()) continue;
            if (!is_image_file(entry.path())) continue;

            cv::Mat img = cv::imread(entry.path().string(), cv::IMREAD_COLOR);
            if (img.empty()) continue;

            uid::UID uid;
            uid.generate();
            images.push_back({img, uid});
        }
    } else {
        for (auto& entry : fs::directory_iterator(folder_path, options)) {
            if (!entry.is_regular_file()) continue;
            if (!is_image_file(entry.path())) continue;

            cv::Mat img = cv::imread(entry.path().string(), cv::IMREAD_COLOR);
            if (img.empty()) continue;

            uid::UID uid;
            uid.generate();
            images.push_back({img, uid});
        }
    }

    if (images.empty()) return;

    db_.add_batch(images);
    info_.image_count = db_.size();
    info_.updated_at = current_time_string();
}

std::vector<search_result> hash_library::search(
    const cv::Mat& image, double threshold) const {
    return db_.find_combined(image, threshold);
}

const library_info& hash_library::info() const {
    return info_;
}

void hash_library::set_viewport(int width, int height) {
    info_.viewport.width = width;
    info_.viewport.height = height;
    if (height > 0) {
        int g = std::gcd(width, height);
        info_.viewport.aspect_ratio = std::to_string(width / g) + ":" + std::to_string(height / g);
    }
    info_.updated_at = current_time_string();
}

void hash_library::add_category(const std::string& category) {
    if (std::find(info_.categories.begin(), info_.categories.end(), category)
        == info_.categories.end()) {
        info_.categories.push_back(category);
        info_.category_count = info_.categories.size();
    }
}

void hash_library::remove_category(const std::string& category) {
    info_.categories.erase(
        std::remove(info_.categories.begin(), info_.categories.end(), category),
        info_.categories.end());
    info_.category_count = info_.categories.size();
}

const hash_database& hash_library::database() const {
    return db_;
}

hash_database& hash_library::database() {
    return db_;
}

size_t hash_library::size() const {
    return db_.size();
}

const std::string& hash_library::name() const {
    return db_.name();
}

fs::path hash_library::path() const {
    return lib_path_;
}

void hash_library::load_info() {
    auto info_path = lib_path_ / "library_info.json";
    if (!fs::exists(info_path)) return;

    std::ifstream ifs(info_path);
    if (!ifs.is_open()) return;

    json j;
    ifs >> j;
    info_ = from_json(j);
}

void hash_library::save_info() const {
    auto info_path = lib_path_ / "library_info.json";
    std::ofstream ofs(info_path);
    if (!ofs.is_open()) return;
    ofs << to_json(info_).dump(4) << std::endl;
}

bool hash_library::is_image_file(const fs::path& path) {
    static const std::vector<std::string> exts = {
        ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".webp", ".tiff", ".tif"
    };
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return std::find(exts.begin(), exts.end(), ext) != exts.end();
}

} // namespace CV::image_hash
