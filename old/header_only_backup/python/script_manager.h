#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <stdexcept>
#include <algorithm>
#include <cctype>

namespace python {

class ScriptManagerException : public std::exception {
public:
    explicit ScriptManagerException(const std::string& message)
        : message_(message) {}

    const char* what() const noexcept override {
        return message_.c_str();
    }

private:
    std::string message_;
};

class ScriptManager {
private:
    using PathList = std::vector<std::filesystem::path>;
    std::unordered_map<std::string, PathList> script_map_;
    std::filesystem::path base_dir_;

public:
    ScriptManager() = default;
    ~ScriptManager() = default;

    void initialize(const std::filesystem::path& directory) noexcept(false) {
        try {
            base_dir_ = directory;
            script_map_.clear();

            if (!std::filesystem::exists(directory)) {
                if (!std::filesystem::create_directories(directory)) {
                    throw ScriptManagerException("Failed to create directory: " + directory.string());
                }
            } else if (!std::filesystem::is_directory(directory)) {
                throw ScriptManagerException("Path is not a directory: " + directory.string());
            }

            scan_directory(directory);
        } catch (const std::filesystem::filesystem_error& e) {
            throw ScriptManagerException("Filesystem error: " + std::string(e.what()));
        } catch (const ScriptManagerException&) {
            throw;
        } catch (const std::exception& e) {
            throw ScriptManagerException("Unexpected error: " + std::string(e.what()));
        }
    }

    PathList find_script(const std::string& script_name) const noexcept(false) {
        try {
            std::string normalized_name = normalize_script_name(script_name);
            auto it = script_map_.find(normalized_name);
            if (it == script_map_.end()) {
                return PathList();
            }
            return it->second;
        } catch (const std::exception& e) {
            throw ScriptManagerException("Error finding script: " + std::string(e.what()));
        }
    }

    const std::unordered_map<std::string, PathList>& get_all_scripts() const noexcept {
        return script_map_;
    }

private:
    void scan_directory(const std::filesystem::path& directory) noexcept(false) {
        try {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
                if (entry.is_regular_file() && entry.path().extension() == ".py") {
                    std::string filename = entry.path().filename().string();
                    std::string normalized_name = normalize_script_name(filename);
                    std::filesystem::path relative_path = std::filesystem::relative(entry.path(), base_dir_);
                    script_map_[normalized_name].push_back(relative_path);
                }
            }
        } catch (const std::filesystem::filesystem_error& e) {
            throw ScriptManagerException("Error scanning directory: " + std::string(e.what()));
        }
    }

    std::string normalize_script_name(const std::string& filename) const {
        std::string name = filename;
        if (!name.empty() && name.substr(name.size() - 3) == ".py") {
            name = name.substr(0, name.size() - 3);
        }
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return std::tolower(c);
        });
        return name;
    }
};

} // namespace python