#include "database.h"
#include "message/api/message_api.h"
#include <algorithm>
#include <ctime>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace mycloud {

Database::Database() = default;

Database::~Database() {
    save_to_disk();
}

bool Database::initialize(const std::string& db_path) {
    db_path_ = db_path;
    initialized_ = true;

    if (db_path == ":memory:") {
        return true;
    }

    load_from_disk();
    rebuild_indexes();
    return true;
}

void Database::rebuild_indexes() {
    file_path_index_.clear();
    directory_index_.clear();

    for (const auto& [id, file] : files_) {
        file_path_index_[file.path] = id;
        directory_index_[file.parent_id].push_back(id);
    }
}

void Database::save_to_disk() {
    if (db_path_.empty() || db_path_ == ":memory:") return;

    json j;
    j["next_file_id"] = next_file_id_;
    j["next_user_id"] = next_user_id_;
    j["next_share_id"] = next_share_id_;

    json files_json = json::array();
    for (const auto& [id, f] : files_) {
        files_json.push_back({
            {"id", f.id},
            {"path", f.path},
            {"name", f.name},
            {"size", f.size},
            {"type", static_cast<uint32_t>(f.type)},
            {"created_time", f.created_time},
            {"modified_time", f.modified_time},
            {"parent_id", f.parent_id},
            {"hash", f.hash}
        });
    }
    j["files"] = files_json;

    json users_json = json::array();
    for (const auto& [id, u] : users_) {
        users_json.push_back({
            {"id", u.id},
            {"username", u.username},
            {"password_hash", u.password_hash},
            {"salt", u.salt},
            {"permission", u.permission},
            {"created_time", u.created_time}
        });
    }
    j["users"] = users_json;

    json shares_json = json::array();
    for (const auto& [id, s] : shares_) {
        shares_json.push_back({
            {"id", s.id},
            {"file_id", s.file_id},
            {"user_id", s.user_id},
            {"share_code", s.share_code},
            {"permission", s.permission},
            {"expire_time", s.expire_time},
            {"created_time", s.created_time}
        });
    }
    j["shares"] = shares_json;

    std::ofstream file(db_path_);
    if (file.is_open()) {
        file << j.dump(2);
        LOG_INFO("数据库已保存: {} ({} 个文件)", db_path_, files_.size());
    }
}

void Database::load_from_disk() {
    if (db_path_.empty() || db_path_ == ":memory:") return;

    std::ifstream file(db_path_);
    if (!file.is_open()) {
        LOG_INFO("数据库文件不存在，创建新数据库: {}", db_path_);
        return;
    }

    try {
        json j;
        file >> j;

        next_file_id_ = j.value("next_file_id", 1);
        next_user_id_ = j.value("next_user_id", 1);
        next_share_id_ = j.value("next_share_id", 1);

        files_.clear();
        for (const auto& f : j["files"]) {
            FileMetadata file;
            file.id = f["id"];
            file.path = f["path"];
            file.name = f["name"];
            file.size = f["size"];
            file.type = static_cast<FileType>(f["type"].get<uint32_t>());
            file.created_time = f["created_time"];
            file.modified_time = f["modified_time"];
            file.parent_id = f["parent_id"];
            file.hash = f.value("hash", "");
            files_[file.id] = file;
        }

        users_.clear();
        for (const auto& u : j["users"]) {
            User user;
            user.id = u["id"];
            user.username = u["username"];
            user.password_hash = u.value("password_hash", "");
            user.salt = u.value("salt", "");
            user.permission = u.value("permission", 0);
            user.created_time = u.value("created_time", 0);
            users_[user.id] = user;
        }

        shares_.clear();
        for (const auto& s : j["shares"]) {
            Share share;
            share.id = s["id"];
            share.file_id = s["file_id"];
            share.user_id = s["user_id"];
            share.share_code = s.value("share_code", "");
            share.permission = s.value("permission", 0);
            share.expire_time = s.value("expire_time", 0);
            share.created_time = s.value("created_time", 0);
            shares_[share.id] = share;
        }

        LOG_INFO("数据库已加载: {} ({} 个文件)", db_path_, files_.size());
    } catch (const std::exception& e) {
        LOG_ERROR("数据库加载失败: {}", e.what());
    }
}

