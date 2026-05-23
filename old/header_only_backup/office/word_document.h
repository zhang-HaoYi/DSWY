#pragma once

#include <iostream>
#include <filesystem>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <sstream>
#include <cstdint>

#include "../message/print.h"
#include "../file/path.h"

#ifdef _WIN32
#include <windows.h>
#include <zlib.h>
#include <zip.h>
#include <unzip.h>
#else
#include <sys/stat.h>
#endif

#include <pugixml.hpp>

namespace office {
    namespace word {

        namespace sf = std::filesystem;

        enum class word_error {
            success,
            file_not_found,
            invalid_format,
            parse_error,
            save_failed,
            permission_denied,
            unsupported_feature,
            system_error,
            zip_error,
            xml_error,
            image_not_found
        };

        inline std::string word_error_to_string(word_error error) {
            switch (error) {
                case word_error::success: return "success";
                case word_error::file_not_found: return "file not found";
                case word_error::invalid_format: return "invalid file format";
                case word_error::parse_error: return "parse error";
                case word_error::save_failed: return "save failed";
                case word_error::permission_denied: return "permission denied";
                case word_error::unsupported_feature: return "unsupported feature";
                case word_error::system_error: return "system error";
                case word_error::zip_error: return "zip operation error";
                case word_error::xml_error: return "xml operation error";
                case word_error::image_not_found: return "image file not found";
                default: return "unknown error";
            }
        }

        struct paragraph_options {
            std::string font_family = "Calibri";
            int font_size = 11;
            bool bold = false;
            bool italic = false;
            bool underline = false;
            std::string color = "000000";
            int alignment = 0;
        };

        struct cell_format {
            std::string background_color = "FFFFFF";
            int border_size = 1;
            std::string border_color = "000000";
            paragraph_options text_options;
        };

        struct image_options {
            int width = 0;
            int height = 0;
            int alignment = 0;
        };

        class word_document {
        public:
            word_document() = default;
            ~word_document() = default;

            word_document(const word_document&) = delete;
            word_document& operator=(const word_document&) = delete;
            word_document(word_document&&) = default;
            word_document& operator=(word_document&&) = default;

            word_error new_document();
            word_error open(const sf::path& file_path);
            word_error save(const sf::path& file_path);
            word_error save_as(const sf::path& file_path);

            word_error add_paragraph(const std::string& text, const paragraph_options& options = {});
            word_error add_heading(const std::string& text, int level = 1);
            word_error add_image(const sf::path& image_path, const image_options& options = {});
            word_error add_table(int rows, int cols, const std::vector<std::vector<std::string>>& data,
                               const std::vector<std::vector<cell_format>>& formats = {});

            std::pair<std::vector<std::string>, word_error> get_paragraphs() const;
            std::pair<std::vector<std::string>, word_error> get_headings() const;

            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;
            bool is_new_ = false;

            sf::path temp_dir_;
            std::vector<std::string> paragraphs_;
            std::vector<std::string> headings_;
            int image_count_ = 0;

            word_error extract_zip(const sf::path& zip_path, const sf::path& dest_dir);
            word_error create_zip(const sf::path& source_dir, const sf::path& zip_path);
            word_error parse_document_xml();
            word_error update_document_xml();
            word_error generate_content_types();
            word_error generate_rels();
            word_error add_image_to_zip(const sf::path& image_path);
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

        inline std::string to_hex_color(const std::string& color) {
            if (color.empty()) return "000000";
            if (color.length() == 6) return color;
            if (color.length() == 7 && color[0] == '#') return color.substr(1);
            return "000000";
        }

