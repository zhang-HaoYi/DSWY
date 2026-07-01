#include "file_list_widget.h"
#include <iostream>
#include <algorithm>

namespace mycloud {

FileListWidget::FileListWidget() = default;

FileListWidget::~FileListWidget() = default;

bool FileListWidget::initialize() {
    initialized_ = true;
    std::cout << "文件列表组件初始化" << std::endl;
    return true;
}

void FileListWidget::set_files(const std::vector<FileMetadata>& files) {
    files_ = files;
    selected_indices_.clear();
    
    std::cout << "更新文件列表 (" << files_.size() << " 个文件):" << std::endl;
    for (const auto& file : files_) {
        std::string type_str = (file.type == FileType::DIRECTORY) ? "目录" : "文件";
        std::cout << "  [" << type_str << "] " << file.name;
        if (file.type == FileType::FILE) {
            std::cout << " (" << file.size << " 字节)";
        }
        std::cout << std::endl;
    }
}

void FileListWidget::clear() {
    files_.clear();
    selected_indices_.clear();
    std::cout << "清空文件列表" << std::endl;
}

void FileListWidget::refresh() {
    std::cout << "刷新文件列表" << std::endl;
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
    std::cout << "全选 " << selected_indices_.size() << " 个文件" << std::endl;
}

void FileListWidget::deselect_all() {
    selected_indices_.clear();
    std::cout << "取消全选" << std::endl;
}

void FileListWidget::set_view_mode(bool grid_mode) {
    grid_mode_ = grid_mode;
    std::cout << "切换视图模式: " << (grid_mode ? "网格" : "列表") << std::endl;
}

bool FileListWidget::is_grid_mode() const {
    return grid_mode_;
}

} // namespace mycloud