uint64_t Database::insert_file(const FileMetadata& file) {
    FileMetadata new_file = file;
    new_file.id = next_file_id_++;

    files_[new_file.id] = new_file;
    file_path_index_[new_file.path] = new_file.id;
    directory_index_[new_file.parent_id].push_back(new_file.id);

    save_to_disk();
    return new_file.id;
}

std::optional<FileMetadata> Database::get_file(uint64_t id) {
    auto it = files_.find(id);
    if (it != files_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<FileMetadata> Database::get_file_by_path(const std::string& path) {
    auto it = file_path_index_.find(path);
    if (it != file_path_index_.end()) {
        return get_file(it->second);
    }
    return std::nullopt;
}

bool Database::update_file(const FileMetadata& file) {
    auto it = files_.find(file.id);
    if (it == files_.end()) {
        return false;
    }

    if (it->second.path != file.path) {
        file_path_index_.erase(it->second.path);
        file_path_index_[file.path] = file.id;
    }

    if (it->second.parent_id != file.parent_id) {
        auto& old_children = directory_index_[it->second.parent_id];
        old_children.erase(std::remove(old_children.begin(), old_children.end(), file.id), old_children.end());
        directory_index_[file.parent_id].push_back(file.id);
    }

    files_[file.id] = file;
    save_to_disk();
    return true;
}

bool Database::delete_file(uint64_t id) {
    auto it = files_.find(id);
    if (it == files_.end()) {
        return false;
    }

    file_path_index_.erase(it->second.path);

    auto& children = directory_index_[it->second.parent_id];
    children.erase(std::remove(children.begin(), children.end(), id), children.end());

    files_.erase(it);
    save_to_disk();
    return true;
}

std::vector<FileMetadata> Database::list_directory(uint64_t parent_id) {
    std::vector<FileMetadata> result;
    auto it = directory_index_.find(parent_id);
    if (it != directory_index_.end()) {
        for (uint64_t id : it->second) {
            auto file = get_file(id);
            if (file.has_value()) {
                result.push_back(*file);
            }
        }
    }
    return result;
}

std::vector<FileMetadata> Database::list_directory_by_path(const std::string& path) {
    auto dir = get_file_by_path(path);
    if (dir.has_value() && dir->type == FileType::DIRECTORY) {
        return list_directory(dir->id);
    }
    return {};
}

uint64_t Database::insert_user(const User& user) {
    User new_user = user;
    new_user.id = next_user_id_++;
    users_[new_user.id] = new_user;
    save_to_disk();
    return new_user.id;
}

std::optional<User> Database::get_user(uint64_t id) {
    auto it = users_.find(id);
    if (it != users_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<User> Database::get_user_by_username(const std::string& username) {
    for (const auto& [id, user] : users_) {
        if (user.username == username) {
            return user;
        }
    }
    return std::nullopt;
}

bool Database::update_user(const User& user) {
    auto it = users_.find(user.id);
    if (it == users_.end()) {
        return false;
    }
    users_[user.id] = user;
    save_to_disk();
    return true;
}

bool Database::delete_user(uint64_t id) {
    auto it = users_.find(id);
    if (it == users_.end()) {
        return false;
    }
    users_.erase(it);
    save_to_disk();
    return true;
}

uint64_t Database::insert_share(const Share& share) {
    Share new_share = share;
    new_share.id = next_share_id_++;
    shares_[new_share.id] = new_share;
    save_to_disk();
    return new_share.id;
}

std::optional<Share> Database::get_share(uint64_t id) {
    auto it = shares_.find(id);
    if (it != shares_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<Share> Database::get_share_by_code(const std::string& code) {
    for (const auto& [id, share] : shares_) {
        if (share.share_code == code) {
            return share;
        }
    }
    return std::nullopt;
}

bool Database::update_share(const Share& share) {
    auto it = shares_.find(share.id);
    if (it == shares_.end()) {
        return false;
    }
    shares_[share.id] = share;
    save_to_disk();
    return true;
}

bool Database::delete_share(uint64_t id) {
    auto it = shares_.find(id);
    if (it == shares_.end()) {
        return false;
    }
    shares_.erase(it);
    save_to_disk();
    return true;
}

uint64_t Database::get_file_count() {
    return files_.size();
}

uint64_t Database::get_total_size() {
    uint64_t total = 0;
    for (const auto& [id, file] : files_) {
        if (file.type == FileType::FILE) {
            total += file.size;
        }
    }
    return total;
}

} // namespace mycloud