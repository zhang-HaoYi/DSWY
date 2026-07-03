/**
 * @file file_dialog.h
 * @brief 文件对话框 - 跨平台文件选择器（Header-only）
 * 
 * 支持：
 * - 打开文件对话框
 * - 保存文件对话框
 * - 选择文件夹对话框
 * 
 * 注意：Windows 平台使用宽字符 API，返回 UTF-8 编码路径
 */

#pragma once

#include <string>
#include <vector>
#include <codecvt>
#include <locale>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#else
#include <cstdio>
#endif

namespace ui {

// ============================================================================
// 编码转换辅助函数
// ============================================================================

#ifdef _WIN32
// 宽字符转 UTF-8
inline std::string wide_to_utf8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return "";
    std::string result(size - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, &result[0], size, nullptr, nullptr);
    return result;
}

// UTF-8 转宽字符
inline std::wstring utf8_to_wide(const std::string& str) {
    if (str.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (size <= 0) return L"";
    std::wstring result(size - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &result[0], size);
    return result;
}
#endif

/**
 * @brief 文件过滤器
 */
struct file_filter {
    std::string description;  // 描述，如 "Video Files"
    std::string extension;    // 扩展名，如 "*.mp4;*.avi"
    
    file_filter(const std::string& desc, const std::string& ext)
        : description(desc), extension(ext) {}
};

/**
 * @brief 文件对话框选项
 */
struct file_dialog_options {
    std::string title;                    // 对话框标题
    std::string initial_dir;              // 初始目录
    std::string default_filename;         // 默认文件名
    std::vector<file_filter> filters;     // 文件过滤器
    bool allow_multiple = false;          // 是否允许多选
    bool must_exist = true;               // 文件必须存在
};

/**
 * @brief 文件对话框类
 */
class file_dialog {
public:
    /**
     * @brief 打开文件对话框
     * @param options 选项
     * @return 选择的文件路径（UTF-8），取消返回空字符串
     */
    static std::string open_file(const file_dialog_options& options = {}) {
#ifdef _WIN32
        wchar_t filename[MAX_PATH] = {0};
        if (!options.default_filename.empty()) {
            std::wstring wdefault = utf8_to_wide(options.default_filename);
            wcsncpy(filename, wdefault.c_str(), MAX_PATH - 1);
        }
        
        std::wstring filter_str = make_filter_string_wide(options.filters);
        
        OPENFILENAMEW ofn = {0};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = filter_str.empty() ? nullptr : filter_str.c_str();
        ofn.lpstrFile = filename;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrInitialDir = options.initial_dir.empty() ? nullptr : utf8_to_wide(options.initial_dir).c_str();
        ofn.lpstrTitle = options.title.empty() ? nullptr : utf8_to_wide(options.title).c_str();
        ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST;
        if (options.must_exist) {
            ofn.Flags |= OFN_FILEMUSTEXIST;
        }
        
        if (GetOpenFileNameW(&ofn)) {
            return wide_to_utf8(filename);
        }
#else
        // Linux/macOS: 使用 zenity
        std::string cmd = "zenity --file-selection 2>/dev/null";
        if (!options.title.empty()) {
            cmd += " --title=\"" + options.title + "\"";
        }
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buffer[1024];
            if (fgets(buffer, sizeof(buffer), pipe)) {
                pclose(pipe);
                std::string result(buffer);
                if (!result.empty() && result.back() == '\n') {
                    result.pop_back();
                }
                return result;
            }
            pclose(pipe);
        }
#endif
        return "";
    }
    
    /**
     * @brief 保存文件对话框
     * @param options 选项
     * @return 选择的保存路径（UTF-8），取消返回空字符串
     */
    static std::string save_file(const file_dialog_options& options = {}) {
#ifdef _WIN32
        wchar_t filename[MAX_PATH] = {0};
        if (!options.default_filename.empty()) {
            std::wstring wdefault = utf8_to_wide(options.default_filename);
            wcsncpy(filename, wdefault.c_str(), MAX_PATH - 1);
        }
        
        std::wstring filter_str = make_filter_string_wide(options.filters);
        
        OPENFILENAMEW ofn = {0};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = filter_str.empty() ? nullptr : filter_str.c_str();
        ofn.lpstrFile = filename;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrInitialDir = options.initial_dir.empty() ? nullptr : utf8_to_wide(options.initial_dir).c_str();
        ofn.lpstrTitle = options.title.empty() ? nullptr : utf8_to_wide(options.title).c_str();
        ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT;
        
        if (GetSaveFileNameW(&ofn)) {
            return wide_to_utf8(filename);
        }
#else
        std::string cmd = "zenity --file-selection --save 2>/dev/null";
        if (!options.title.empty()) {
            cmd += " --title=\"" + options.title + "\"";
        }
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buffer[1024];
            if (fgets(buffer, sizeof(buffer), pipe)) {
                pclose(pipe);
                std::string result(buffer);
                if (!result.empty() && result.back() == '\n') {
                    result.pop_back();
                }
                return result;
            }
            pclose(pipe);
        }
#endif
        return "";
    }
    
    /**
     * @brief 选择文件夹对话框
     * @param title 对话框标题
     * @param initial_dir 初始目录
     * @return 选择的文件夹路径（UTF-8），取消返回空字符串
     */
    static std::string select_folder(const std::string& title = "Select Folder",
                                     const std::string& initial_dir = "") {
#ifdef _WIN32
        wchar_t path[MAX_PATH] = {0};
        
        BROWSEINFOW bi = {0};
        bi.hwndOwner = nullptr;
        bi.pszDisplayName = path;
        bi.lpszTitle = title.empty() ? L"Select Folder" : utf8_to_wide(title).c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            SHGetPathFromIDListW(pidl, path);
            CoTaskMemFree(pidl);
            return wide_to_utf8(path);
        }
