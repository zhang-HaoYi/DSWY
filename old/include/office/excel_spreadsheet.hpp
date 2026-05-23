#pragma once

#include <string>
#include <vector>
#include <map>
#include <filesystem>
#include <utility>

#include "mylib/config.hpp"

namespace office {
namespace excel {

namespace sf = std::filesystem;

enum class excel_error {
    success,
    file_not_found,
    invalid_format,
    parse_error,
    save_failed,
    permission_denied,
    sheet_not_found,
    cell_out_of_range,
    unsupported_feature,
    system_error,
    zip_error,
    xml_error
};

MYLIB_API std::string excel_error_to_string(excel_error error);

struct cell_position {
    int row = 0;
    int col = 0;

    std::string to_string() const;
    static cell_position from_string(const std::string& ref);
};

struct cell_format {
    std::string font_family = "Calibri";
    int font_size = 11;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    std::string font_color = "000000";
    std::string background_color = "FFFFFF";
    int horizontal_align = 0;
    int vertical_align = 0;
    bool wrap_text = false;
};

struct sheet_info {
    std::string name;
    int index = 0;
    bool is_active = false;
};

struct cell_data {
    std::string value;
    std::string formula;
    cell_format format;
    bool is_merged = false;
};

class MYLIB_API excel_workbook {
public:
    excel_workbook();
    ~excel_workbook();

    excel_workbook(const excel_workbook&) = delete;
    excel_workbook& operator=(const excel_workbook&) = delete;
    excel_workbook(excel_workbook&&) noexcept;
    excel_workbook& operator=(excel_workbook&&) noexcept;

    excel_error new_workbook();
    excel_error open(const sf::path& file_path);
    excel_error save(const sf::path& file_path = "");
    excel_error save_as(const sf::path& file_path);

    excel_error add_sheet(const std::string& name = "");
    excel_error remove_sheet(const std::string& name);
    excel_error remove_sheet(int index);
    excel_error rename_sheet(int index, const std::string& new_name);
    excel_error activate_sheet(const std::string& name);
    excel_error activate_sheet(int index);

    excel_error write_cell(int row, int col, const std::string& value);
    excel_error write_cell(int row, int col, double value);
    excel_error write_cell(int row, int col, const std::string& value, const cell_format& format);
    std::pair<std::string, excel_error> read_cell(int row, int col) const;
    std::pair<std::string, excel_error> read_cell(const cell_position& pos) const;

    excel_error write_range(int start_row, int start_col,
                           const std::vector<std::vector<std::string>>& data);
    std::pair<std::vector<std::vector<std::string>>, excel_error>
        read_range(int start_row, int start_col, int end_row, int end_col) const;

    excel_error write_formula(int row, int col, const std::string& formula);

    std::pair<std::vector<sheet_info>, excel_error> get_sheets() const;
    std::pair<int, excel_error> get_active_sheet_index() const;
    std::pair<std::string, excel_error> get_active_sheet_name() const;

    sf::path file_path() const;
    bool is_open() const;
    bool is_modified() const;

private:
    struct impl;
    impl* pimpl_ = nullptr;
};

MYLIB_API std::string generate_uuid();

}
}
