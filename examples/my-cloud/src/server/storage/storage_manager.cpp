#include "storage_manager.h"
#include "file/path.hpp"
#include "message/api/message_api.h"
#include <fstream>
#include <sstream>
#include <iomanip>
#include <functional>
#include <cstdio>

namespace mycloud {

StorageManager::StorageManager() = default;

StorageManager::~StorageManager() = default;

bool StorageManager::initialize(const std::string& storage_path) {
    storage_path_ = storage_path;

    file::mkdir(storage_path, true);
    file::mkdir(storage_path + "/files", true);
    file::mkdir(storage_path + "/metadata", true);

    database_ = std::make_unique<Database>();
    if (!database_->initialize(storage_path + "/metadata/mycloud.db")) {
        LOG_ERROR("数据库初始化失败: {}/metadata/mycloud.db", storage_path);
        return false;
    }

    FileMetadata root;
    root.name = "/";
    root.path = "/";
    root.type = FileType::DIRECTORY;
    root.parent_id = 0;
    database_->insert_file(root);

    LOG_INFO("存储管理器初始化完成: {}", storage_path);
    initialized_ = true;
    return true;
}

uint64_t StorageManager::upload_file(const std::string& path, const std::string& content) {
    if (!initialized_) return 0;
    
    // 计算文件哈希
    std::string hash = calculate_hash(content);
    
    // 检查文件是否已存在
    auto existing = database_->get_file_by_path(path);
    if (existing.has_value()) {
        // 更新文件内容
        std::string storage_path = get_storage_path(existing->id);
        std::ofstream file(storage_path);
        file << content;
        file.close();
        
        existing->size = content.size();
        existing->modified_time = std::time(nullptr);
        existing->hash = hash;
        database_->update_file(*existing);
        return existing->id;
    }
    
    // 创建新文件记录
    FileMetadata file;
    // 获取文件名
    size_t pos = path.find_last_of("/\\");
    if (pos != std::string::npos) {
        file.name = path.substr(pos + 1);
    } else {
        file.name = path;
    }
    file.path = path;
    file.size = content.size();
    file.type = FileType::FILE;
    file.created_time = std::time(nullptr);
    file.modified_time = std::time(nullptr);
    file.hash = hash;
    
    // 获取父目录ID
    std::string parent_path;
    pos = path.find_last_of("/\\");
    if (pos != std::string::npos) {
        parent_path = path.substr(0, pos);
    }
    if (parent_path.empty()) parent_path = "/";
    
    auto parent = database_->get_file_by_path(parent_path);
    if (parent.has_value()) {
        file.parent_id = parent->id;
    }
    
    uint64_t file_id = database_->insert_file(file);
    
    // 存储文件内容
    std::string storage_path = get_storage_path(file_id);
    std::ofstream file_stream(storage_path);
    file_stream << content;
    file_stream.close();
    
    return file_id;
}

uint64_t StorageManager::upload_file(const std::string& path, const std::vector<uint8_t>& data) {
    if (!initialized_) return 0;
    
    std::string content(data.begin(), data.end());
    return upload_file(path, content);
}

std::optional<std::string> StorageManager::download_file(uint64_t file_id) {
    if (!initialized_) return std::nullopt;
    
    auto file = database_->get_file(file_id);
    if (!file.has_value() || file->type != FileType::FILE) {
        return std::nullopt;
    }
    
    std::string storage_path = get_storage_path(file_id);
    std::ifstream file_stream(storage_path);
    if (!file_stream.is_open()) {
        return std::nullopt;
    }
    
    std::stringstream buffer;
    buffer << file_stream.rdbuf();
    return buffer.str();
}

std::optional<std::vector<uint8_t>> StorageManager::download_file_data(uint64_t file_id) {
    auto content = download_file(file_id);
    if (!content.has_value()) {
        return std::nullopt;
    }
    
    return std::vector<uint8_t>(content->begin(), content->end());
}

bool StorageManager::delete_file(uint64_t file_id) {
    if (!initialized_) return false;
    
    auto file = database_->get_file(file_id);
    if (!file.has_value()) {
        return false;
    }
    
    if (file->type == FileType::FILE) {
        std::string storage_path = get_storage_path(file_id);
        std::remove(storage_path.c_str());
        LOG_INFO("删除物理文件: {}", storage_path);
    }
    
    // 删除数据库记录
    return database_->delete_file(file_id);
}

bool StorageManager::create_directory(const std::string& path) {
    if (!initialized_) return false;
    
    // 检查目录是否已存在
    auto existing = database_->get_file_by_path(path);
    if (existing.has_value()) {
        return true;
    }
    
    // 创建目录记录
    FileMetadata dir;
    // 获取目录名
    size_t pos = path.find_last_of("/\\");
    if (pos != std::string::npos) {
        dir.name = path.substr(pos + 1);
    } else {
        dir.name = path;
    }
    dir.path = path;
    dir.type = FileType::DIRECTORY;
    dir.created_time = std::time(nullptr);
    dir.modified_time = std::time(nullptr);
    
    // 获取父目录ID
    std::string parent_path;
    pos = path.find_last_of("/\\");
    if (pos != std::string::npos) {
        parent_path = path.substr(0, pos);
    }
    if (parent_path.empty()) parent_path = "/";
    
    auto parent = database_->get_file_by_path(parent_path);
    if (parent.has_value()) {
        dir.parent_id = parent->id;
    }
    
    database_->insert_file(dir);
    return true;
}

std::vector<FileMetadata> StorageManager::list_directory(const std::string& path) {
    if (!initialized_) return {};
    
    auto dir = database_->get_file_by_path(path);
    if (!dir.has_value() || dir->type != FileType::DIRECTORY) {
        return {};
    }
    
    return database_->list_directory(dir->id);
}

std::optional<FileMetadata> StorageManager::get_file_info(uint64_t file_id) {
    if (!initialized_) return std::nullopt;
    return database_->get_file(file_id);
}

std::optional<FileMetadata> StorageManager::get_file_info_by_path(const std::string& path) {
    if (!initialized_) return std::nullopt;
    return database_->get_file_by_path(path);
}

uint64_t StorageManager::get_total_size() {
    if (!initialized_) return 0;
    return database_->get_total_size();
}

uint64_t StorageManager::get_file_count() {
    if (!initialized_) return 0;
    return database_->get_file_count();
}

std::string StorageManager::calculate_hash(const std::string& content) {
    std::hash<std::string> hasher;
    size_t hash_value = hasher(content);
    
    std::stringstream ss;
    ss << std::hex << std::setw(16) << std::setfill('0') << hash_value;
    
    return ss.str();
}

std::string StorageManager::calculate_hash(const std::vector<uint8_t>& data) {
    std::hash<std::string> hasher;
    std::string content(data.begin(), data.end());
    size_t hash_value = hasher(content);
    
    std::stringstream ss;
    ss << std::hex << std::setw(16) << std::setfill('0') << hash_value;
    
    return ss.str();
}

std::string StorageManager::get_storage_path(uint64_t file_id) {
    return storage_path_ + "/files/" + std::to_string(file_id);
}

} // namespace mycloud