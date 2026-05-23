#pragma once

#include <iostream>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <sstream>
#include <cstdint>
#include <map>

#include "../message/print.h"
#include "../file/path.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <zlib.h>
#include <zip.h>
#include <unzip.h>
#include <pugixml.hpp>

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

        inline std::string excel_error_to_string(excel_error error) {
            switch (error) {
                case excel_error::success: return "success";
                case excel_error::file_not_found: return "file not found";
                case excel_error::invalid_format: return "invalid file format";
                case excel_error::parse_error: return "parse error";
                case excel_error::save_failed: return "save failed";
                case excel_error::permission_denied: return "permission denied";
                case excel_error::sheet_not_found: return "sheet not found";
                case excel_error::cell_out_of_range: return "cell out of range";
                case excel_error::unsupported_feature: return "unsupported feature";
                case excel_error::system_error: return "system error";
                case excel_error::zip_error: return "zip operation error";
                case excel_error::xml_error: return "xml operation error";
                default: return "unknown error";
            }
        }

        struct cell_position {
            int row;
            int col;

            std::string to_string() const {
                std::string result;
                int c = col;
                while (c >= 0) {
                    result = char('A' + c % 26) + result;
                    c = c / 26 - 1;
                }
                result += std::to_string(row + 1);
                return result;
            }

            static cell_position from_string(const std::string& ref) {
                cell_position pos;
                int i = 0;
                while (i < (int)ref.length() && std::isalpha(ref[i])) {
                    pos.col = pos.col * 26 + (std::toupper(ref[i]) - 'A');
                    i++;
                }
                if (i < (int)ref.length()) {
                    pos.row = std::stoi(ref.substr(i)) - 1;
                }
                return pos;
            }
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
            int index;
            bool is_active;
        };

        struct cell_data {
            std::string value;
            std::string formula;
            cell_format format;
            bool is_merged = false;
        };

        class excel_workbook {
        public:
            excel_workbook() = default;
            ~excel_workbook() {
                cleanup_temp();
            }

            excel_workbook(const excel_workbook&) = delete;
            excel_workbook& operator=(const excel_workbook&) = delete;
            excel_workbook(excel_workbook&&) = default;
            excel_workbook& operator=(excel_workbook&&) = default;

            excel_error new_workbook();
            excel_error open(const sf::path& file_path);
            excel_error save(const sf::path& file_path);
            excel_error save_as(const sf::path& file_path);

            excel_error add_sheet(const std::string& name);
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

            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;
            bool is_new_ = false;
            int active_sheet_index_ = 0;

            sf::path temp_dir_;
            std::vector<sheet_info> sheets_;
            std::map<std::pair<int, int>, cell_data> cells_;
            std::vector<std::string> shared_strings_;
            int max_row_ = 0;
            int max_col_ = 0;

            void cleanup_temp();
            excel_error extract_zip(const sf::path& zip_path, const sf::path& dest_dir);
            excel_error create_zip(const sf::path& source_dir, const sf::path& zip_path);
            excel_error parse_workbook_xml();
            excel_error parse_sheet_xml(int sheet_index);
            excel_error update_workbook_xml();
            excel_error update_sheet_xml(int sheet_index);
            excel_error generate_content_types();
            excel_error generate_workbook_rels();
            excel_error generate_sheet_rels(int sheet_index);
            std::string get_column_letter(int col) const;
            std::string to_rgb_color(const std::string& hex_color) const;
        };

        inline std::string generate_uuid() {
#ifdef _WIN32
            GUID guid;
            CoCreateGuid(&guid);
            char buf[64];
            sprintf_s(buf, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                guid.Data1, guid.Data2, guid.Data3,
                guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
            return std::string(buf);
#else
            static const char hex_chars[] = "0123456789abcdef";
            std::string uuid = "00000000-0000-0000-0000-000000000000";
            for (int i = 0; i < 16; i++) {
                int byte = rand() % 256;
                int idx = i * 2 + (i == 6 || i == 8 || i == 10 || i == 12 ? 1 : 0);
                if (i == 6) uuid[idx] = '4';
                else if (i == 8) uuid[idx] = hex_chars[(byte & 0x0F) | 0x80];
                else {
                    uuid[idx] = hex_chars[(byte >> 4) & 0x0F];
                    uuid[idx + 1] = hex_chars[byte & 0x0F];
                }
            }
            return uuid;
#endif
        }

        inline std::string excel_workbook::get_column_letter(int col) const {
            std::string result;
            while (col >= 0) {
                result = char('A' + col % 26) + result;
                col = col / 26 - 1;
            }
            return result;
        }

        inline std::string excel_workbook::to_rgb_color(const std::string& hex_color) const {
            if (hex_color.length() == 6) {
                std::string r = hex_color.substr(0, 2);
                std::string g = hex_color.substr(2, 2);
                std::string b = hex_color.substr(4, 2);
                return b + g + r;
            }
            return "000000";
        }

        inline void excel_workbook::cleanup_temp() {
            if (!temp_dir_.empty() && sf::exists(temp_dir_)) {
                try {
                    sf::remove_all(temp_dir_);
                } catch (...) {
                }
            }
        }

        inline excel_error excel_workbook::new_workbook() {
            cleanup_temp();

            is_new_ = true;
            is_open_ = true;
            is_modified_ = true;
            active_sheet_index_ = 0;

            sheets_.clear();
            sheets_.push_back({"Sheet1", 0, true});

            cells_.clear();
            max_row_ = 0;
            max_col_ = 0;

            temp_dir_ = sf::current_path() / "res/temp" / ("office_excel_" + generate_uuid());
            sf::create_directories(temp_dir_);

            generate_content_types();
            generate_workbook_rels();
            generate_sheet_rels(0);

            sf::path xl_dir = temp_dir_ / "xl";
            sf::create_directories(xl_dir);
            sf::path worksheets_dir = xl_dir / "worksheets";
            sf::create_directories(worksheets_dir);
            sf::path theme_dir = xl_dir / "theme";
            sf::create_directories(theme_dir);

            pugi::xml_document workbook_doc;
            pugi::xml_node decl = workbook_doc.prepend_child(pugi::node_declaration);
            decl.append_attribute("version").set_value("1.0");
            decl.append_attribute("encoding").set_value("UTF-8");
            decl.append_attribute("standalone").set_value("yes");

            std::string workbook_content = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>)";
            workbook_content += "\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">";
            workbook_content += "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";

            std::ofstream workbook_file((temp_dir_ / "xl/workbook.xml").string());
            workbook_file << workbook_content;
            workbook_file.close();

            print(MES::_inf, "<office::excel> workbook.xml内容: " + workbook_content);

            pugi::xml_document sheet_doc;
            pugi::xml_node sheet_decl = sheet_doc.prepend_child(pugi::node_declaration);
            sheet_decl.append_attribute("version").set_value("1.0");
            sheet_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node worksheet = sheet_doc.append_child("worksheet");
            worksheet.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/spreadsheetml/2006/main");
            worksheet.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");

            pugi::xml_node sheetViews = worksheet.append_child("sheetViews");
            pugi::xml_node sheetView = sheetViews.append_child("sheetView");
            sheetView.append_attribute("tabSelected").set_value(1);
            sheetView.append_attribute("workbookViewId").set_value(0);

            pugi::xml_node cols = worksheet.append_child("cols");

            pugi::xml_node sheetData = worksheet.append_child("sheetData");

            sheet_doc.save_file((worksheets_dir / "sheet1.xml").string().c_str(), "  ");

            pugi::xml_document styles_doc;
            pugi::xml_node styles_decl = styles_doc.prepend_child(pugi::node_declaration);
            styles_decl.append_attribute("version").set_value("1.0");
            styles_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node styleSheet = styles_doc.append_child("styleSheet");
            styleSheet.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/spreadsheetml/2006/main");

            pugi::xml_node fonts = styleSheet.append_child("fonts");
            fonts.append_attribute("count").set_value(2);
            pugi::xml_node font1 = fonts.append_child("font");
            pugi::xml_node font2 = fonts.append_child("font");
            pugi::xml_node b = font2.append_child("b");

            pugi::xml_node fills = styleSheet.append_child("fills");
            fills.append_attribute("count").set_value(2);
            pugi::xml_node fill1 = fills.append_child("fill");
            pugi::xml_node fill2 = fills.append_child("fill");
            pugi::xml_node patternFill1 = fill1.append_child("patternFill");
            patternFill1.append_attribute("patternType").set_value("none");
            pugi::xml_node patternFill2 = fill2.append_child("patternFill");
            patternFill2.append_attribute("patternType").set_value("gray125");

            pugi::xml_node borders = styleSheet.append_child("borders");
            borders.append_attribute("count").set_value(1);
            pugi::xml_node border = borders.append_child("border");

            pugi::xml_node cellStyleXfs = styleSheet.append_child("cellStyleXfs");
            cellStyleXfs.append_attribute("count").set_value(1);
            pugi::xml_node xf = cellStyleXfs.append_child("xf");
            xf.append_attribute("numFmtId").set_value(0);
            xf.append_attribute("fontId").set_value(0);
            xf.append_attribute("fillId").set_value(0);
            xf.append_attribute("borderId").set_value(0);

            pugi::xml_node cellXfs = styleSheet.append_child("cellXfs");
            cellXfs.append_attribute("count").set_value(1);
            pugi::xml_node xf2 = cellXfs.append_child("xf");
            xf2.append_attribute("numFmtId").set_value(0);
            xf2.append_attribute("fontId").set_value(0);
            xf2.append_attribute("fillId").set_value(0);
            xf2.append_attribute("borderId").set_value(0);
            xf2.append_attribute("xfId").set_value(0);

            styles_doc.save_file((xl_dir / "styles.xml").string().c_str(), "  ");

            pugi::xml_document theme_doc;
            pugi::xml_node theme_decl = theme_doc.prepend_child(pugi::node_declaration);
            theme_decl.append_attribute("version").set_value("1.0");
            theme_decl.append_attribute("encoding").set_value("UTF-8");
            pugi::xml_node theme = theme_doc.append_child("a:theme");
            theme.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            theme.append_attribute("name").set_value("Office Theme");
            pugi::xml_node themeElements = theme.append_child("a:themeElements");
            pugi::xml_node clrScheme = themeElements.append_child("a:clrScheme");
            clrScheme.append_attribute("name").set_value("Office");
            clrScheme.append_child("a:dk1").append_child("a:sysClr").append_attribute("val").set_value("light1");
            clrScheme.append_child("a:lt1").append_child("a:sysClr").append_attribute("val").set_value("dark1");
            theme_doc.save_file((theme_dir / "theme1.xml").string().c_str(), "  ");

            print(MES::_inf, "<office::excel> 新建工作簿成功");
            return excel_error::success;
        }

        inline excel_error excel_workbook::open(const sf::path& file_path) {
            if (!sf::exists(file_path)) {
                print(MES::_err, "<office::excel> 文件不存在: " + file_path.string());
                return excel_error::file_not_found;
            }

            if (file_path.extension() != ".xlsx") {
                print(MES::_err, "<office::excel> 不是有效的.xlsx文件");
                return excel_error::invalid_format;
            }

            cleanup_temp();

            file_path_ = file_path;
            is_new_ = false;
            is_modified_ = false;

            temp_dir_ = sf::current_path() / "res/temp" / ("office_excel_" + generate_uuid());
            sf::create_directories(temp_dir_);

            excel_error err = extract_zip(file_path, temp_dir_);
            if (err != excel_error::success) {
                print(MES::_err, "<office::excel> 解压文件失败");
                return err;
            }

            err = parse_workbook_xml();
            if (err != excel_error::success) {
                print(MES::_err, "<office::excel> 解析工作簿失败");
                return err;
            }

            for (size_t i = 0; i < sheets_.size(); i++) {
                err = parse_sheet_xml(i);
                if (err != excel_error::success) {
                    print(MES::_war, "<office::excel> 解析工作表" + std::to_string(i) + "失败");
                }
            }

            is_open_ = true;
            print(MES::_inf, "<office::excel> 工作簿打开成功: " + file_path.string());
            return excel_error::success;
        }

        inline excel_error excel_workbook::save(const sf::path& file_path) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            sf::path save_path = file_path.empty() ? file_path_ : file_path;
            return save_as(save_path);
        }

        inline excel_error excel_workbook::save_as(const sf::path& file_path) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            excel_error err = update_workbook_xml();
            if (err != excel_error::success) {
                return err;
            }

            for (size_t i = 0; i < sheets_.size(); i++) {
                err = update_sheet_xml(i);
                if (err != excel_error::success) {
                    return err;
                }
            }

            if (!shared_strings_.empty()) {
                pugi::xml_document ss_doc;
                pugi::xml_node ss_decl = ss_doc.prepend_child(pugi::node_declaration);
                ss_decl.append_attribute("version").set_value("1.0");
                ss_decl.append_attribute("encoding").set_value("UTF-8");

                pugi::xml_node sst = ss_doc.append_child("sst");
                sst.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/spreadsheetml/2006/main");
                sst.append_attribute("count").set_value((int)shared_strings_.size());
                sst.append_attribute("uniqueCount").set_value((int)shared_strings_.size());

                for (const auto& str : shared_strings_) {
                    pugi::xml_node si = sst.append_child("si");
                    pugi::xml_node t = si.append_child("t");
                    t.append_child(pugi::node_pcdata).set_value(str.c_str());
                }

                ss_doc.save_file((temp_dir_ / "xl/sharedStrings.xml").string().c_str(), "  ");

                std::stringstream ss_ss;
                ss_doc.save(ss_ss);
                print(MES::_log, "<office::excel> sharedStrings.xml内容: " + ss_ss.str());
            } else {
                print(MES::_log, "<office::excel> sharedStrings.xml未创建（无字符串数据）");
            }

            sf::path zip_path = file_path;
            if (zip_path.extension() != ".xlsx") {
                zip_path += ".xlsx";
            }

            err = create_zip(temp_dir_, zip_path);
            if (err != excel_error::success) {
                print(MES::_err, "<office::excel> 保存文件失败");
                return err;
            }

            file_path_ = zip_path;
            is_modified_ = false;
            print(MES::_inf, "<office::excel> 工作簿保存成功: " + zip_path.string());
            return excel_error::success;
        }

        inline excel_error excel_workbook::add_sheet(const std::string& name) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            int new_index = sheets_.size();
            sheet_info new_sheet;
            new_sheet.name = name.empty() ? "Sheet" + std::to_string(new_index + 1) : name;
            new_sheet.index = new_index;
            new_sheet.is_active = false;

            sheets_.push_back(new_sheet);

            int new_rid = sheets_.size();

            std::string workbook_content = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>)";
            workbook_content += "\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">";
            workbook_content += "<sheets>";
            workbook_content += "<sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/>";
            workbook_content += "<sheet name=\"" + new_sheet.name + "\" sheetId=\"" + std::to_string(new_index + 1) + "\" r:id=\"rId" + std::to_string(new_rid) + "\"/>";
            workbook_content += "</sheets></workbook>";

            std::ofstream workbook_file((temp_dir_ / "xl/workbook.xml").string());
            workbook_file << workbook_content;
            workbook_file.close();

            sf::path rels_path = temp_dir_ / "xl/_rels/workbook.xml.rels";
            pugi::xml_document rels_doc;
            if (rels_doc.load_file(rels_path.string().c_str())) {
                pugi::xml_node relationships = rels_doc.child("Relationships");
                if (relationships) {
                    pugi::xml_node rel = relationships.append_child("Relationship");
                    rel.append_attribute("Id").set_value(("rId" + std::to_string(new_rid)).c_str());
                    rel.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet");
                    rel.append_attribute("Target").set_value(("worksheets/sheet" + std::to_string(new_index + 1) + ".xml").c_str());
                    rels_doc.save_file(rels_path.string().c_str(), "  ");
                }
            }

            sf::path ct_path = temp_dir_ / "Content_Types.xml";
            pugi::xml_document ct_doc;
            if (ct_doc.load_file(ct_path.string().c_str())) {
                pugi::xml_node types = ct_doc.child("Types");
                if (types) {
                    pugi::xml_node override = types.append_child("Override");
                    override.append_attribute("PartName").set_value(("/xl/worksheets/sheet" + std::to_string(new_index + 1) + ".xml").c_str());
                    override.append_attribute("ContentType").set_value("application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");
                    ct_doc.save_file(ct_path.string().c_str(), "  ");
                }
            }

            generate_sheet_rels(new_index);

            sf::path worksheets_dir = temp_dir_ / "xl/worksheets";
            sf::path sheet_file = worksheets_dir / ("sheet" + std::to_string(new_index + 1) + ".xml");

            pugi::xml_document new_sheet_doc;
            pugi::xml_node sheet_decl = new_sheet_doc.prepend_child(pugi::node_declaration);
            sheet_decl.append_attribute("version").set_value("1.0");
            sheet_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node worksheet = new_sheet_doc.append_child("worksheet");
            worksheet.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/spreadsheetml/2006/main");

            pugi::xml_node sheetViews = worksheet.append_child("sheetViews");
            pugi::xml_node sheetView = sheetViews.append_child("sheetView");
            sheetView.append_attribute("tabSelected").set_value(0);
            sheetView.append_attribute("workbookViewId").set_value(0);

            pugi::xml_node sheetData = worksheet.append_child("sheetData");

            new_sheet_doc.save_file(sheet_file.string().c_str(), "  ");

            is_modified_ = true;
            print(MES::_inf, "<office::excel> 添加工作表: " + new_sheet.name);
            return excel_error::success;
        }

        inline excel_error excel_workbook::remove_sheet(const std::string& name) {
            for (size_t i = 0; i < sheets_.size(); i++) {
                if (sheets_[i].name == name) {
                    return remove_sheet(i);
                }
            }
            return excel_error::sheet_not_found;
        }

        inline excel_error excel_workbook::remove_sheet(int index) {
            if (index < 0 || index >= (int)sheets_.size()) {
                return excel_error::sheet_not_found;
            }

            sheets_.erase(sheets_.begin() + index);
            for (size_t i = index; i < sheets_.size(); i++) {
                sheets_[i].index = i;
            }

            if (active_sheet_index_ >= (int)sheets_.size()) {
                active_sheet_index_ = sheets_.size() - 1;
            }

            is_modified_ = true;
            return excel_error::success;
        }

        inline excel_error excel_workbook::rename_sheet(int index, const std::string& new_name) {
            if (index < 0 || index >= (int)sheets_.size()) {
                return excel_error::sheet_not_found;
            }

            sheets_[index].name = new_name;
            is_modified_ = true;
            return excel_error::success;
        }

        inline excel_error excel_workbook::activate_sheet(const std::string& name) {
            for (size_t i = 0; i < sheets_.size(); i++) {
                if (sheets_[i].name == name) {
                    return activate_sheet(i);
                }
            }
            return excel_error::sheet_not_found;
        }

        inline excel_error excel_workbook::activate_sheet(int index) {
            if (index < 0 || index >= (int)sheets_.size()) {
                return excel_error::sheet_not_found;
            }

            for (auto& sheet : sheets_) {
                sheet.is_active = (sheet.index == index);
            }
            active_sheet_index_ = index;
            is_modified_ = true;
            return excel_error::success;
        }

        inline excel_error excel_workbook::write_cell(int row, int col, const std::string& value) {
            return write_cell(row, col, value, cell_format());
        }

        inline excel_error excel_workbook::write_cell(int row, int col, double value) {
            return write_cell(row, col, std::to_string(value), cell_format());
        }

        inline excel_error excel_workbook::write_cell(int row, int col, const std::string& value, const cell_format& format) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            if (row < 0 || col < 0) {
                return excel_error::cell_out_of_range;
            }

            cell_data data;
            data.value = value;
            data.format = format;

            cells_[{row, col}] = data;

            if (row > max_row_) max_row_ = row;
            if (col > max_col_) max_col_ = col;

            is_modified_ = true;
            return excel_error::success;
        }

        inline std::pair<std::string, excel_error> excel_workbook::read_cell(int row, int col) const {
            auto it = cells_.find({row, col});
            if (it != cells_.end()) {
                return {it->second.value, excel_error::success};
            }
            return {"", excel_error::success};
        }

        inline std::pair<std::string, excel_error> excel_workbook::read_cell(const cell_position& pos) const {
            return read_cell(pos.row, pos.col);
        }

        inline excel_error excel_workbook::write_range(int start_row, int start_col,
                                                      const std::vector<std::vector<std::string>>& data) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            for (size_t r = 0; r < data.size(); r++) {
                for (size_t c = 0; c < data[r].size(); c++) {
                    excel_error err = write_cell(start_row + r, start_col + c, data[r][c]);
                    if (err != excel_error::success) {
                        return err;
                    }
                }
            }

            is_modified_ = true;
            return excel_error::success;
        }

        inline std::pair<std::vector<std::vector<std::string>>, excel_error>
            excel_workbook::read_range(int start_row, int start_col, int end_row, int end_col) const {
            std::vector<std::vector<std::string>> result;

            for (int r = start_row; r <= end_row; r++) {
                std::vector<std::string> row_data;
                for (int c = start_col; c <= end_col; c++) {
                    auto [value, err] = read_cell(r, c);
                    if (err != excel_error::success) {
                        return {{}, err};
                    }
                    row_data.push_back(value);
                }
                result.push_back(row_data);
            }

            return {result, excel_error::success};
        }

        inline excel_error excel_workbook::write_formula(int row, int col, const std::string& formula) {
            if (!is_open_) {
                return excel_error::system_error;
            }

            if (row < 0 || col < 0) {
                return excel_error::cell_out_of_range;
            }

            cell_data data;
            data.value = "";
            data.formula = formula;

            cells_[{row, col}] = data;

            if (row > max_row_) max_row_ = row;
            if (col > max_col_) max_col_ = col;

            is_modified_ = true;
            return excel_error::success;
        }

        inline std::pair<std::vector<sheet_info>, excel_error> excel_workbook::get_sheets() const {
            return {sheets_, excel_error::success};
        }

        inline std::pair<int, excel_error> excel_workbook::get_active_sheet_index() const {
            return {active_sheet_index_, excel_error::success};
        }

        inline std::pair<std::string, excel_error> excel_workbook::get_active_sheet_name() const {
            if (active_sheet_index_ >= 0 && active_sheet_index_ < (int)sheets_.size()) {
                return {sheets_[active_sheet_index_].name, excel_error::success};
            }
            return {"", excel_error::sheet_not_found};
        }

        inline excel_error excel_workbook::extract_zip(const sf::path& zip_path, const sf::path& dest_dir) {
#ifdef _WIN32
            unzFile unzfile = unzOpen(zip_path.string().c_str());
            if (!unzfile) {
                return excel_error::zip_error;
            }

            if (unzGoToFirstFile(unzfile) != UNZ_OK) {
                unzClose(unzfile);
                return excel_error::zip_error;
            }

            do {
                char filename[512];
                unz_file_info file_info;
                if (unzGetCurrentFileInfo(unzfile, &file_info, filename, sizeof(filename), nullptr, 0, nullptr, 0) != UNZ_OK) {
                    continue;
                }

                std::string dest_path = dest_dir.string() + "/" + filename;
                sf::path parent = sf::path(dest_path).parent_path();
                sf::create_directories(parent);

                if (filename[strlen(filename) - 1] != '/') {
                    if (unzOpenCurrentFile(unzfile) == UNZ_OK) {
                        FILE* out = fopen(dest_path.c_str(), "wb");
                        if (out) {
                            char buffer[4096];
                            int bytes;
                            while ((bytes = unzReadCurrentFile(unzfile, buffer, sizeof(buffer))) > 0) {
                                fwrite(buffer, 1, bytes, out);
                            }
                            fclose(out);
                        }
                        unzCloseCurrentFile(unzfile);
                    }
                }
            } while (unzGoToNextFile(unzfile) == UNZ_OK);

            unzClose(unzfile);
#else
            return excel_error::unsupported_feature;
#endif
            return excel_error::success;
        }

        inline excel_error excel_workbook::create_zip(const sf::path& source_dir, const sf::path& zip_path) {
#ifdef _WIN32
            if (sf::exists(zip_path)) {
                sf::remove(zip_path);
            }

            zipFile zipfile = zipOpen(zip_path.string().c_str(), APPEND_STATUS_CREATE);
            if (!zipfile) {
                return excel_error::zip_error;
            }

            int file_count = 0;
            for (const auto& entry : sf::recursive_directory_iterator(source_dir)) {
                if (entry.is_regular_file()) {
                    std::string full_path = entry.path().string();
                    std::string relative_path = full_path.substr(source_dir.string().length() + 1);
                    std::replace(relative_path.begin(), relative_path.end(), '\\', '/');

                    print(MES::_log, "<office::excel> 添加到ZIP: " + relative_path);

                    zip_fileinfo zi = {};
                    int err = zipOpenNewFileInZip(zipfile, relative_path.c_str(), &zi, nullptr, 0, nullptr, 0, nullptr, Z_DEFLATED, Z_DEFAULT_COMPRESSION);

                    if (err == ZIP_OK) {
                        FILE* in = fopen(full_path.c_str(), "rb");
                        if (in) {
                            char buffer[4096];
                            size_t bytes;
                            while ((bytes = fread(buffer, 1, sizeof(buffer), in)) > 0) {
                                zipWriteInFileInZip(zipfile, buffer, (unsigned)bytes);
                            }
                            fclose(in);
                        }
                        zipCloseFileInZip(zipfile);
                        file_count++;
                    }
                }
            }

            zipClose(zipfile, nullptr);
            print(MES::_log, "<office::excel> ZIP打包完成，共添加 " + std::to_string(file_count) + " 个文件");
#else
            return excel_error::unsupported_feature;
#endif
            return excel_error::success;
        }

        inline excel_error excel_workbook::parse_workbook_xml() {
            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "xl/workbook.xml").string().c_str());
            if (!result) {
                return excel_error::parse_error;
            }

            sheets_.clear();
            pugi::xml_node workbook = doc.child("workbook");
            if (!workbook) {
                return excel_error::parse_error;
            }

            pugi::xml_node sheets = workbook.child("sheets");
            if (!sheets) {
                return excel_error::parse_error;
            }

            int sheet_index = 0;
            for (pugi::xml_node sheet : sheets.children("sheet")) {
                sheet_info info;
                info.name = sheet.attribute("name").value();
                info.index = sheet_index;
                info.is_active = (sheet.attribute("tabSelected").as_int() == 1);
                sheets_.push_back(info);
                sheet_index++;
            }

            return excel_error::success;
        }

        inline excel_error excel_workbook::parse_sheet_xml(int sheet_index) {
            std::string sheet_file = (temp_dir_ / "xl/worksheets").string() + "/sheet" + std::to_string(sheet_index + 1) + ".xml";

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file(sheet_file.c_str());
            if (!result) {
                return excel_error::parse_error;
            }

            pugi::xml_node worksheet = doc.child("worksheet");
            if (!worksheet) {
                return excel_error::parse_error;
            }

            pugi::xml_node sheetData = worksheet.child("sheetData");
            if (!sheetData) {
                return excel_error::success;
            }

            for (pugi::xml_node row : sheetData.children("row")) {
                int row_num = row.attribute("r").as_int(1) - 1;

                for (pugi::xml_node c : row.children("c")) {
                    std::string ref = c.attribute("r").value();
                    cell_position pos = cell_position::from_string(ref);

                    pugi::xml_node v = c.child("v");
                    pugi::xml_node f = c.child("f");

                    cell_data data;
                    if (v) {
                        data.value = v.child_value();
                    }
                    if (f) {
                        data.formula = f.child_value();
                    }

                    cells_[{pos.row, pos.col}] = data;

                    if (pos.row > max_row_) max_row_ = pos.row;
                    if (pos.col > max_col_) max_col_ = pos.col;
                }
            }

            return excel_error::success;
        }

        inline excel_error excel_workbook::update_workbook_xml() {
            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "xl/workbook.xml").string().c_str());
            if (!result) {
                return excel_error::parse_error;
            }

            pugi::xml_node workbook = doc.child("workbook");
            if (!workbook) {
                return excel_error::parse_error;
            }

            pugi::xml_node sheets = workbook.child("sheets");
            if (!sheets) {
                sheets = workbook.append_child("sheets");
            }

            sheets.remove_children();

            std::string workbook_content = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>)";
            workbook_content += "\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">";
            workbook_content += "<sheets>";
            for (const auto& sheet : sheets_) {
                std::string sheet_entry = "<sheet name=\"" + sheet.name + "\" sheetId=\"" + std::to_string(sheet.index + 1) + "\" r:id=\"rId" + std::to_string(sheet.index + 1) + "\"/>";
                workbook_content += sheet_entry;
            }
            workbook_content += "</sheets></workbook>";

            std::ofstream workbook_file((temp_dir_ / "xl/workbook.xml").string());
            workbook_file << workbook_content;
            workbook_file.close();

            return excel_error::success;
        }

        inline excel_error excel_workbook::update_sheet_xml(int sheet_index) {
            pugi::xml_document doc;
            pugi::xml_node sheet_decl = doc.prepend_child(pugi::node_declaration);
            sheet_decl.append_attribute("version").set_value("1.0");
            sheet_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node worksheet = doc.append_child("worksheet");
            worksheet.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/spreadsheetml/2006/main");
            worksheet.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");

            pugi::xml_node sheetViews = worksheet.append_child("sheetViews");
            pugi::xml_node sheetView = sheetViews.append_child("sheetView");
            sheetView.append_attribute("tabSelected").set_value(sheet_index == active_sheet_index_ ? 1 : 0);
            sheetView.append_attribute("workbookViewId").set_value(0);

            pugi::xml_node cols = worksheet.append_child("cols");
            for (int c = 0; c <= max_col_; c++) {
                pugi::xml_node col = cols.append_child("col");
                col.append_attribute("min").set_value(c + 1);
                col.append_attribute("max").set_value(c + 1);
                col.append_attribute("width").set_value(9);
                col.append_attribute("style").set_value(0);
            }

            pugi::xml_node sheetData = worksheet.append_child("sheetData");

            for (const auto& cell : cells_) {
                int row = cell.first.first;
                int col = cell.first.second;
                const cell_data& data = cell.second;

                pugi::xml_node row_node;
                bool found_row = false;
                for (pugi::xml_node r : sheetData.children("row")) {
                    if (r.attribute("r").as_int() == row + 1) {
                        row_node = r;
                        found_row = true;
                        break;
                    }
                }

                if (!found_row) {
                    row_node = sheetData.append_child("row");
                    row_node.append_attribute("r").set_value(row + 1);
                }

                pugi::xml_node c_node = row_node.append_child("c");
                c_node.append_attribute("r").set_value(cell_position{row, col}.to_string().c_str());

                if (!data.formula.empty()) {
                    pugi::xml_node f_node = c_node.append_child("f");
                    f_node.append_child(pugi::node_pcdata).set_value(data.formula.c_str());
                    f_node.append_attribute("t").set_value("exp");
                }

                if (!data.value.empty()) {
                    bool is_number = true;
                    for (char c : data.value) {
                        if (!isdigit(c) && c != '.' && c != '-') {
                            is_number = false;
                            break;
                        }
                    }

                    if (is_number) {
                        pugi::xml_node v_node = c_node.append_child("v");
                        v_node.append_child(pugi::node_pcdata).set_value(data.value.c_str());
                    } else {
                        int string_index = -1;
                        for (size_t i = 0; i < shared_strings_.size(); i++) {
                            if (shared_strings_[i] == data.value) {
                                string_index = i;
                                break;
                            }
                        }
                        if (string_index == -1) {
                            string_index = shared_strings_.size();
                            shared_strings_.push_back(data.value);
                        }
                        c_node.append_attribute("t").set_value("s");
                        pugi::xml_node v_node = c_node.append_child("v");
                        v_node.append_child(pugi::node_pcdata).set_value(std::to_string(string_index).c_str());
                    }
                }
            }

            std::string sheet_file = (temp_dir_ / "xl/worksheets").string() + "/sheet" + std::to_string(sheet_index + 1) + ".xml";
            if (!doc.save_file(sheet_file.c_str(), "  ")) {
                return excel_error::save_failed;
            }

            return excel_error::success;
        }

        inline excel_error excel_workbook::generate_content_types() {
            pugi::xml_document doc;
            pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
            decl.append_attribute("version").set_value("1.0");
            decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node types = doc.append_child("Types");
            types.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/content-types");

            auto add_override = [&](const char* part_name, const char* content_type) {
                pugi::xml_node override_node = types.append_child("Override");
                override_node.append_attribute("PartName").set_value(part_name);
                override_node.append_attribute("ContentType").set_value(content_type);
            };

            add_override("/xl/workbook.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml");
            add_override("/xl/worksheets/sheet1.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");
            add_override("/xl/sharedStrings.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml");
            add_override("/xl/styles.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml");
            add_override("/xl/theme/theme1.xml", "application/vnd.openxmlformats-officedocument.theme+xml");
            add_override("/docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml");
            add_override("/docProps/app.xml", "application/vnd.openxmlformats-officedocument.extended-properties+xml");

            doc.save_file((temp_dir_ / "Content_Types.xml").string().c_str(), "  ");

            sf::path root_rels_dir = temp_dir_ / "_rels";
            sf::create_directories(root_rels_dir);
            pugi::xml_document root_rels;
            pugi::xml_node root_rel_root = root_rels.append_child("Relationships");
            root_rel_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");
            pugi::xml_node root_rel1 = root_rel_root.append_child("Relationship");
            root_rel1.append_attribute("Id").set_value("rId1");
            root_rel1.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument");
            root_rel1.append_attribute("Target").set_value("xl/workbook.xml");
            pugi::xml_node root_rel2 = root_rel_root.append_child("Relationship");
            root_rel2.append_attribute("Id").set_value("rId2");
            root_rel2.append_attribute("Type").set_value("http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties");
            root_rel2.append_attribute("Target").set_value("docProps/core.xml");
            pugi::xml_node root_rel3 = root_rel_root.append_child("Relationship");
            root_rel3.append_attribute("Id").set_value("rId3");
            root_rel3.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties");
            root_rel3.append_attribute("Target").set_value("docProps/app.xml");
            root_rels.save_file((root_rels_dir / ".rels").string().c_str(), "  ");

            return excel_error::success;
        }

        inline excel_error excel_workbook::generate_workbook_rels() {
            sf::path rels_dir = temp_dir_ / "xl/_rels";
            sf::create_directories(rels_dir);

            pugi::xml_document doc;
            pugi::xml_node relationships = doc.append_child("Relationships");
            relationships.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");

            auto add_relationship = [&](const char* id, const char* type, const char* target) {
                pugi::xml_node rel = relationships.append_child("Relationship");
                rel.append_attribute("Id").set_value(id);
                rel.append_attribute("Type").set_value(type);
                rel.append_attribute("Target").set_value(target);
            };

            add_relationship("rId1", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet", "worksheets/sheet1.xml");
            add_relationship("rId2", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings", "sharedStrings.xml");
            add_relationship("rId3", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles", "styles.xml");
            add_relationship("rId4", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme", "theme/theme1.xml");
            add_relationship("rId5", "http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties", "../docProps/core.xml");
            add_relationship("rId6", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties", "../docProps/app.xml");

            doc.save_file((temp_dir_ / "xl/_rels/workbook.xml.rels").string().c_str(), "  ");

            std::stringstream rels_ss;
            doc.save(rels_ss);
            print(MES::_inf, "<office::excel> workbook.xml.rels内容: " + rels_ss.str());

            sf::path docprops_dir = temp_dir_ / "docProps";
            sf::create_directories(docprops_dir);

            pugi::xml_document core_doc;
            pugi::xml_node core_root = core_doc.append_child("cp:coreProperties");
            core_root.append_attribute("xmlns:cp").set_value("http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
            core_root.append_attribute("xmlns:dc").set_value("http://purl.org/dc/elements/1.1/");
            core_root.append_attribute("xmlns:dcterms").set_value("http://purl.org/dc/terms/");
            core_root.append_attribute("xmlns:xsi").set_value("http://www.w3.org/2001/XMLSchema-instance");
            pugi::xml_node title = core_root.append_child("dc:title");
            title.append_child(pugi::node_pcdata).set_value("Workbook");
            pugi::xml_node creator = core_root.append_child("dc:creator");
            creator.append_child(pugi::node_pcdata).set_value("Office Module");
            core_doc.save_file((docprops_dir / "core.xml").string().c_str(), "  ");

            pugi::xml_document app_doc;
            pugi::xml_node app_root = app_doc.append_child("Properties");
            app_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            app_root.append_attribute("xmlns:vt").set_value("http://schemas.openxmlformats.org/officeDocument/2006/shared-types");
            pugi::xml_node app_name = app_root.append_child("Application");
            app_name.append_child(pugi::node_pcdata).set_value("Office Module");
            pugi::xml_node doc_version = app_root.append_child("DocSecurity");
            doc_version.append_child(pugi::node_pcdata).set_value("0");
            app_doc.save_file((docprops_dir / "app.xml").string().c_str(), "  ");

            return excel_error::success;
        }

        inline excel_error excel_workbook::generate_sheet_rels(int sheet_index) {
            sf::path rels_dir = temp_dir_ / "xl/worksheets/_rels";
            sf::create_directories(rels_dir);

            pugi::xml_document doc;
            pugi::xml_node relationships = doc.append_child("Relationships");
            relationships.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");

            doc.save_file((rels_dir / ("sheet" + std::to_string(sheet_index + 1) + ".xml.rels")).string().c_str(), "  ");
            return excel_error::success;
        }
    }
}
