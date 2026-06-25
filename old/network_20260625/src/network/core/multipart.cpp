/**
 * @file multipart.cpp
 * @brief Multipart/form-data 编码器实现
 */

#include "network/core/multipart.hpp"
#include "network/core/http_types.hpp"
#include <random>
#include <chrono>
#include <sstream>
#include <iomanip>

namespace network::http {

multipart_field multipart_field::text(const std::string& name, const std::string& value) {
    multipart_field f;
    f.name = name;
    f.value = value;
    return f;
}

multipart_field multipart_field::file(const std::string& name, const std::string& filename,
                                     const uint8_t* data, size_t length,
                                     const std::string& content_type) {
    multipart_field f;
    f.name = name;
    f.filename = filename;
    f.content_type = content_type;
    f.data.assign(data, data + length);
    return f;
}

multipart_field multipart_field::file(const std::string& name, const std::string& filename,
                                     const std::string& file_path,
                                     const std::string& content_type) {
    multipart_field f;
    f.name = name;
    f.filename = filename;
    f.content_type = content_type;
    f.file_path = file_path;
    return f;
}

void multipart_encoder::set_boundary(const std::string& boundary) {
    boundary_ = boundary;
}

const std::string& multipart_encoder::get_boundary() const {
    if (boundary_.empty()) {
        boundary_ = generate_boundary();
    }
    return boundary_;
}

void multipart_encoder::add_field(multipart_field field) {
    fields_.push_back(std::move(field));
}

std::string multipart_encoder::content_type() const {
    return std::string(mime::multipart_form_data) + "; boundary=" + get_boundary();
}

std::vector<uint8_t> multipart_encoder::encode() const {
    std::ostringstream oss;
    encode_to(oss);
    std::string s = oss.str();
    return std::vector<uint8_t>(s.begin(), s.end());
}

size_t multipart_encoder::encoded_size() const {
    const std::string& b = get_boundary();
    size_t total = 0;

    for (const auto& field : fields_) {
        total += 2 + b.size() + 2; // --boundary\r\n
        total += 38 + field.name.size() + 2; // Content-Disposition: form-data; name=""\r\n
        if (!field.filename.empty()) {
            total += 12 + field.filename.size() + 2; // filename=""\r\n
        }
        if (!field.content_type.empty()) {
            total += 14 + field.content_type.size() + 2; // Content-Type: ...\r\n
        }
        total += 2; // \r\n
        if (field.filename.empty()) {
            total += field.value.size();
        } else {
            if (!field.file_path.empty()) {
                std::ifstream ifs(field.file_path, std::ios::binary | std::ios::ate);
                if (ifs.is_open()) {
                    total += static_cast<size_t>(ifs.tellg());
                }
            } else {
                total += field.data.size();
            }
        }
        total += 2; // \r\n
    }

    total += 2 + b.size() + 2 + 2; // --boundary--\r\n
    return total;
}

size_t multipart_encoder::encode_to(std::ostream& out) const {
    const std::string& b = get_boundary();

    for (const auto& field : fields_) {
        out << "--" << b << "\r\n";

        // Content-Disposition
        out << "Content-Disposition: form-data; name=\"" << field.name << "\"";
        if (!field.filename.empty()) {
            out << "; filename=\"" << field.filename << "\"";
        }
        out << "\r\n";

        // Content-Type
        if (!field.content_type.empty()) {
            out << "Content-Type: " << field.content_type << "\r\n";
        }

        out << "\r\n";

        // 内容
        if (field.filename.empty()) {
            out << field.value;
        } else {
            if (!field.file_path.empty()) {
                std::ifstream ifs(field.file_path, std::ios::binary);
                if (ifs.is_open()) {
                    char buf[8192];
                    while (ifs.read(buf, sizeof(buf))) {
                        out.write(buf, ifs.gcount());
                    }
                    if (ifs.gcount() > 0) {
                        out.write(buf, ifs.gcount());
                    }
                }
            } else {
                out.write(reinterpret_cast<const char*>(field.data.data()), field.data.size());
            }
        }

        out << "\r\n";
    }

    out << "--" << b << "--\r\n";
    out.flush();
    return static_cast<size_t>(out.tellp());
}

size_t multipart_encoder::encode_to(std::ostream& out, progress_callback progress) const {
    size_t total = encoded_size();
    size_t written = 0;

    const std::string& b = get_boundary();

    for (const auto& field : fields_) {
        std::string part_header;
        part_header += "--" + b + "\r\n";
        part_header += "Content-Disposition: form-data; name=\"" + field.name + "\"";
        if (!field.filename.empty()) {
            part_header += "; filename=\"" + field.filename + "\"";
        }
        part_header += "\r\n";
        if (!field.content_type.empty()) {
            part_header += "Content-Type: " + field.content_type + "\r\n";
        }
        part_header += "\r\n";

        out.write(part_header.data(), part_header.size());
        written += part_header.size();
        if (progress) progress(written, total);

        if (field.filename.empty()) {
            out.write(field.value.data(), field.value.size());
            written += field.value.size();
        } else {
            if (!field.file_path.empty()) {
                std::ifstream ifs(field.file_path, std::ios::binary);
                if (ifs.is_open()) {
                    char buf[8192];
                    while (ifs.read(buf, sizeof(buf))) {
                        size_t count = static_cast<size_t>(ifs.gcount());
                        out.write(buf, count);
                        written += count;
                        if (progress) progress(written, total);
                    }
                    if (ifs.gcount() > 0) {
                        size_t count = static_cast<size_t>(ifs.gcount());
                        out.write(buf, count);
                        written += count;
                        if (progress) progress(written, total);
                    }
                }
            } else {
                out.write(reinterpret_cast<const char*>(field.data.data()), field.data.size());
                written += field.data.size();
            }
        }

        std::string crlf = "\r\n";
        out.write(crlf.data(), crlf.size());
        written += 2;
        if (progress) progress(written, total);
    }

    std::string end = "--" + b + "--\r\n";
    out.write(end.data(), end.size());
    written += end.size();
    out.flush();
    if (progress) progress(written, total);

    return written;
}

std::string multipart_encoder::generate_boundary() {
    static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    std::mt19937 gen(static_cast<unsigned>(now));
    std::uniform_int_distribution<> dis(0, sizeof(chars) - 2);

    std::string boundary = "----MyLibBoundary";
    for (int i = 0; i < 16; ++i) {
        boundary += chars[dis(gen)];
    }
    return boundary;
}

}