        inline word_error word_document::new_document() {
            is_new_ = true;
            is_open_ = true;
            is_modified_ = true;
            paragraphs_.clear();
            headings_.clear();
            image_count_ = 0;

            temp_dir_ = sf::current_path() / "res/temp" / ("office_word_" + generate_uuid());
            sf::create_directories(temp_dir_);

            generate_content_types();
            generate_rels();

            sf::path word_dir = temp_dir_ / "word";
            sf::create_directories(word_dir);
            sf::path media_dir = word_dir / "media";
            sf::create_directories(media_dir);

            pugi::xml_document doc;
            pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
            decl.append_attribute("version").set_value("1.0");
            decl.append_attribute("encoding").set_value("UTF-8");
            decl.append_attribute("standalone").set_value("yes");

            pugi::xml_node wdocument = doc.append_child("w:document");
            wdocument.append_attribute("xmlns:wpc").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingCanvas");
            wdocument.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            wdocument.append_attribute("xmlns:o").set_value("urn:schemas-microsoft-com:office:office");
            wdocument.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            wdocument.append_attribute("xmlns:m").set_value("http://schemas.openxmlformats.org/officeDocument/2006/math");
            wdocument.append_attribute("xmlns:v").set_value("urn:schemas-microsoft-com:vml");
            wdocument.append_attribute("xmlns:wp14").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingDrawing");
            wdocument.append_attribute("xmlns:wp").set_value("http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing");
            wdocument.append_attribute("xmlns:w10").set_value("urn:schemas-microsoft-com:office:word");
            wdocument.append_attribute("xmlns:w").set_value("http://schemas.openxmlformats.org/wordprocessingml/2006/main");
            wdocument.append_attribute("xmlns:w14").set_value("http://schemas.microsoft.com/office/word/2010/wordml");
            wdocument.append_attribute("xmlns:wpg").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingGroup");
            wdocument.append_attribute("xmlns:wpi").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingInk");
            wdocument.append_attribute("xmlns:wne").set_value("http://schemas.microsoft.com/office/word/2006/wordml");
            wdocument.append_attribute("xmlns:wps").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingShape");
            wdocument.append_attribute("mc:Ignorable").set_value("w14 wp15");

            pugi::xml_node body = wdocument.append_child("w:body");
            body.append_child("w:sectPr");

            if (!doc.save_file((word_dir / "document.xml").string().c_str(), "  ")) {
                print(MES::_err, "<office::word> 创建document.xml失败");
                return word_error::save_failed;
            }

            pugi::xml_document styles_doc;
            pugi::xml_node styles_decl = styles_doc.prepend_child(pugi::node_declaration);
            styles_decl.append_attribute("version").set_value("1.0");
            styles_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node wstyles = styles_doc.append_child("w:styles");
            wstyles.append_attribute("xmlns:wpc").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingCanvas");
            wstyles.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            wstyles.append_attribute("xmlns:o").set_value("urn:schemas-microsoft-com:office:office");
            wstyles.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            wstyles.append_attribute("xmlns:m").set_value("http://schemas.openxmlformats.org/officeDocument/2006/math");
            wstyles.append_attribute("xmlns:v").set_value("urn:schemas-microsoft-com:vml");
            wstyles.append_attribute("xmlns:wp14").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingDrawing");
            wstyles.append_attribute("xmlns:wp").set_value("http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing");
            wstyles.append_attribute("xmlns:w10").set_value("urn:schemas-microsoft-com:office:word");
            wstyles.append_attribute("xmlns:w").set_value("http://schemas.openxmlformats.org/wordprocessingml/2006/main");
            wstyles.append_attribute("xmlns:w14").set_value("http://schemas.microsoft.com/office/word/2010/wordml");
            wstyles.append_attribute("xmlns:wpg").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingGroup");
            wstyles.append_attribute("xmlns:wpi").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingInk");
            wstyles.append_attribute("xmlns:wne").set_value("http://schemas.microsoft.com/office/word/2006/wordml");
            wstyles.append_attribute("xmlns:wps").set_value("http://schemas.microsoft.com/office/word/2010/wordprocessingShape");
            wstyles.append_attribute("mc:Ignorable").set_value("w14 wp15");

            styles_doc.save_file((word_dir / "styles.xml").string().c_str(), "  ");

            pugi::xml_document settings_doc;
            pugi::xml_node settings_decl = settings_doc.prepend_child(pugi::node_declaration);
            settings_decl.append_attribute("version").set_value("1.0");
            settings_decl.append_attribute("encoding").set_value("UTF-8");
            pugi::xml_node settings = settings_doc.append_child("w:settings");
            settings.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            settings.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            settings.append_attribute("xmlns:w").set_value("http://schemas.openxmlformats.org/wordprocessingml/2006/main");
            settings.append_attribute("xmlns:w14").set_value("http://schemas.microsoft.com/office/word/2010/wordml");
            settings.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            settings.append_attribute("mc:Ignorable").set_value("w14");
            settings_doc.save_file((word_dir / "settings.xml").string().c_str(), "  ");

            pugi::xml_document websettings_doc;
            pugi::xml_node websettings_decl = websettings_doc.prepend_child(pugi::node_declaration);
            websettings_decl.append_attribute("version").set_value("1.0");
            websettings_decl.append_attribute("encoding").set_value("UTF-8");
            pugi::xml_node websettings = websettings_doc.append_child("w:webSettings");
            websettings.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            websettings.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            websettings.append_attribute("xmlns:w").set_value("http://schemas.openxmlformats.org/wordprocessingml/2006/main");
            websettings.append_attribute("xmlns:w14").set_value("http://schemas.microsoft.com/office/word/2010/wordml");
            websettings.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            websettings.append_attribute("mc:Ignorable").set_value("w14");
            websettings_doc.save_file((word_dir / "webSettings.xml").string().c_str(), "  ");

            pugi::xml_document fonttable_doc;
            pugi::xml_node fonttable_decl = fonttable_doc.prepend_child(pugi::node_declaration);
            fonttable_decl.append_attribute("version").set_value("1.0");
            fonttable_decl.append_attribute("encoding").set_value("UTF-8");
            pugi::xml_node fonttable = fonttable_doc.append_child("w:fonts");
            fonttable.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            fonttable.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            fonttable.append_attribute("xmlns:w").set_value("http://schemas.openxmlformats.org/wordprocessingml/2006/main");
            fonttable.append_attribute("xmlns:w14").set_value("http://schemas.microsoft.com/office/word/2010/wordml");
            fonttable.append_attribute("xmlns:mc").set_value("http://schemas.openxmlformats.org/markup-compatibility/2006");
            fonttable.append_attribute("mc:Ignorable").set_value("w14");
            fonttable_doc.save_file((word_dir / "fontTable.xml").string().c_str(), "  ");

            sf::path theme_dir = word_dir / "theme";
            sf::create_directories(theme_dir);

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

            sf::path root_rels_dir = temp_dir_ / "_rels";
            sf::create_directories(root_rels_dir);
            pugi::xml_document root_rels_doc;
            pugi::xml_node root_rels_root = root_rels_doc.append_child("Relationships");
            root_rels_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");
            pugi::xml_node root_rel1 = root_rels_root.append_child("Relationship");
            root_rel1.append_attribute("Id").set_value("rId1");
            root_rel1.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument");
            root_rel1.append_attribute("Target").set_value("word/document.xml");
            pugi::xml_node root_rel2 = root_rels_root.append_child("Relationship");
            root_rel2.append_attribute("Id").set_value("rId2");
            root_rel2.append_attribute("Type").set_value("http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties");
            root_rel2.append_attribute("Target").set_value("docProps/core.xml");
            pugi::xml_node root_rel3 = root_rels_root.append_child("Relationship");
            root_rel3.append_attribute("Id").set_value("rId3");
            root_rel3.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties");
            root_rel3.append_attribute("Target").set_value("docProps/app.xml");
            root_rels_doc.save_file((root_rels_dir / ".rels").string().c_str(), "  ");

            pugi::xml_document word_rels_doc;
            pugi::xml_node word_rels_root = word_rels_doc.append_child("Relationships");
            word_rels_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");
            sf::path word_rels_dir = word_dir / "_rels";
            sf::create_directories(word_rels_dir);
            sf::path word_rels_path = word_rels_dir / "document.xml.rels";
            print(MES::_inf, "<office::word> 创建word_rels: " + word_rels_path.string());
            word_rels_doc.save_file(word_rels_path.string().c_str(), "  ");
            if (!sf::exists(word_rels_path)) {
                print(MES::_err, "<office::word> word_rels文件创建失败!");
            }

            sf::path docprops_dir = temp_dir_ / "docProps";
            sf::create_directories(docprops_dir);

            pugi::xml_document core_doc;
            pugi::xml_node core_root = core_doc.append_child("cp:coreProperties");
            core_root.append_attribute("xmlns:cp").set_value("http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
            core_root.append_attribute("xmlns:dc").set_value("http://purl.org/dc/elements/1.1/");
            core_root.append_attribute("xmlns:dcterms").set_value("http://purl.org/dc/terms/");
            core_root.append_attribute("xmlns:xsi").set_value("http://www.w3.org/2001/XMLSchema-instance");
            pugi::xml_node dc_title = core_root.append_child("dc:title");
            dc_title.append_child(pugi::node_pcdata).set_value("Document");
            pugi::xml_node dc_creator = core_root.append_child("dc:creator");
            dc_creator.append_child(pugi::node_pcdata).set_value("Office Module");
            core_doc.save_file((docprops_dir / "core.xml").string().c_str(), "  ");

            pugi::xml_document app_doc;
            pugi::xml_node app_root = app_doc.append_child("Properties");
            app_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            app_root.append_attribute("xmlns:vt").set_value("http://schemas.openxmlformats.org/officeDocument/2006/shared-types");
            pugi::xml_node app_name = app_root.append_child("Application");
            app_name.append_child(pugi::node_pcdata).set_value("Office Module");
            app_doc.save_file((docprops_dir / "app.xml").string().c_str(), "  ");

            print(MES::_inf, "<office::word> 新建文档成功: " + temp_dir_.string());
            return word_error::success;
        }

        inline word_error word_document::open(const sf::path& file_path) {
            if (!sf::exists(file_path)) {
                print(MES::_err, "<office::word> 文件不存在: " + file_path.string());
                return word_error::file_not_found;
            }

            if (file_path.extension() != ".docx") {
                print(MES::_err, "<office::word> 不是有效的.docx文件");
                return word_error::invalid_format;
            }

            file_path_ = file_path;
            is_new_ = false;
            is_modified_ = false;

            temp_dir_ = sf::temp_directory_path().string() + "/office_word_" + generate_uuid();
            sf::create_directories(temp_dir_);

            word_error err = extract_zip(file_path, temp_dir_);
            if (err != word_error::success) {
                print(MES::_err, "<office::word> 解压文档失败: " + word_error_to_string(err));
                return err;
            }

            err = parse_document_xml();
            if (err != word_error::success) {
                print(MES::_err, "<office::word> 解析文档失败: " + word_error_to_string(err));
                return err;
            }

            is_open_ = true;
            print(MES::_inf, "<office::word> 文档打开成功: " + file_path.string());
            return word_error::success;
        }

        inline word_error word_document::save(const sf::path& file_path) {
            if (!is_open_) {
                return word_error::system_error;
            }

            sf::path save_path = file_path.empty() ? file_path_ : file_path;
            return save_as(save_path);
        }

        inline word_error word_document::save_as(const sf::path& file_path) {
            if (!is_open_) {
                return word_error::system_error;
            }

            word_error err = update_document_xml();
            if (err != word_error::success) {
                return err;
            }

            sf::path zip_path = file_path;
            if (zip_path.extension() != ".docx") {
                zip_path += ".docx";
            }

            err = create_zip(temp_dir_, zip_path);
            if (err != word_error::success) {
                print(MES::_err, "<office::word> 保存文档失败: " + word_error_to_string(err));
                return err;
            }

            file_path_ = zip_path;
            is_modified_ = false;
            print(MES::_inf, "<office::word> 文档保存成功: " + zip_path.string());
            return word_error::success;
        }

        inline word_error word_document::add_paragraph(const std::string& text, const paragraph_options& options) {
            if (!is_open_) {
                return word_error::system_error;
            }

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "word/document.xml").string().c_str());
            if (!result) {
                return word_error::parse_error;
            }

