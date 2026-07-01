#include "database.h"
#include <algorithm>
#include <ctime>

namespace mycloud {

Database::Database() = default;

Database::~Database() = default;

bool Database::initialize(const std::string& db_path) {
    db_path_ = db_path;
    initialized_ = true;
    
    // 如果是内存数据库，直接返回
    if (db_path == ":memory:") {
        return true;
    }
    
    // TODO: 实现磁盘持久化
    return true;
}

uint64_t Database::insert_file(const FileMetadata& file) {
    FileMetadata new_file = file;
    new_file.id = next_file_id_++;
    
    files_[new_file.id] = new_file;
    file_path_index_[new_file.path] = new_file.id;
    directory_index_[new_file.parent_id].push_back(new_file.id);
    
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
    
    // 更新路径索引
    if (it->second.path != file.path) {
        file_path_index_.erase(it->second.path);
        file_path_index_[file.path] = file.id;
    }
    
    files_[file.id] = file;
    return true;
}

bool Database::delete_file(uint64_t id) {
    auto it = files_.find(id);
    if (it == files_.end()) {
        return false;
    }
    
    // 删除路径索引
    file_path_index_.erase(it->second.path);
    
    // 删除目录索引
    auto& children = directory_index_[it->second.parent_id];
    children.erase(std::remove(children.begin(), children.end(), id), children.end());
    
    // 删除文件
    files_.erase(it);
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
    return true;
}

bool Database::delete_user(uint64_t id) {
    auto it = users_.find(id);
    if (it == users_.end()) {
        return false;
    }
    users_.erase(it);
    return true;
}

uint64_t Database::insert_share(const Share& share) {
    Share new_share = share;
    new_share.id = next_share_id_++;
    shares_[new_share.id] = new_share;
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
    return true;
}

bool Database::delete_share(uint64_t id) {
    auto it = shares_.find(id);
    if (it == shares_.end()) {
        return false;
    }
    shares_.erase(it);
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