/**
 * @file html_parser.cpp
 * @brief HTML 解析器实现
 */

#include "parser/html/html_parser.h"
#include <fstream>
#include <sstream>

namespace parser::html {

mylib::result<dom_node::ptr, parser::error> html_parser::parse_file(const std::string& file_path) {
    std::ifstream file(file_path);
    if (!file.is_open()) {
        return mylib::result<dom_node::ptr, parser::error>(
            mylib::error_tag::failure, parser::error::io_error
        );
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    return parse(ss.str());
}

} // namespace parser::html