            pugi::xml_node body = doc.child("w:document").child("w:body");
            pugi::xml_node p = body.prepend_child("w:p");

            pugi::xml_node pPr = p.prepend_child("w:pPr");
            pugi::xml_node pStyle = pPr.append_child("w:pStyle");
            pStyle.append_attribute("w:val").set_value("Normal");

            pugi::xml_node jc = pPr.append_child("w:jc");
            const char* align_vals[] = {"left", "center", "right", "both"};
            jc.append_attribute("w:val").set_value(align_vals[options.alignment % 4]);

            pugi::xml_node r = p.append_child("w:r");
            pugi::xml_node rPr = r.prepend_child("w:rPr");

            if (options.bold) {
                rPr.append_child("w:b");
            }
            if (options.italic) {
                rPr.append_child("w:i");
            }
            if (options.underline) {
                pugi::xml_node u = rPr.append_child("w:u");
                u.append_attribute("w:val").set_value("single");
            }

            pugi::xml_node rFonts = rPr.append_child("w:rFonts");
            rFonts.append_attribute("w:ascii").set_value(options.font_family.c_str());
            rFonts.append_attribute("w:hAnsi").set_value(options.font_family.c_str());

            pugi::xml_node sz = rPr.append_child("w:sz");
            sz.append_attribute("w:val").set_value(options.font_size * 2);