#else
        std::string cmd = "zenity --file-selection --directory 2>/dev/null";
        if (!title.empty()) {
            cmd += " --title=\"" + title + "\"";
        }
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buffer[1024];
            if (fgets(buffer, sizeof(buffer), pipe)) {
                pclose(pipe);
                std::string result(buffer);
                if (!result.empty() && result.back() == '\n') {
                    result.pop_back();
                }
                return result;
            }
            pclose(pipe);
        }
#endif
        return "";
    }
    
    /**
     * @brief 打开多个文件对话框
     * @param options 选项
     * @return 选择的文件路径列表（UTF-8）
     */
    static std::vector<std::string> open_files(const file_dialog_options& options = {}) {
        std::vector<std::string> result;
        
#ifdef _WIN32
        wchar_t filenames[32768] = {0};  // 多选需要更大的缓冲区
        
        std::wstring filter_str = make_filter_string_wide(options.filters);
        
        OPENFILENAMEW ofn = {0};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = filter_str.empty() ? nullptr : filter_str.c_str();
        ofn.lpstrFile = filenames;
        ofn.nMaxFile = sizeof(filenames) / sizeof(wchar_t);
        ofn.lpstrInitialDir = options.initial_dir.empty() ? nullptr : utf8_to_wide(options.initial_dir).c_str();
        ofn.lpstrTitle = options.title.empty() ? nullptr : utf8_to_wide(options.title).c_str();
        ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT;
        
        if (GetOpenFileNameW(&ofn)) {
            // 解析多选结果
            wchar_t* p = filenames;
            std::wstring dir = p;
            p += dir.length() + 1;
            
            if (*p == L'\0') {
                // 只选了一个文件
                result.push_back(wide_to_utf8(dir));
            } else {
                // 多选：第一个是目录，后面是文件名
                while (*p) {
                    std::wstring file = dir + L"\\" + p;
                    result.push_back(wide_to_utf8(file));
                    p += wcslen(p) + 1;
                }
            }
        }
#endif
        
        return result;
    }
    
    // ===== 便捷方法 =====
    
    /**
     * @brief 打开视频文件
     */
    static std::string open_video_file(const std::string& title = "Open Video File") {
        file_dialog_options opt;
        opt.title = title;
        opt.filters = {
            {"Video Files", "*.mp4;*.avi;*.mkv;*.mov;*.flv;*.wmv;*.webm"},
            {"All Files", "*.*"}
        };
        return open_file(opt);
    }
    
    /**
     * @brief 打开音频文件
     */
    static std::string open_audio_file(const std::string& title = "Open Audio File") {
        file_dialog_options opt;
        opt.title = title;
        opt.filters = {
            {"Audio Files", "*.mp3;*.wav;*.flac;*.aac;*.ogg;*.m4a"},
            {"All Files", "*.*"}
        };
        return open_file(opt);
    }
    
    /**
     * @brief 打开图片文件
     */
    static std::string open_image_file(const std::string& title = "Open Image File") {
        file_dialog_options opt;
        opt.title = title;
        opt.filters = {
            {"Image Files", "*.jpg;*.jpeg;*.png;*.gif;*.bmp;*.webp"},
            {"All Files", "*.*"}
        };
        return open_file(opt);
    }
    
    /**
     * @brief 保存视频文件
     */
    static std::string save_video_file(const std::string& title = "Save Video File",
                                       const std::string& default_name = "") {
        file_dialog_options opt;
        opt.title = title;
        opt.default_filename = default_name;
        opt.filters = {
            {"MP4 Video", "*.mp4"},
            {"AVI Video", "*.avi"},
            {"MKV Video", "*.mkv"},
            {"All Files", "*.*"}
        };
        return save_file(opt);
    }
    
    /**
     * @brief 保存音频文件
     */
    static std::string save_audio_file(const std::string& title = "Save Audio File",
                                       const std::string& default_name = "") {
        file_dialog_options opt;
        opt.title = title;
        opt.default_filename = default_name;
        opt.filters = {
            {"MP3 Audio", "*.mp3"},
            {"WAV Audio", "*.wav"},
            {"FLAC Audio", "*.flac"},
            {"All Files", "*.*"}
        };
        return save_file(opt);
    }
    
private:
#ifdef _WIN32
    // 将过滤器转换为 Windows 格式
    static std::string make_filter_string(const std::vector<file_filter>& filters) {
        std::string result;
        for (const auto& f : filters) {
            result += f.description;
            result += '\0';
            result += f.extension;
            result += '\0';
        }
        result += '\0';  // 双空结尾
        return result;
    }
    
    // 宽字符版本（用于 Unicode API）
    static std::wstring make_filter_string_wide(const std::vector<file_filter>& filters) {
        std::wstring result;
        for (const auto& f : filters) {
            result += utf8_to_wide(f.description);
            result += L'\0';
            result += utf8_to_wide(f.extension);
            result += L'\0';
        }
        result += L'\0';  // 双空结尾
        return result;
    }
#endif
};

} // namespace ui
