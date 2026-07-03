/**
 * @file clipboard.h
 * @brief 剪贴板控件 - 跨平台剪贴板操作（Header-only）
 * 
 * 支持：
 * - 复制文本到剪贴板
 * - 从剪贴板粘贴文本
 * - 监听剪贴板变化
 */

#pragma once

#include <string>
#include <functional>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdio>
#endif

namespace ui {

/**
 * @brief 剪贴板类
 */
class clipboard {
public:
    /**
     * @brief 复制文本到剪贴板
     * @param text 要复制的文本
     * @return true 如果成功
     */
    static bool copy(const std::string& text) {
        if (text.empty()) return false;
        
#ifdef _WIN32
        if (!OpenClipboard(nullptr)) {
            return false;
        }
        
        EmptyClipboard();
        
        // P1-1: 使用 CF_UNICODETEXT 替代 CF_TEXT，保留完整 Unicode
        // 先将 UTF-8 转换为 UTF-16
        int wlen = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
        if (wlen <= 0) {
            CloseClipboard();
            return false;
        }
        size_t size = (static_cast<size_t>(wlen) + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!hMem) {
            CloseClipboard();
            return false;
        }
        
        wchar_t* pMem = static_cast<wchar_t*>(GlobalLock(hMem));
        if (pMem) {
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), pMem, wlen);
            pMem[wlen] = L'\0';
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
        
        CloseClipboard();
        return true;
#else
        // P0-2: 使用 popen 写入管道，避免 Shell 注入（不拼接用户输入到命令行）
        FILE* pipe = popen("xclip -selection clipboard", "w");
        if (!pipe) return false;
        fwrite(text.c_str(), 1, text.size(), pipe);
        pclose(pipe);
        return true;
#endif
    }
    
    /**
     * @brief 从剪贴板粘贴文本
     * @return 剪贴板中的文本，失败返回空字符串
     */
    static std::string paste() {
#ifdef _WIN32
        if (!OpenClipboard(nullptr)) {
            return "";
        }
        
        // P1-1: 优先从 CF_UNICODETEXT 获取（支持完整 Unicode）
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (!hData) {
            // 回退到 CF_TEXT
            hData = GetClipboardData(CF_TEXT);
            if (!hData) {
                CloseClipboard();
                return "";
            }
            char* pszText = static_cast<char*>(GlobalLock(hData));
            std::string result;
            if (pszText) {
                result = pszText;
                GlobalUnlock(hData);
            }
            CloseClipboard();
            return result;
        }
        
        wchar_t* pszWide = static_cast<wchar_t*>(GlobalLock(hData));
        std::string result;
        if (pszWide) {
            // 将 UTF-16 转换为 UTF-8
            int utf8_len = WideCharToMultiByte(CP_UTF8, 0, pszWide, -1, nullptr, 0, nullptr, nullptr);
            if (utf8_len > 0) {
                result.resize(static_cast<size_t>(utf8_len) - 1);
                WideCharToMultiByte(CP_UTF8, 0, pszWide, -1, result.data(), utf8_len, nullptr, nullptr);
            }
            GlobalUnlock(hData);
        }
        
        CloseClipboard();
        return result;
#else
        // Linux/macOS: 使用 xclip 或 pbpaste
        FILE* pipe = popen("xclip -selection clipboard -o 2>/dev/null", "r");
        if (!pipe) return "";
        
        char buffer[4096];
        std::string result;
        while (fgets(buffer, sizeof(buffer), pipe)) {
            result += buffer;
        }
        pclose(pipe);
        
        // 移除末尾换行
        if (!result.empty() && result.back() == '\n') {
            result.pop_back();
        }
        return result;
#endif
    }
    
    /**
     * @brief 复制宽文本（UTF-16）到剪贴板
     * @param text 要复制的宽文本
     * @return true 如果成功
     */
    static bool copy_wide(const std::wstring& text) {
        if (text.empty()) return false;
        
#ifdef _WIN32
        if (!OpenClipboard(nullptr)) {
            return false;
        }
        
        EmptyClipboard();
        
        // 分配全局内存
        size_t size = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!hMem) {
            CloseClipboard();
            return false;
        }
        
        // 复制数据
        wchar_t* pMem = static_cast<wchar_t*>(GlobalLock(hMem));
        if (pMem) {
            wcscpy_s(pMem, text.size() + 1, text.c_str());
            GlobalUnlock(hMem);
            
            // 设置剪贴板数据
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
        
        CloseClipboard();
        return true;
#else
        // Linux/macOS: 转换为 UTF-8
        std::string utf8_text;
        for (wchar_t wc : text) {
            if (wc < 0x80) {
                utf8_text += static_cast<char>(wc);
            } else if (wc < 0x800) {
                utf8_text += static_cast<char>(0xC0 | (wc >> 6));
                utf8_text += static_cast<char>(0x80 | (wc & 0x3F));
            } else {
                utf8_text += static_cast<char>(0xE0 | (wc >> 12));
                utf8_text += static_cast<char>(0x80 | ((wc >> 6) & 0x3F));
                utf8_text += static_cast<char>(0x80 | (wc & 0x3F));
            }
        }
        return copy(utf8_text);
#endif
    }
    
    /**
     * @brief 检查剪贴板是否有文本
     * @return true 如果剪贴板中有文本
     */
    static bool has_text() {
#ifdef _WIN32
        if (!OpenClipboard(nullptr)) {
            return false;
        }
        
        // P1-1: 检查 CF_UNICODETEXT 优先，回退 CF_TEXT
        bool result = IsClipboardFormatAvailable(CF_UNICODETEXT) != 0
                   || IsClipboardFormatAvailable(CF_TEXT) != 0;
        CloseClipboard();
        return result;
#else
        std::string text = paste();
        return !text.empty();
#endif
    }
    
    /**
     * @brief 清空剪贴板
     * @return true 如果成功
     */
    static bool clear() {
#ifdef _WIN32
        if (!OpenClipboard(nullptr)) {
            return false;
        }
        EmptyClipboard();
        CloseClipboard();
        return true;
#else
        return copy("");
#endif
    }
};

/**
 * @brief 剪贴板监听器
 */
class clipboard_watcher {
public:
    using callback = std::function<void(const std::string&)>;
    
    clipboard_watcher() = default;
    ~clipboard_watcher() = default;
    
    /**
     * @brief 设置变化回调
     */
    void set_on_change(callback cb) {
        on_change_ = std::move(cb);
    }
    
    /**
     * @brief 轮询检查剪贴板变化（每帧调用）
     */
    void poll() {
        std::string current = clipboard::paste();
        if (current != last_content_) {
            last_content_ = current;
            if (on_change_) {
                on_change_(current);
            }
        }
    }
    
    /**
     * @brief 获取当前剪贴板内容
     */
    const std::string& get_content() const {
        return last_content_;
    }
    
private:
    std::string last_content_;
    callback on_change_;
};

} // namespace ui