            pugi::xml_node color = rPr.append_child("w:color");
            color.append_attribute("w:val").set_value(to_hex_color(options.color).c_str());

            pugi::xml_node t = r.append_child("w:t");
            t.append_child(pugi::node_pcdata).set_value(text.c_str());

            if (!doc.save_file((temp_dir_ / "word/document.xml").string().c_str(), "  ")) {
                return word_error::save_failed;
            }

            paragraphs_.push_back(text);
            is_modified_ = true;
            return word_error::success;
        }

        inline word_error word_document::add_heading(const std::string& text, int level) {
            if (!is_open_) {
                return word_error::system_error;
            }

            int heading_level = std::max(1, std::min(9, level));

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "word/document.xml").string().c_str());
            if (!result) {
                return word_error::parse_error;
            }

            pugi::xml_node body = doc.child("w:document").child("w:body");
            pugi::xml_node p = body.prepend_child("w:p");

            pugi::xml_node pPr = p.prepend_child("w:pPr");
            pugi::xml_node pStyle = pPr.append_child("w:pStyle");
            pStyle.append_attribute("w:val").set_value(("Heading" + std::to_string(heading_level)).c_str());

            pugi::xml_node r = p.append_child("w:r");
            pugi::xml_node rPr = r.prepend_child("w:rPr");
            rPr.append_child("w:b");

