#pragma once

#include <string>
#include <map>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cctype>

#include"../../message/print.h"

namespace CV {
    namespace yolo {

        class classes {
        public:
            classes() = default;
            ~classes() = default;

            // 从文件路径加载标签
            bool load(std::filesystem::path path) {
                std::filesystem::path classes_path;

                if (std::filesystem::is_regular_file(path)) {
                    // 如果 path 直接指向一个文件，则直接使用
                    classes_path = path;
                } else if (std::filesystem::is_directory(path)) {
                    // 否则在目录中查找名为 "Classes.txt" 的文件
                    bool found = false;
                    for (const auto& entry : std::filesystem::directory_iterator(path)) {
                        if (entry.is_regular_file() && entry.path().stem() == "Classes" && entry.path().extension() == ".txt") {
                            classes_path = entry.path();
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        print(MES::_err, "<CV_yolo_classes> 未能找到标签文档 Classes.txt");
                        return false;
                    }
                } else {
                    print(MES::_err, "<CV_yolo_classes> 无效的路径: " + path.string());
                    return false;
                }

                // 读取文件内容
                std::ifstream ifs(classes_path);
                if (!ifs.is_open()) {
                    print(MES::_err, "<CV_yolo_classes> 无法打开标签文件: "+classes_path.string());
                    return false;
                }

                m_classes.clear();
                m_name_to_id.clear();

                std::string line;
                int index = 0;
                while (std::getline(ifs, line)) {
                    // 去除首尾空白
                    auto start = line.find_first_not_of(" \t\r\n");
                    if (start == std::string::npos) continue; // 空行跳过
                    auto end = line.find_last_not_of(" \t\r\n");
                    line = line.substr(start, end - start + 1);

                    std::string class_name;
                    int id = index; // 默认使用行号作为 ID

                    // 检查是否为 "数字: 名称" 格式
                    size_t colon_pos = line.find(':');
                    if (colon_pos != std::string::npos) {
                        std::string id_str = line.substr(0, colon_pos);
                        // 检查 id_str 是否全为数字（允许空格）
                        id_str.erase(std::remove_if(id_str.begin(), id_str.end(), ::isspace), id_str.end());
                        if (!id_str.empty() && std::all_of(id_str.begin(), id_str.end(), ::isdigit)) {
                            id = std::stoi(id_str);
                            class_name = line.substr(colon_pos + 1);
                            // 去除 class_name 前导空格
                            auto name_start = class_name.find_first_not_of(" \t");
                            if (name_start != std::string::npos) {
                                class_name = class_name.substr(name_start);
                            } else {
                                class_name.clear();
                            }
                        } else {
                            // 冒号存在但前面不是有效数字，视为普通名称（保留整行）
                            class_name = line;
                        }
                    } else {
                        class_name = line;
                    }

                    if (!class_name.empty()) {
                        m_classes[id] = class_name;
                        m_name_to_id[class_name] = id;
                        // 注意：若格式混乱导致重复 id，后出现的会覆盖前面的
                        // 若有重复名称，后出现的也会覆盖
                    }

                    ++index;
                }

                ifs.close();

                return true;
            }

            // 根据索引获取类别名称
            std::string get(int id) const {
                auto it = m_classes.find(id);
                if (it != m_classes.end()) {
                    return it->second;
                }
                return ""; // 或抛出异常，依需求而定
            }

            // 根据类别名称获取索引（新增功能）
            bool get(const std::string& name, int& out_id) const {
                auto it = m_name_to_id.find(name);
                if (it != m_name_to_id.end()) {
                    out_id = it->second;
                    return true;
                }
                return false;
            }

            // 重载：返回可选值（C++17 可用 std::optional）
            int get_id(const std::string& name) const {
                auto it = m_name_to_id.find(name);
                return (it != m_name_to_id.end()) ? it->second : -1; // -1 表示未找到
            }

            // 获取类别总数
            size_t size() const {
                return m_classes.size();
            }

        private:
            std::map<int, std::string> m_classes;           // id -> name
            std::map<std::string, int> m_name_to_id;        // name -> id（用于反向查找）
        };

    } // namespace yolo
} // namespace CV