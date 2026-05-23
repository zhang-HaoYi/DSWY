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
#endif

#include <zlib.h>
#include <zip.h>
#include <unzip.h>
#include <pugixml.hpp>

namespace office {
    namespace powerpoint {

        namespace sf = std::filesystem;

        enum class ppt_error {
            success,
            file_not_found,
            invalid_format,
            parse_error,
            save_failed,
            permission_denied,
            slide_not_found,
            unsupported_feature,
            system_error,
            zip_error,
            xml_error,
            image_not_found
        };

        inline std::string ppt_error_to_string(ppt_error error) {
            switch (error) {
                case ppt_error::success: return "success";
                case ppt_error::file_not_found: return "file not found";
                case ppt_error::invalid_format: return "invalid file format";
                case ppt_error::parse_error: return "parse error";
                case ppt_error::save_failed: return "save failed";
                case ppt_error::permission_denied: return "permission denied";
                case ppt_error::slide_not_found: return "slide not found";
                case ppt_error::unsupported_feature: return "unsupported feature";
                case ppt_error::system_error: return "system error";
                case ppt_error::zip_error: return "zip operation error";
                case ppt_error::xml_error: return "xml operation error";
                case ppt_error::image_not_found: return "image file not found";
                default: return "unknown error";
            }
        }

        struct position {
            int x = 0;
            int y = 0;
            int width = 0;
            int height = 0;
        };

        struct text_box_options {
            std::string font_family = "Calibri";
            int font_size = 18;
            bool bold = false;
            bool italic = false;
            std::string color = "000000";
            int alignment = 0;
        };

        struct image_options {
            int width = 0;
            int height = 0;
            bool maintain_aspect_ratio = true;
        };

        enum class shape_type {
            rectangle,
            ellipse,
            line,
            rounded_rectangle,
            triangle
        };

        struct shape_options {
            shape_type type = shape_type::rectangle;
            std::string fill_color = "4472C4";
            std::string line_color = "000000";
            int line_width = 1;
        };

        struct slide_info {
            int index;
            std::string layout_name;
            bool has_title;
            bool has_content;
        };

        class ppt_presentation {
        public:
            ppt_presentation() = default;
            ~ppt_presentation() {
                cleanup_temp();
            }

            ppt_presentation(const ppt_presentation&) = delete;
            ppt_presentation& operator=(const ppt_presentation&) = delete;
            ppt_presentation(ppt_presentation&&) = default;
            ppt_presentation& operator=(ppt_presentation&&) = default;

            ppt_error new_presentation();
            ppt_error open(const sf::path& file_path);
            ppt_error save(const sf::path& file_path);
            ppt_error save_as(const sf::path& file_path);

            ppt_error add_slide(const std::string& layout_name = "Title and Content");
            ppt_error remove_slide(int index);
            ppt_error duplicate_slide(int index);
            ppt_error move_slide(int from_index, int to_index);

            ppt_error add_title(int slide_index, const std::string& title);
            ppt_error add_text_box(int slide_index, const std::string& text,
                                 const position& pos, const text_box_options& options = {});
            ppt_error add_image(int slide_index, const sf::path& image_path,
                              const position& pos, const image_options& options = {});
            ppt_error add_shape(int slide_index, const position& pos,
                              const shape_options& options = {});

            std::pair<std::vector<slide_info>, ppt_error> get_slides() const;
            std::pair<int, ppt_error> get_slide_count() const;

            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;
            bool is_new_ = false;
            int slide_count_ = 0;
            int image_count_ = 0;

            sf::path temp_dir_;
            std::vector<slide_info> slides_;

            void cleanup_temp();
            ppt_error extract_zip(const sf::path& zip_path, const sf::path& dest_dir);
            ppt_error create_zip(const sf::path& source_dir, const sf::path& zip_path);
            ppt_error parse_ppt_xml();
            ppt_error update_ppt_xml();
            ppt_error generate_content_types();
            ppt_error generate_rels();
            std::string get_shape_name(shape_type type) const;
            std::string to_hex_color(const std::string& color) const;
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

        inline std::string ppt_presentation::get_shape_name(shape_type type) const {
            switch (type) {
                case shape_type::rectangle: return "rect";
                case shape_type::ellipse: return "ellipse";
                case shape_type::line: return "line";
                case shape_type::rounded_rectangle: return "roundRect";
                case shape_type::triangle: return "triangle";
                default: return "rect";
            }
        }

        inline std::string ppt_presentation::to_hex_color(const std::string& color) const {
            if (color.empty()) return "000000";
            if (color.length() == 6) return color;
            if (color.length() == 7 && color[0] == '#') return color.substr(1);
            return "000000";
        }

        inline void ppt_presentation::cleanup_temp() {
            if (!temp_dir_.empty() && sf::exists(temp_dir_)) {
                try {
                    sf::remove_all(temp_dir_);
                } catch (...) {
                }
            }
        }