            pugi::xml_node sz = rPr.append_child("w:sz");
            sz.append_attribute("w:val").set_value((16 + heading_level * 4) * 2);

            pugi::xml_node t = r.append_child("w:t");
            t.append_child(pugi::node_pcdata).set_value(text.c_str());

            if (!doc.save_file((temp_dir_ / "word/document.xml").string().c_str(), "  ")) {
                return word_error::save_failed;
            }

            headings_.push_back(text);
            is_modified_ = true;
            return word_error::success;
        }

        inline word_error word_document::add_image(const sf::path& image_path, const image_options& options) {
            if (!is_open_) {
                return word_error::system_error;
            }

            if (!sf::exists(image_path)) {
                print(MES::_err, "<office::word> 图片文件不存在: " + image_path.string());
                return word_error::image_not_found;
            }

            std::string ext = image_path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            std::string media_type;
            if (ext == ".png") media_type = "image/png";
            else if (ext == ".jpg" || ext == ".jpeg") media_type = "image/jpeg";
            else if (ext == ".gif") media_type = "image/gif";
            else if (ext == ".bmp") media_type = "image/bmp";
            else {
                print(MES::_err, "<office::word> 不支持的图片格式: " + ext);
                return word_error::unsupported_feature;
            }

            image_count_++;
            std::string image_name = "image" + std::to_string(image_count_) + ext;

            sf::path media_dir = temp_dir_ / "word/media";
            sf::create_directories(media_dir);
            sf::path dest_image = media_dir / image_name;

            try {
                sf::copy_file(image_path, dest_image, sf::copy_options::overwrite_existing);
            } catch (const std::exception& e) {
                print(MES::_err, "<office::word> 复制图片失败: " + std::string(e.what()));
                return word_error::system_error;
            }

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "word/document.xml").string().c_str());
            if (!result) {
                return word_error::parse_error;
            }

            pugi::xml_node body = doc.child("w:document").child("w:body");
            pugi::xml_node p = body.prepend_child("w:p");

            pugi::xml_node pPr = p.append_child("w:pPr");
            pugi::xml_node jc = pPr.append_child("w:jc");
            const char* align_vals[] = {"left", "center", "right"};
            jc.append_attribute("w:val").set_value(align_vals[options.alignment % 3]);

            pugi::xml_node r = p.append_child("w:r");
            pugi::xml_node drawing = r.append_child("w:drawing");

            pugi::xml_node inline_node = drawing.append_child("wp:inline");
            inline_node.append_attribute("xmlns:wp").set_value("http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing");

            pugi::xml_node extent = inline_node.append_child("wp:extent");
            extent.append_attribute("cx").set_value(options.width > 0 ? options.width * 9144 : 5000000);
            extent.append_attribute("cy").set_value(options.height > 0 ? options.height * 9144 : 5000000);

            pugi::xml_node docPr = inline_node.append_child("wp:docPr");
            docPr.append_attribute("id").set_value(image_count_);
            docPr.append_attribute("name").set_value(image_name.c_str());

            pugi::xml_node blipFill = inline_node.append_child("a:blipFill");
            blipFill.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            pugi::xml_node blip = blipFill.append_child("a:blip");
            blip.append_attribute("r:embed").set_value(("rId" + std::to_string(1000 + image_count_)).c_str());
            blip.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");

            pugi::xml_node stretch = blipFill.append_child("a:stretch");
            stretch.append_child("a:fillRect");

            pugi::xml_node effectExtent = inline_node.append_child("wp:effectExtent");
            effectExtent.append_attribute("l").set_value(19050);
            effectExtent.append_attribute("t").set_value(0);
            effectExtent.append_attribute("r").set_value(0);
            effectExtent.append_attribute("b").set_value(0);

            if (!doc.save_file((temp_dir_ / "word/document.xml").string().c_str(), "  ")) {
                return word_error::save_failed;
            }

            pugi::xml_document rels_doc;
            pugi::xml_parse_result rels_result = rels_doc.load_file((temp_dir_ / "word/_rels/document.xml.rels").string().c_str());
            if (!rels_result) {
                rels_doc.reset();
                pugi::xml_node rels = rels_doc.append_child("Relationships");
                rels.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");
            }

            pugi::xml_node relationships = rels_doc.child("Relationships");
            pugi::xml_node new_rel = relationships.append_child("Relationship");
            new_rel.append_attribute("Id").set_value(("rId" + std::to_string(1000 + image_count_)).c_str());
            new_rel.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/image");
            new_rel.append_attribute("Target").set_value(("media/" + image_name).c_str());

            rels_doc.save_file((temp_dir_ / "word/_rels/document.xml.rels").string().c_str(), "  ");

            pugi::xml_document content_types_doc;
            content_types_doc.load_file((temp_dir_ / "Content_Types.xml").string().c_str());

            pugi::xml_node types = content_types_doc.child("Types");
            bool found_override = false;
            for (auto& override : types.children("Override")) {
                if (std::string(override.attribute("PartName").value()).find("word/media/") != std::string::npos) {
                    found_override = true;
                    break;
                }
            }

            if (!found_override) {
                pugi::xml_node override_node = types.append_child("Override");
                override_node.append_attribute("PartName").set_value(("/word/media/" + image_name).c_str());
                override_node.append_attribute("ContentType").set_value(media_type.c_str());
                content_types_doc.save_file((temp_dir_ / "Content_Types.xml").string().c_str(), "  ");
            }

            is_modified_ = true;
            return word_error::success;
        }

        inline word_error word_document::add_table(int rows, int cols, const std::vector<std::vector<std::string>>& data,
                                                    const std::vector<std::vector<cell_format>>& formats) {
            if (!is_open_) {
                return word_error::system_error;
            }

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "word/document.xml").string().c_str());
            if (!result) {
                return word_error::parse_error;
            }

            pugi::xml_node body = doc.child("w:document").child("w:body");
            pugi::xml_node tbl = body.prepend_child("w:tbl");

            pugi::xml_node tblPr = tbl.prepend_child("w:tblPr");
            pugi::xml_node tblStyle = tblPr.append_child("w:tblStyle");
            tblStyle.append_attribute("w:val").set_value("TableGrid");

            pugi::xml_node tblGrid = tbl.append_child("w:tblGrid");
            for (int c = 0; c < cols; c++) {
                pugi::xml_node gridCol = tblGrid.append_child("w:gridCol");
                gridCol.append_attribute("w:w").set_value(2000);
            }

            for (int r = 0; r < rows; r++) {
                pugi::xml_node tr = tbl.append_child("w:tr");

                for (int c = 0; c < cols; c++) {
                    pugi::xml_node tc = tr.append_child("w:tc");

                    pugi::xml_node tcPr = tc.append_child("w:tcPr");
                    pugi::xml_node tcW = tcPr.append_child("w:tcW");
                    tcW.append_attribute("w:w").set_value(2000);
                    tcW.append_attribute("w:type").set_value("dxa");

                    pugi::xml_node p = tc.append_child("w:p");
                    pugi::xml_node r_elem = p.append_child("w:r");
                    pugi::xml_node t = r_elem.append_child("w:t");

                    std::string cell_text;
                    if (r < (int)data.size() && c < (int)data[r].size()) {
                        cell_text = data[r][c];
                    }
                    t.append_child(pugi::node_pcdata).set_value(cell_text.c_str());
                }
            }

            if (!doc.save_file((temp_dir_ / "word/document.xml").string().c_str(), "  ")) {
                return word_error::save_failed;
            }

            is_modified_ = true;
            return word_error::success;
        }

        inline std::pair<std::vector<std::string>, word_error> word_document::get_paragraphs() const {
            return {paragraphs_, word_error::success};
        }

        inline std::pair<std::vector<std::string>, word_error> word_document::get_headings() const {
            return {headings_, word_error::success};
        }

        inline word_error word_document::extract_zip(const sf::path& zip_path, const sf::path& dest_dir) {
#ifdef _WIN32
            unzFile unzfile = unzOpen(zip_path.string().c_str());
            if (!unzfile) {
                return word_error::zip_error;
            }

            if (unzGoToFirstFile(unzfile) != UNZ_OK) {
                unzClose(unzfile);
                return word_error::zip_error;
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
            return word_error::unsupported_feature;
#endif
            return word_error::success;
        }

        inline word_error word_document::create_zip(const sf::path& source_dir, const sf::path& zip_path) {
#ifdef _WIN32
            if (sf::exists(zip_path)) {
                sf::remove(zip_path);
            }

            zipFile zipfile = zipOpen(zip_path.string().c_str(), APPEND_STATUS_CREATE);
            if (!zipfile) {
                print(MES::_err, "<office::word> 创建ZIP文件失败");
                return word_error::zip_error;
            }

            int file_count = 0;
            for (const auto& entry : sf::recursive_directory_iterator(source_dir)) {
                if (entry.is_regular_file()) {
                    std::string full_path = entry.path().string();
                    std::string relative_path = full_path.substr(source_dir.string().length() + 1);
                    std::replace(relative_path.begin(), relative_path.end(), '\\', '/');

                    print(MES::_inf, "<office::word> 添加文件到ZIP: " + relative_path);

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
            print(MES::_inf, "<office::word> ZIP打包完成，共添加 " + std::to_string(file_count) + " 个文件");
#else
            return word_error::unsupported_feature;
#endif
            return word_error::success;
        }

        inline word_error word_document::parse_document_xml() {
            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((temp_dir_ / "word/document.xml").string().c_str());
            if (!result) {
                return word_error::parse_error;
            }

            paragraphs_.clear();
            headings_.clear();

            pugi::xml_node body = doc.child("w:document").child("w:body");
            if (!body) {
                return word_error::parse_error;
            }

            for (pugi::xml_node p : body.children("w:p")) {
                pugi::xml_node pPr = p.child("w:pPr");
                std::string style_val;

                if (pPr) {
                    pugi::xml_node pStyle = pPr.child("w:pStyle");
                    if (pStyle) {
                        style_val = pStyle.attribute("w:val").value();
                    }
                }

                std::string paragraph_text;
                bool has_text = false;

                for (pugi::xml_node r : p.children("w:r")) {
                    pugi::xml_node t = r.child("w:t");
                    if (t) {
                        paragraph_text += t.child_value();
                        has_text = true;
                    }
                }

                if (has_text) {
                    if (style_val.find("Heading") == 0) {
                        headings_.push_back(paragraph_text);
                    } else {
                        paragraphs_.push_back(paragraph_text);
                    }
                }
            }

            return word_error::success;
        }

        inline word_error word_document::update_document_xml() {
            return word_error::success;
        }

        inline word_error word_document::generate_content_types() {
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

            add_override("/word/document.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml");
            add_override("/word/styles.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml");
            add_override("/word/settings.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml");
            add_override("/word/webSettings.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.webSettings+xml");
            add_override("/word/fontTable.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.fontTable+xml");
            add_override("/word/theme/theme1.xml", "application/vnd.openxmlformats-officedocument.theme+xml");
            add_override("/docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml");
            add_override("/docProps/app.xml", "application/vnd.openxmlformats-officedocument.extended-properties+xml");

            doc.save_file((temp_dir_ / "Content_Types.xml").string().c_str(), "  ");
            return word_error::success;
        }

        inline word_error word_document::generate_rels() {
            return word_error::success;
        }

        inline word_error word_document::add_image_to_zip(const sf::path& image_path) {
            return word_error::success;
        }
    }
}
