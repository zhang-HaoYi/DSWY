#include "file_list_widget.h"
#include "message/api/message_api.h"
#include <algorithm>

namespace mycloud {

FileListWidget::FileListWidget() = default;

FileListWidget::~FileListWidget() = default;

bool FileListWidget::initialize() {
    initialized_ = true;
    LOG_INFO("文件列表组件初始化");
    return true;
}

void FileListWidget::set_files(const std::vector<FileMetadata>& files) {
    files_ = files;
    selected_indices_.clear();

    LOG_INFO("更新文件列表 ({} 个文件)", files_.size());
    for (const auto& file : files_) {
        std::string type_str = (file.type == FileType::DIRECTORY) ? "目录" : "文件";
        LOG_INFO("  [{}] {} ({} 字节)", type_str, file.name, file.size);
    }
}

void FileListWidget::clear() {
    files_.clear();
    selected_indices_.clear();
    LOG_INFO("清空文件列表");
}

void FileListWidget::refresh() {
    LOG_INFO("刷新文件列表");
}

std::vector<FileMetadata> FileListWidget::get_selected_files() const {
    std::vector<FileMetadata> selected;
    for (size_t index : selected_indices_) {
        if (index < files_.size()) {
            selected.push_back(files_[index]);
        }
    }
    return selected;
}

void FileListWidget::select_all() {
    selected_indices_.clear();
    for (size_t i = 0; i < files_.size(); ++i) {
        selected_indices_.push_back(i);
    }
    LOG_INFO("全选 {} 个文件", selected_indices_.size());
}

void FileListWidget::deselect_all() {
    selected_indices_.clear();
    LOG_INFO("取消全选");
}

void FileListWidget::set_view_mode(bool grid_mode) {
    grid_mode_ = grid_mode;
    LOG_INFO("切换视图模式: {}", grid_mode ? "网格" : "列表");
}

bool FileListWidget::is_grid_mode() const {
    return grid_mode_;
}

} // namespace mycloud