        inline ppt_error ppt_presentation::new_presentation() {
            cleanup_temp();

            is_new_ = true;
            is_open_ = true;
            is_modified_ = true;
            slide_count_ = 0;
            image_count_ = 0;

            slides_.clear();

            temp_dir_ = sf::current_path() / "res/temp" / ("office_ppt_" + generate_uuid());
            sf::create_directories(temp_dir_);

            generate_content_types();
            generate_rels();

            sf::path ppt_dir = temp_dir_ / "ppt";
            sf::create_directories(ppt_dir);
            sf::path slides_dir = ppt_dir / "slides";
            sf::create_directories(slides_dir);
            sf::path media_dir = ppt_dir / "media";
            sf::create_directories(media_dir);
            sf::path slide_layouts_dir = ppt_dir / "slideLayouts";
            sf::create_directories(slide_layouts_dir);
            sf::path slide_masters_dir = ppt_dir / "slideMasters";
            sf::create_directories(slide_masters_dir);
            sf::path theme_dir = ppt_dir / "theme";
            sf::create_directories(theme_dir);

            pugi::xml_document presentation_doc;
            pugi::xml_node decl = presentation_doc.prepend_child(pugi::node_declaration);
            decl.append_attribute("version").set_value("1.0");
            decl.append_attribute("encoding").set_value("UTF-8");
            decl.append_attribute("standalone").set_value("yes");

            pugi::xml_node presentation = presentation_doc.append_child("p:presentation");
            presentation.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            presentation.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            presentation.append_attribute("xmlns:p").set_value("http://schemas.openxmlformats.org/presentationml/2006/main");

            pugi::xml_node sldSz = presentation.append_child("p:sldSz");
            sldSz.append_attribute("cx").set_value(9144000);
            sldSz.append_attribute("cy").set_value(6858000);

            pugi::xml_node notesSz = presentation.append_child("p:notesSz");
            notesSz.append_attribute("cx").set_value(6858000);
            notesSz.append_attribute("cy").set_value(9144000);

            pugi::xml_node sldIdLst = presentation.append_child("p:sldIdLst");
            pugi::xml_node sldId = sldIdLst.append_child("p:sldId");
            sldId.append_attribute("id").set_value(256);
            sldId.append_attribute("r:id").set_value("rId1");

            presentation_doc.save_file((ppt_dir / "presentation.xml").string().c_str(), "  ");

            pugi::xml_document slide1_doc;
            pugi::xml_node slide1_decl = slide1_doc.prepend_child(pugi::node_declaration);
            slide1_decl.append_attribute("version").set_value("1.0");
            slide1_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node slide1 = slide1_doc.append_child("p:sld");
            slide1.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            slide1.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            slide1.append_attribute("xmlns:p").set_value("http://schemas.openxmlformats.org/presentationml/2006/main");

            pugi::xml_node slide1_cSld = slide1.append_child("p:cSld");
            slide1_cSld.append_attribute("name").set_value("Slide 1");

            pugi::xml_node slide1_bg = slide1_cSld.append_child("p:bg");
            pugi::xml_node slide1_bgPr = slide1_bg.append_child("p:bgPr");
            slide1_bgPr.append_attribute("a:schemeClr").set_value("bg1");

            pugi::xml_node slide1_spTree = slide1_cSld.append_child("p:spTree");
            pugi::xml_node slide1_nvGrpSpPr = slide1_spTree.append_child("p:nvGrpSpPr");
            pugi::xml_node slide1_cNvPr = slide1_nvGrpSpPr.append_child("p:cNvPr");
            slide1_cNvPr.append_attribute("id").set_value(1);
            slide1_cNvPr.append_attribute("name").set_value("");
            slide1_nvGrpSpPr.append_child("p:cNvGrpSpPr");
            slide1_nvGrpSpPr.append_child("p:nvPr");
            pugi::xml_node slide1_grpSpPr = slide1_spTree.append_child("p:grpSpPr");
            slide1_grpSpPr.append_child("a:xfrm");

            slide1_doc.save_file((slides_dir / "slide1.xml").string().c_str(), "  ");

            pugi::xml_document slide_master_doc;
            pugi::xml_node sm_decl = slide_master_doc.prepend_child(pugi::node_declaration);
            sm_decl.append_attribute("version").set_value("1.0");
            sm_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node slide_master = slide_master_doc.append_child("p:sldMaster");
            slide_master.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            slide_master.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            slide_master.append_attribute("xmlns:p").set_value("http://schemas.openxmlformats.org/presentationml/2006/main");

            pugi::xml_node cSld = slide_master.append_child("p:cSld");
            pugi::xml_node bg = cSld.append_child("p:bg");
            pugi::xml_node bg_pr = bg.append_child("p:bgPr");

            pugi::xml_node spTree = cSld.append_child("p:spTree");
            pugi::xml_node nvGrpSpPr = spTree.append_child("p:nvGrpSpPr");
            pugi::xml_node cNvPr = nvGrpSpPr.append_child("p:cNvPr");
            cNvPr.append_attribute("id").set_value(1);
            cNvPr.append_attribute("name").set_value("");
            pugi::xml_node nvPr = nvGrpSpPr.append_child("p:nvPr");
            pugi::xml_node ph = nvPr.append_child("p:ph");
            ph.append_attribute("type").set_value("slideMaster");
            pugi::xml_node grpSpPr = spTree.append_child("p:grpSpPr");

            slide_master_doc.save_file((slide_masters_dir / "slideMaster1.xml").string().c_str(), "  ");

            pugi::xml_document slide_layout_doc;
            pugi::xml_node sl_decl = slide_layout_doc.prepend_child(pugi::node_declaration);
            sl_decl.append_attribute("version").set_value("1.0");
            sl_decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node slide_layout = slide_layout_doc.append_child("p:sldLayout");
            slide_layout.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            slide_layout.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            slide_layout.append_attribute("xmlns:p").set_value("http://schemas.openxmlformats.org/presentationml/2006/main");
            slide_layout.append_attribute("type").set_value("blank");
            slide_layout.append_attribute("preserve").set_value("1");

            pugi::xml_node sl_cSld = slide_layout.append_child("p:cSld");
            pugi::xml_node sl_spTree = sl_cSld.append_child("p:spTree");
            pugi::xml_node sl_nvGrpSpPr = sl_spTree.append_child("p:nvGrpSpPr");
            pugi::xml_node sl_cNvPr = sl_nvGrpSpPr.append_child("p:cNvPr");
            sl_cNvPr.append_attribute("id").set_value(1);
            sl_cNvPr.append_attribute("name").set_value("");
            sl_nvGrpSpPr.append_child("p:nvPr");
            sl_spTree.append_child("p:grpSpPr");

            slide_layout_doc.save_file((slide_layouts_dir / "slideLayout1.xml").string().c_str(), "  ");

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

            print(MES::_inf, "<office::ppt> 新建演示文稿成功");
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::open(const sf::path& file_path) {
            if (!sf::exists(file_path)) {
                print(MES::_err, "<office::ppt> 文件不存在: " + file_path.string());
                return ppt_error::file_not_found;
            }

            if (file_path.extension() != ".pptx") {
                print(MES::_err, "<office::ppt> 不是有效的.pptx文件");
                return ppt_error::invalid_format;
            }

            cleanup_temp();

            file_path_ = file_path;
            is_new_ = false;
            is_modified_ = false;

            temp_dir_ = sf::current_path() / "res/temp" / ("office_ppt_" + generate_uuid());
            sf::create_directories(temp_dir_);

            ppt_error err = extract_zip(file_path, temp_dir_);
            if (err != ppt_error::success) {
                print(MES::_err, "<office::ppt> 解压文件失败");
                return err;
            }

            err = parse_ppt_xml();
            if (err != ppt_error::success) {
                print(MES::_war, "<office::ppt> 解析演示文稿部分失败");
            }

            is_open_ = true;
            print(MES::_inf, "<office::ppt> 演示文稿打开成功: " + file_path.string());
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::save(const sf::path& file_path) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            sf::path save_path = file_path.empty() ? file_path_ : file_path;
            return save_as(save_path);
        }

        inline ppt_error ppt_presentation::save_as(const sf::path& file_path) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            ppt_error err = update_ppt_xml();
            if (err != ppt_error::success) {
                return err;
            }

            sf::path zip_path = file_path;
            if (zip_path.extension() != ".pptx") {
                zip_path += ".pptx";
            }

            err = create_zip(temp_dir_, zip_path);
            if (err != ppt_error::success) {
                print(MES::_err, "<office::ppt> 保存文件失败");
                return err;
            }

            file_path_ = zip_path;
            is_modified_ = false;
            print(MES::_inf, "<office::ppt> 演示文稿保存成功: " + zip_path.string());
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::add_slide(const std::string& layout_name) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            slide_count_++;
            int slide_index = slide_count_;

            slide_info info;
            info.index = slide_index - 1;
            info.layout_name = layout_name;
            info.has_title = (layout_name.find("Title") != std::string::npos);
            info.has_content = (layout_name.find("Content") != std::string::npos);
            slides_.push_back(info);

            sf::path slides_dir = temp_dir_ / "ppt/slides";
            sf::create_directories(slides_dir);

            pugi::xml_document slide_doc;
            pugi::xml_node decl = slide_doc.prepend_child(pugi::node_declaration);
            decl.append_attribute("version").set_value("1.0");
            decl.append_attribute("encoding").set_value("UTF-8");

            pugi::xml_node slides = slide_doc.append_child("p:sld");
            slides.append_attribute("xmlns:a").set_value("http://schemas.openxmlformats.org/drawingml/2006/main");
            slides.append_attribute("xmlns:r").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            slides.append_attribute("xmlns:p").set_value("http://schemas.openxmlformats.org/presentationml/2006/main");

            pugi::xml_node cSld = slides.append_child("p:cSld");

            pugi::xml_node bg = cSld.append_child("p:bg");
            pugi::xml_node bg_pr = bg.append_child("p:bgPr");
            pugi::xml_node effect = bg_pr.append_child("a:effectLst");

            pugi::xml_node spTree = cSld.append_child("p:spTree");
            pugi::xml_node nvGrpSpPr = spTree.append_child("p:nvGrpSpPr");
            pugi::xml_node cNvPr = nvGrpSpPr.append_child("p:cNvPr");
            cNvPr.append_attribute("id").set_value(1);
            cNvPr.append_attribute("name").set_value("");
            pugi::xml_node nvPr = nvGrpSpPr.append_child("p:nvPr");
            pugi::xml_node grpSpPr = spTree.append_child("p:grpSpPr");

            pugi::xml_node clrMapOvr = slides.append_child("p:clrMapOvr");
            pugi::xml_node overrideClrMapping = clrMapOvr.append_child("a:overrideClrMapping");

            std::string slide_file = (slides_dir / ("slide" + std::to_string(slide_index) + ".xml")).string();
            slide_doc.save_file(slide_file.c_str(), "  ");

            pugi::xml_document presentation_doc;
            pugi::xml_parse_result result = presentation_doc.load_file((temp_dir_ / "ppt/presentation.xml").string().c_str());
            if (result) {
                pugi::xml_node presentation = presentation_doc.child("p:presentation");
                if (presentation) {
                    pugi::xml_node sldIdLst = presentation.child("p:sldIdLst");
                    if (!sldIdLst) {
                        sldIdLst = presentation.append_child("p:sldIdLst");
                    }

                    pugi::xml_node sldId = sldIdLst.append_child("p:sldId");
                    sldId.append_attribute("id").set_value(256 + slide_index);
                    sldId.append_attribute("r:id").set_value(("rId" + std::to_string(slide_index + 1)).c_str());

                    presentation_doc.save_file((temp_dir_ / "ppt/presentation.xml").string().c_str(), "  ");
                }
            }

            sf::path ppt_rels_path = temp_dir_ / "ppt/_rels/presentation.xml.rels";
            pugi::xml_document ppt_rels_doc;
            pugi::xml_parse_result rels_result = ppt_rels_doc.load_file(ppt_rels_path.string().c_str());
            if (rels_result) {
                pugi::xml_node relationships = ppt_rels_doc.child("Relationships");
                if (relationships) {
                    pugi::xml_node new_rel = relationships.append_child("Relationship");
                    new_rel.append_attribute("Id").set_value(("rId" + std::to_string(slide_index + 1)).c_str());
                    new_rel.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide");
                    new_rel.append_attribute("Target").set_value(("slides/slide" + std::to_string(slide_index) + ".xml").c_str());
                    ppt_rels_doc.save_file(ppt_rels_path.string().c_str(), "  ");
                }
            }

            sf::path rels_dir = temp_dir_ / "ppt/slides/_rels";
            sf::create_directories(rels_dir);

            pugi::xml_document slide_rels_doc;
            pugi::xml_node slide_rels_root = slide_rels_doc.append_child("Relationships");
            slide_rels_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");

            slide_rels_doc.save_file((rels_dir / ("slide" + std::to_string(slide_index) + ".xml.rels")).string().c_str(), "  ");

            is_modified_ = true;
            print(MES::_inf, "<office::ppt> 添加幻灯片: " + std::to_string(slide_index));
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::remove_slide(int index) {
            if (index < 0 || index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            std::string slide_file = (temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(index + 1) + ".xml";
            if (sf::exists(slide_file)) {
                sf::remove(slide_file);
            }

            slides_.erase(slides_.begin() + index);
            slide_count_--;

            is_modified_ = true;
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::duplicate_slide(int index) {
            if (index < 0 || index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            return add_slide("Custom");
        }

        inline ppt_error ppt_presentation::move_slide(int from_index, int to_index) {
            if (from_index < 0 || from_index >= slide_count_ ||
                to_index < 0 || to_index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            is_modified_ = true;
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::add_title(int slide_index, const std::string& title) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            if (slide_index < 0 || slide_index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            pugi::xml_document slide_doc;
            pugi::xml_parse_result result = slide_doc.load_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str());

            if (!result) {
                return ppt_error::parse_error;
            }

            pugi::xml_node sld = slide_doc.child("p:sld");
            if (!sld) {
                return ppt_error::parse_error;
            }

            pugi::xml_node cSld = sld.child("p:cSld");
            if (!cSld) {
                return ppt_error::parse_error;
            }

            pugi::xml_node spTree = cSld.child("p:spTree");
            if (!spTree) {
                spTree = cSld.append_child("p:spTree");
            }

            pugi::xml_node nvGrpSpPr = spTree.child("p:nvGrpSpPr");
            if (!nvGrpSpPr) {
                nvGrpSpPr = spTree.append_child("p:nvGrpSpPr");
            }
            pugi::xml_node cNvPr = nvGrpSpPr.child("p:cNvPr");
            if (!cNvPr) {
                cNvPr = nvGrpSpPr.append_child("p:cNvPr");
                cNvPr.append_attribute("id").set_value(1);
                cNvPr.append_attribute("name").set_value("");
            }
            pugi::xml_node nvPr = nvGrpSpPr.child("p:nvPr");
            if (!nvPr) {
                nvPr = nvGrpSpPr.append_child("p:nvPr");
            }

            pugi::xml_node sp = spTree.append_child("p:sp");
            pugi::xml_node nvSpPr = sp.append_child("p:nvSpPr");
            pugi::xml_node cNvPr_sp = nvSpPr.append_child("p:cNvPr");
            cNvPr_sp.append_attribute("id").set_value(2);
            cNvPr_sp.append_attribute("name").set_value("标题");
            pugi::xml_node nvPr_sp = nvSpPr.append_child("p:nvPr");
            pugi::xml_node ph = nvPr_sp.append_child("p:ph");
            ph.append_attribute("type").set_value("title");

            pugi::xml_node spPr = sp.append_child("p:spPr");
            pugi::xml_node xfrm = spPr.append_child("a:xfrm");
            pugi::xml_node off = xfrm.append_child("a:off");
            off.append_attribute("x").set_value(457200);
            off.append_attribute("y").set_value(274638);
            pugi::xml_node xExt = xfrm.append_child("a:ext");
            xExt.append_attribute("cx").set_value(8229600);
            xExt.append_attribute("cy").set_value(1371600);

            pugi::xml_node txBody = sp.append_child("p:txBody");
            pugi::xml_node bodyPr = txBody.append_child("a:bodyPr");
            bodyPr.append_attribute("lIns").set_value(91440);
            bodyPr.append_attribute("tIns").set_value(45720);
            bodyPr.append_attribute("rIns").set_value(91440);
            bodyPr.append_attribute("bIns").set_value(45720);
            bodyPr.append_attribute("anchor").set_value("t");

            pugi::xml_node lstStyle = txBody.append_child("a:lstStyle");

            pugi::xml_node p = txBody.append_child("a:p");
            pugi::xml_node pPr = p.append_child("a:pPr");
            pPr.append_attribute("algn").set_value("l");

            pugi::xml_node r = p.append_child("a:r");
            pugi::xml_node rPr = r.append_child("a:rPr");
            rPr.append_attribute("sz").set_value(3600);
            rPr.append_attribute("b").set_value(1);
            rPr.append_attribute("cap").set_value("all");

            pugi::xml_node latin = rPr.append_child("a:latin");
            latin.append_attribute("typeface").set_value("Calibri Light");

            pugi::xml_node t = r.append_child("a:t");
            t.append_child(pugi::node_pcdata).set_value(title.c_str());

            if (!slide_doc.save_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str(), "  ")) {
                return ppt_error::save_failed;
            }

            is_modified_ = true;
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::add_text_box(int slide_index, const std::string& text,
                                                        const position& pos, const text_box_options& options) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            if (slide_index < 0 || slide_index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            pugi::xml_document slide_doc;
            pugi::xml_parse_result result = slide_doc.load_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str());

            if (!result) {
                return ppt_error::parse_error;
            }

            pugi::xml_node sld = slide_doc.child("p:sld");
            if (!sld) return ppt_error::parse_error;

            pugi::xml_node cSld = sld.child("p:cSld");
            if (!cSld) return ppt_error::parse_error;

            pugi::xml_node spTree = cSld.child("p:spTree");
            if (!spTree) spTree = cSld.append_child("p:spTree");

            int shape_id = 100 + slide_index * 100 + (int)std::distance(spTree.children("p:sp").begin(), spTree.children("p:sp").end());

            pugi::xml_node sp = spTree.append_child("p:sp");
            pugi::xml_node nvSpPr = sp.append_child("p:nvSpPr");
            pugi::xml_node cNvPr = nvSpPr.append_child("p:cNvPr");
            cNvPr.append_attribute("id").set_value(shape_id);
            cNvPr.append_attribute("name").set_value("文本框 " + std::to_string(shape_id - 99));
            pugi::xml_node nvPr = nvSpPr.append_child("p:nvPr");

            pugi::xml_node spPr = sp.append_child("p:spPr");
            pugi::xml_node xfrm = spPr.append_child("a:xfrm");
            pugi::xml_node off = xfrm.append_child("a:off");
            off.append_attribute("x").set_value(pos.x * 635);
            off.append_attribute("y").set_value(pos.y * 635);
            pugi::xml_node xExt = xfrm.append_child("a:ext");
            xExt.append_attribute("cx").set_value(pos.width * 635);
            xExt.append_attribute("cy").set_value(pos.height * 635);

            pugi::xml_node prstGeom = spPr.append_child("a:prstGeom");
            prstGeom.append_attribute("prst").set_value("rect");
            pugi::xml_node avLst = prstGeom.append_child("a:avLst");

            pugi::xml_node txBody = sp.append_child("p:txBody");
            pugi::xml_node bodyPr = txBody.append_child("a:bodyPr");
            bodyPr.append_attribute("lIns").set_value(91440);
            bodyPr.append_attribute("tIns").set_value(45720);
            bodyPr.append_attribute("rIns").set_value(91440);
            bodyPr.append_attribute("bIns").set_value(45720);

            pugi::xml_node lstStyle = txBody.append_child("a:lstStyle");

            pugi::xml_node p = txBody.append_child("a:p");
            pugi::xml_node pPr = p.append_child("a:pPr");
            const char* align_vals[] = {"l", "ctr", "r"};
            pPr.append_attribute("algn").set_value(align_vals[options.alignment % 3]);

            pugi::xml_node r = p.append_child("a:r");
            pugi::xml_node rPr = r.append_child("a:rPr");
            rPr.append_attribute("sz").set_value(options.font_size * 100);
            if (options.bold) rPr.append_attribute("b").set_value(1);
            if (options.italic) rPr.append_attribute("i").set_value(1);

            pugi::xml_node solidFill = rPr.append_child("a:solidFill");
            pugi::xml_node srgbClr = solidFill.append_child("a:srgbClr");
            srgbClr.append_attribute("val").set_value(to_hex_color(options.color).c_str());

            pugi::xml_node latin = rPr.append_child("a:latin");
            latin.append_attribute("typeface").set_value(options.font_family.c_str());

            pugi::xml_node t = r.append_child("a:t");
            t.append_child(pugi::node_pcdata).set_value(text.c_str());

            if (!slide_doc.save_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str(), "  ")) {
                return ppt_error::save_failed;
            }

            is_modified_ = true;
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::add_image(int slide_index, const sf::path& image_path,
                                                    const position& pos, const image_options& options) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            if (!sf::exists(image_path)) {
                print(MES::_err, "<office::ppt> 图片文件不存在: " + image_path.string());
                return ppt_error::image_not_found;
            }

            if (slide_index < 0 || slide_index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            std::string ext = image_path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            std::string media_type;
            if (ext == ".png") media_type = "image/png";
            else if (ext == ".jpg" || ext == ".jpeg") media_type = "image/jpeg";
            else if (ext == ".gif") media_type = "image/gif";
            else if (ext == ".bmp") media_type = "image/bmp";
            else {
                return ppt_error::unsupported_feature;
            }

            image_count_++;
            std::string image_name = "image" + std::to_string(image_count_) + ext;

            sf::path media_dir = temp_dir_ / "ppt/media";
            sf::create_directories(media_dir);
            sf::path dest_image = media_dir / image_name;

            try {
                sf::copy_file(image_path, dest_image, sf::copy_options::overwrite_existing);
            } catch (...) {
                return ppt_error::system_error;
            }

            pugi::xml_document slide_doc;
            pugi::xml_parse_result result = slide_doc.load_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str());

            if (!result) {
                return ppt_error::parse_error;
            }

            pugi::xml_node sld = slide_doc.child("p:sld");
            if (!sld) return ppt_error::parse_error;

            pugi::xml_node cSld = sld.child("p:cSld");
            if (!cSld) return ppt_error::parse_error;

            pugi::xml_node spTree = cSld.child("p:spTree");
            if (!spTree) spTree = cSld.append_child("p:spTree");

            int shape_id = 100 + slide_index * 100 + (int)std::distance(spTree.children("p:sp").begin(), spTree.children("p:sp").end()) + (int)std::distance(spTree.children("p:pic").begin(), spTree.children("p:pic").end());

            pugi::xml_node pic = spTree.append_child("p:pic");
            pugi::xml_node nvPicPr = pic.append_child("p:nvPicPr");
            pugi::xml_node cNvPr = nvPicPr.append_child("p:cNvPr");
            cNvPr.append_attribute("id").set_value(shape_id);
            cNvPr.append_attribute("name").set_value(image_name.c_str());
            pugi::xml_node nvPr = nvPicPr.append_child("p:nvPr");

            pugi::xml_node blipFill = pic.append_child("p:blipFill");
            pugi::xml_node blip = blipFill.append_child("a:blip");
            blip.append_attribute("r:embed").set_value(("rIdimg" + std::to_string(image_count_)).c_str());
            pugi::xml_node stretch = blipFill.append_child("a:stretch");
            stretch.append_child("a:fillRect");

            pugi::xml_node spPr = pic.append_child("p:spPr");
            pugi::xml_node xfrm = spPr.append_child("a:xfrm");
            pugi::xml_node off = xfrm.append_child("a:off");
            off.append_attribute("x").set_value(pos.x * 635);
            off.append_attribute("y").set_value(pos.y * 635);
            pugi::xml_node xExt = xfrm.append_child("a:ext");
            xExt.append_attribute("cx").set_value((pos.width > 0 ? pos.width : 1000) * 635);
            xExt.append_attribute("cy").set_value((pos.height > 0 ? pos.height : 1000) * 635);

            pugi::xml_node prstGeom = spPr.append_child("a:prstGeom");
            prstGeom.append_attribute("prst").set_value("rect");

            if (!slide_doc.save_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str(), "  ")) {
                return ppt_error::save_failed;
            }

            pugi::xml_document rels_doc;
            std::string rels_file = (temp_dir_ / "ppt/slides/_rels").string() + "/slide" + std::to_string(slide_index + 1) + ".xml.rels";
            pugi::xml_parse_result rels_result = rels_doc.load_file(rels_file.c_str());
            if (!rels_result) {
                rels_doc.append_child("Relationships");
            }

            pugi::xml_node relationships = rels_doc.child("Relationships");
            pugi::xml_node new_rel = relationships.append_child("Relationship");
            new_rel.append_attribute("Id").set_value(("rIdimg" + std::to_string(image_count_)).c_str());
            new_rel.append_attribute("Type").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships/image");
            new_rel.append_attribute("Target").set_value(("../media/" + image_name).c_str());

            rels_doc.save_file(rels_file.c_str(), "  ");

            is_modified_ = true;
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::add_shape(int slide_index, const position& pos, const shape_options& options) {
            if (!is_open_) {
                return ppt_error::system_error;
            }

            if (slide_index < 0 || slide_index >= slide_count_) {
                return ppt_error::slide_not_found;
            }

            pugi::xml_document slide_doc;
            pugi::xml_parse_result result = slide_doc.load_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str());

            if (!result) {
                return ppt_error::parse_error;
            }

            pugi::xml_node sld = slide_doc.child("p:sld");
            if (!sld) return ppt_error::parse_error;

            pugi::xml_node cSld = sld.child("p:cSld");
            if (!cSld) return ppt_error::parse_error;

            pugi::xml_node spTree = cSld.child("p:spTree");
            if (!spTree) spTree = cSld.append_child("p:spTree");

            int shape_id = 100 + slide_index * 100 + (int)std::distance(spTree.children("p:sp").begin(), spTree.children("p:sp").end());

            pugi::xml_node sp = spTree.append_child("p:sp");
            pugi::xml_node nvSpPr = sp.append_child("p:nvSpPr");
            pugi::xml_node cNvPr = nvSpPr.append_child("p:cNvPr");
            cNvPr.append_attribute("id").set_value(shape_id);
            cNvPr.append_attribute("name").set_value(get_shape_name(options.type).c_str());
            pugi::xml_node nvPr = nvSpPr.append_child("p:nvPr");

            pugi::xml_node spPr = sp.append_child("p:spPr");
            pugi::xml_node xfrm = spPr.append_child("a:xfrm");
            pugi::xml_node off = xfrm.append_child("a:off");
            off.append_attribute("x").set_value(pos.x * 635);
            off.append_attribute("y").set_value(pos.y * 635);
            pugi::xml_node xExt = xfrm.append_child("a:ext");
            xExt.append_attribute("cx").set_value(pos.width * 635);
            xExt.append_attribute("cy").set_value(pos.height * 635);

            pugi::xml_node prstGeom = spPr.append_child("a:prstGeom");
            prstGeom.append_attribute("prst").set_value(get_shape_name(options.type).c_str());
            pugi::xml_node avLst = prstGeom.append_child("a:avLst");

            pugi::xml_node solidFill = spPr.append_child("a:solidFill");
            pugi::xml_node srgbClr = solidFill.append_child("a:srgbClr");
            srgbClr.append_attribute("val").set_value(to_hex_color(options.fill_color).c_str());

            if (options.line_width > 0) {
                pugi::xml_node ln = spPr.append_child("a:ln");
                ln.append_attribute("w").set_value(options.line_width * 12700);
                pugi::xml_node solidFillLn = ln.append_child("a:solidFill");
                pugi::xml_node srgbClrLn = solidFillLn.append_child("a:srgbClr");
                srgbClrLn.append_attribute("val").set_value(to_hex_color(options.line_color).c_str());
            }

            if (!slide_doc.save_file(
                ((temp_dir_ / "ppt/slides").string() + "/slide" + std::to_string(slide_index + 1) + ".xml").c_str(), "  ")) {
                return ppt_error::save_failed;
            }

            is_modified_ = true;
            return ppt_error::success;
        }

        inline std::pair<std::vector<slide_info>, ppt_error> ppt_presentation::get_slides() const {
            return {slides_, ppt_error::success};
        }

        inline std::pair<int, ppt_error> ppt_presentation::get_slide_count() const {
            return {slide_count_, ppt_error::success};
        }

        inline ppt_error ppt_presentation::extract_zip(const sf::path& zip_path, const sf::path& dest_dir) {
#ifdef _WIN32
            unzFile unzfile = unzOpen(zip_path.string().c_str());
            if (!unzfile) {
                return ppt_error::zip_error;
            }

            if (unzGoToFirstFile(unzfile) != UNZ_OK) {
                unzClose(unzfile);
                return ppt_error::zip_error;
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
            return ppt_error::unsupported_feature;
#endif
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::create_zip(const sf::path& source_dir, const sf::path& zip_path) {
#ifdef _WIN32
            zipFile zipfile = zipOpen(zip_path.string().c_str(), APPEND_STATUS_CREATE);
            if (!zipfile) {
                return ppt_error::zip_error;
            }

            for (const auto& entry : sf::recursive_directory_iterator(source_dir)) {
                if (entry.is_regular_file()) {
                    std::string relative_path = entry.path().string();
                    relative_path = relative_path.substr(source_dir.string().length() + 1);
                    std::replace(relative_path.begin(), relative_path.end(), '\\', '/');

                    zipOpenNewFileInZip(zipfile, relative_path.c_str(), nullptr, nullptr, 0, nullptr, 0, nullptr, Z_DEFLATED, Z_DEFAULT_COMPRESSION);

                    FILE* in = fopen(entry.path().string().c_str(), "rb");
                    if (in) {
                        char buffer[4096];
                        int bytes;
                        while ((bytes = fread(buffer, 1, sizeof(buffer), in)) > 0) {
                            zipWriteInFileInZip(zipfile, buffer, bytes);
                        }
                        fclose(in);
                    }

                    zipCloseFileInZip(zipfile);
                }
            }

            zipClose(zipfile, nullptr);
#else
            return ppt_error::unsupported_feature;
#endif
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::parse_ppt_xml() {
            slides_.clear();

            pugi::xml_document doc;
            pugi::xml_parse_result result = doc.load_file((sf::path(temp_dir_) / "ppt/presentation.xml").string().c_str());
            if (!result) {
                return ppt_error::parse_error;
            }

            pugi::xml_node presentation = doc.child("p:presentation");
            if (!presentation) {
                return ppt_error::parse_error;
            }

            pugi::xml_node sldIdLst = presentation.child("p:sldIdLst");
            if (!sldIdLst) {
                return ppt_error::success;
            }

            int slide_index = 0;
            for (pugi::xml_node sldId : sldIdLst.children("p:sldId")) {
                slide_info info;
                info.index = slide_index;
                info.layout_name = "Custom";
                info.has_title = true;
                info.has_content = true;
                slides_.push_back(info);
                slide_index++;
            }

            slide_count_ = slides_.size();
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::update_ppt_xml() {
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::generate_content_types() {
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

            add_override("/ppt/presentation.xml", "application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml");
            add_override("/ppt/slides/slide1.xml", "application/vnd.openxmlformats-officedocument.presentationml.slide+xml");
            add_override("/ppt/slideMasters/slideMaster1.xml", "application/vnd.openxmlformats-officedocument.presentationml.slideMaster+xml");
            add_override("/ppt/slideLayouts/slideLayout1.xml", "application/vnd.openxmlformats-officedocument.presentationml.slideLayout+xml");
            add_override("/ppt/theme/theme1.xml", "application/vnd.openxmlformats-officedocument.theme+xml");
            add_override("/docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml");
            add_override("/docProps/app.xml", "application/vnd.openxmlformats-officedocument.extended-properties+xml");

            doc.save_file((temp_dir_ / "Content_Types.xml").string().c_str(), "  ");
            return ppt_error::success;
        }

        inline ppt_error ppt_presentation::generate_rels() {
            sf::path rels_dir = temp_dir_ / "_rels";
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

            add_relationship("rId1", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument", "ppt/presentation.xml");
            add_relationship("rId2", "http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties", "docProps/core.xml");
            add_relationship("rId3", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties", "docProps/app.xml");

            doc.save_file((temp_dir_ / "_rels/.rels").string().c_str(), "  ");

            sf::path ppt_rels_dir = temp_dir_ / "ppt/_rels";
            sf::create_directories(ppt_rels_dir);

            pugi::xml_document ppt_doc;
            pugi::xml_node ppt_relationships = ppt_doc.append_child("Relationships");
            ppt_relationships.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");

            auto add_ppt_rel = [&](const char* id, const char* type, const char* target) {
                pugi::xml_node rel = ppt_relationships.append_child("Relationship");
                rel.append_attribute("Id").set_value(id);
                rel.append_attribute("Type").set_value(type);
                rel.append_attribute("Target").set_value(target);
            };

            add_ppt_rel("rId1", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide", "slides/slide1.xml");
            add_ppt_rel("rId2", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster", "slideMasters/slideMaster1.xml");
            add_ppt_rel("rId3", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme", "theme/theme1.xml");

            ppt_doc.save_file((temp_dir_ / "ppt/_rels/presentation.xml.rels").string().c_str(), "  ");

            sf::path slides_rels_dir = temp_dir_ / "ppt/slides/_rels";
            sf::create_directories(slides_rels_dir);

            pugi::xml_document slide1_rels_doc;
            pugi::xml_node slide1_rels_root = slide1_rels_doc.append_child("Relationships");
            slide1_rels_root.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/package/2006/relationships");
            slide1_rels_doc.save_file((slides_rels_dir / "slide1.xml.rels").string().c_str(), "  ");

            sf::path docprops_dir = temp_dir_ / "docProps";
            sf::create_directories(docprops_dir);

            pugi::xml_document core_doc;
            pugi::xml_node core_relationships = core_doc.append_child("Properties");
            core_relationships.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            core_relationships.append_attribute("xmlns:cp").set_value("http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
            core_relationships.append_attribute("xmlns:dc").set_value("http://purl.org/dc/elements/1.1/");
            core_relationships.append_attribute("xmlns:dcterms").set_value("http://purl.org/dc/terms/");
            core_relationships.append_attribute("xmlns:xsi").set_value("http://www.w3.org/2001/XMLSchema-instance");
            pugi::xml_node title = core_relationships.append_child("dc:title");
            title.append_child(pugi::node_pcdata).set_value("Presentation");
            pugi::xml_node creator = core_relationships.append_child("dc:creator");
            creator.append_child(pugi::node_pcdata).set_value("Office Module");
            core_doc.save_file((docprops_dir / "core.xml").string().c_str(), "  ");

            pugi::xml_document app_doc;
            pugi::xml_node app_properties = app_doc.append_child("Properties");
            app_properties.append_attribute("xmlns").set_value("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
            app_properties.append_attribute("xmlns:vt").set_value("http://schemas.openxmlformats.org/officeDocument/2006/shared-types");
            pugi::xml_node app_name = app_properties.append_child("Application");
            app_name.append_child(pugi::node_pcdata).set_value("Office Module");
            pugi::xml_node doc_version = app_properties.append_child("DocSecurity");
            doc_version.append_child(pugi::node_pcdata).set_value("0");
            app_doc.save_file((docprops_dir / "app.xml").string().c_str(), "  ");

            return ppt_error::success;
        }
    }
}
