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

    if (auto r = file::mkdir(storage_path, true); !r.ok()) {
        LOG_ERROR("创建存储根目录失败: {}: {}", storage_path, r.error_string());
        return false;
    }
    if (auto r = file::mkdir(storage_path + "/files", true); !r.ok()) {
        LOG_ERROR("创建 files 目录失败: {}/files: {}", storage_path, r.error_string());
        return false;
    }
    if (auto r = file::mkdir(storage_path + "/metadata", true); !r.ok()) {
        LOG_ERROR("创建 metadata 目录失败: {}/metadata: {}", storage_path, r.error_string());
        return false;
    }

    database_ = std::make_unique<Database>();
    if (!database_->initialize(storage_path + "/metadata/mycloud.db")) {
        LOG_ERROR("数据库初始化失败: {}/metadata/mycloud.db", storage_path);
        return false;
    }

    auto existing_root = database_->get_file_by_path("/");
    if (!existing_root.has_value()) {
        FileMetadata root;
        root.name = "/";
        root.path = "/";
        root.type = FileType::DIRECTORY;
        root.parent_id = 0;
        database_->insert_file(root);
        LOG_INFO("创建根目录");
    } else {
        LOG_INFO("加载已有数据库，文件数量: {}", database_->get_file_count());
    }

    LOG_INFO("存储管理器初始化完成: {}", storage_path);
    initialized_ = true;
    return true;
}

uint64_t StorageManager::upload_file(const std::string& path, const std::string& content) {
    if (!initialized_) return 0;

    LOG_INFO("上传文件: {} ({} 字节)", path, content.size());

    std::string hash = calculate_hash(content);

    auto existing = database_->get_file_by_path(path);
    if (existing.has_value()) {
        std::string storage_path = get_storage_path(existing->id);
        std::ofstream file(storage_path, std::ios::binary);
        file.write(content.data(), content.size());
        file.close();

        existing->size = content.size();
        existing->modified_time = std::time(nullptr);
        existing->hash = hash;
        database_->update_file(*existing);
        LOG_INFO("更新文件: {} -> {}", path, storage_path);
        return existing->id;
    }

    FileMetadata file;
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

    std::string storage_path = get_storage_path(file_id);
    std::ofstream file_stream(storage_path, std::ios::binary);
    file_stream.write(content.data(), content.size());
    file_stream.close();
    LOG_INFO("存储文件: {} -> {} ({} 字节)", path, storage_path, content.size());
    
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
    std::ifstream file_stream(storage_path, std::ios::binary | std::ios::ate);
    if (!file_stream.is_open()) {
        LOG_ERROR("下载失败，文件不存在: {}", storage_path);
        return std::nullopt;
    }

    std::streamsize size = file_stream.tellg();
    file_stream.seekg(0, std::ios::beg);

    std::string content(size, '\0');
    if (file_stream.read(content.data(), size)) {
        LOG_INFO("下载文件: {} ({} 字节)", file->path, size);
        return content;
    }

    LOG_ERROR("下载文件失败: {}", file->path);
    return std::nullopt;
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

    return database_->delete_file(file_id);
}

bool StorageManager::move_file(uint64_t file_id, const std::string& new_path) {
    if (!initialized_) return false;

    auto file = database_->get_file(file_id);
    if (!file.has_value()) {
        LOG_ERROR("移动失败，文件不存在: {}", file_id);
        return false;
    }

    auto existing = database_->get_file_by_path(new_path);
    if (existing.has_value()) {
        LOG_ERROR("移动失败，目标路径已存在: {}", new_path);
        return false;
    }

    std::string new_parent_path;
    size_t pos = new_path.find_last_of("/\\");
    if (pos != std::string::npos) {
        new_parent_path = new_path.substr(0, pos);
    }
    if (new_parent_path.empty()) new_parent_path = "/";

    auto new_parent = database_->get_file_by_path(new_parent_path);
    if (!new_parent.has_value()) {
        LOG_ERROR("移动失败，目标文件夹不存在: {}", new_parent_path);
        return false;
    }

    std::string new_name;
    pos = new_path.find_last_of("/\\");
    if (pos != std::string::npos) {
        new_name = new_path.substr(pos + 1);
    } else {
        new_name = new_path;
    }

    std::string old_parent_path;
    pos = file->path.find_last_of("/\\");
    if (pos != std::string::npos) {
        old_parent_path = file->path.substr(0, pos);
    }
    if (old_parent_path.empty()) old_parent_path = "/";

    FileMetadata updated = *file;
    updated.path = new_path;
    updated.name = new_name;
    updated.modified_time = std::time(nullptr);
    updated.parent_id = new_parent->id;

    if (database_->update_file(updated)) {
        LOG_INFO("移动文件: {} -> {}", file->path, new_path);
        return true;
    }

    return false;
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