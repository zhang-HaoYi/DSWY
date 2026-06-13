#include "CV_frame/image_hash/hash_database.h"
#include "CV_frame/image_hash/hash_algorithms.h"
#include "CV_frame/image_hash/hash_utils.h"
#include "file/path.hpp"
#include "message/print.hpp"
#include <fstream>
#include <algorithm>
#include <numeric>

namespace CV::image_hash {

hash_database::hash_database(const std::string& name)
    : name_(name) {
    auto root = file::get_executable_path().parent_path() / "res" / "hash_data" / name_;
    if (!fs::exists(root)) {
        fs::create_directories(root);
    }
    db_path_ = root;
    load();
}

uid::UID hash_database::add(const cv::Mat& image) {
    uid::UID uid;
    uid.generate();
    return add(image, uid);
}

uid::UID hash_database::add(const cv::Mat& image, uid::UID uid) {
    combined_hash ch = compute_all(image);
    hash_entry entry;
    entry.uid = uid;
    entry.ahash = ch.ahash;
    entry.dhash = ch.dhash;
    entry.phash = ch.phash;
    entry.chash = ch.chash;

    size_t idx = entries_.size();
    entries_.push_back(entry);

    index_[0][entry.ahash].push_back(idx);
    index_[1][entry.dhash].push_back(idx);
    index_[2][entry.phash].push_back(idx);
    index_[3][entry.chash].push_back(idx);

    return uid;
}

void hash_database::add_batch(const std::vector<std::pair<cv::Mat, uid::UID>>& images) {
    std::vector<hash_entry> new_entries;
    new_entries.reserve(images.size());

    for (auto& [img, uid] : images) {
        combined_hash ch = compute_all(img);
        hash_entry entry;
        entry.uid = uid;
        entry.ahash = ch.ahash;
        entry.dhash = ch.dhash;
        entry.phash = ch.phash;
        entry.chash = ch.chash;
        new_entries.push_back(entry);
    }

    size_t base = entries_.size();
    entries_.insert(entries_.end(), new_entries.begin(), new_entries.end());

    for (size_t i = 0; i < new_entries.size(); ++i) {
        size_t idx = base + i;
        index_[0][new_entries[i].ahash].push_back(idx);
        index_[1][new_entries[i].dhash].push_back(idx);
        index_[2][new_entries[i].phash].push_back(idx);
        index_[3][new_entries[i].chash].push_back(idx);
    }
}

std::vector<search_result> hash_database::find_exact(hash_value hash, hash_type type) const {
    std::vector<search_result> results;
    int t = static_cast<int>(type);
    auto it = index_[t].find(hash);
    if (it == index_[t].end()) return results;

    for (size_t idx : it->second) {
        results.push_back({entries_[idx].uid, 1.0});
    }
    return results;
}

std::vector<search_result> hash_database::find_similar(
    const cv::Mat& image, int threshold, hash_type type) const {
    hash_value query = 0;
    switch (type) {
        case hash_type::average:   query = average_hash(image); break;
        case hash_type::difference: query = difference_hash(image); break;
        case hash_type::perceptual: query = perceptual_hash(image); break;
        case hash_type::color_hist: query = color_hist_hash(image); break;
    }

    const size_t n = entries_.size();
    constexpr size_t block_size = 1024;
    const size_t num_blocks = (n + block_size - 1) / block_size;

    std::vector<std::vector<search_result>> partial(num_blocks);
    auto& pool = thread::get_pool();

    std::vector<thread::task_token<void>> futures;
    for (size_t b = 0; b < num_blocks; ++b) {
        size_t start = b * block_size;
        size_t end = std::min(start + block_size, n);
        futures.push_back(pool.submit([&, start, end, b, query, threshold, type]() {
            for (size_t i = start; i < end; ++i) {
                hash_value h = get_hash(entries_[i], type);
                if (hamming_distance(query, h) <= threshold) {
                    partial[b].push_back({entries_[i].uid, similarity(query, h)});
                }
            }
        }));
    }
    for (auto& f : futures) f.get();

    std::vector<search_result> results;
    for (auto& p : partial)
        results.insert(results.end(), p.begin(), p.end());
    std::sort(results.begin(), results.end(),
              [](const search_result& a, const search_result& b) { return a.score > b.score; });
    return results;
}

std::vector<search_result> hash_database::find_combined(
    const cv::Mat& image, double threshold) const {
    combined_hash query = compute_all(image);

    const size_t n = entries_.size();
    constexpr size_t block_size = 1024;
    const size_t num_blocks = (n + block_size - 1) / block_size;

    std::vector<std::vector<search_result>> partial(num_blocks);
    auto& pool = thread::get_pool();

    std::vector<thread::task_token<void>> futures;
    for (size_t b = 0; b < num_blocks; ++b) {
        size_t start = b * block_size;
        size_t end = std::min(start + block_size, n);
        futures.push_back(pool.submit([&, start, end, b, threshold]() {
            for (size_t i = start; i < end; ++i) {
                combined_hash h = {entries_[i].ahash, entries_[i].dhash,
                                   entries_[i].phash, entries_[i].chash};
                double score = combined_similarity(query, h);
                if (score >= threshold) {
                    partial[b].push_back({entries_[i].uid, score});
                }
            }
        }));
    }
    for (auto& f : futures) f.get();

    std::vector<search_result> results;
    for (auto& p : partial)
        results.insert(results.end(), p.begin(), p.end());
    std::sort(results.begin(), results.end(),
              [](const search_result& a, const search_result& b) { return a.score > b.score; });
    return results;
}

void hash_database::remove(uid::UID uid) {
    auto it = std::find_if(entries_.begin(), entries_.end(),
        [&uid](const hash_entry& e) { return e.uid == uid; });
    if (it == entries_.end()) return;

    size_t idx = std::distance(entries_.begin(), it);
    entries_.erase(it);
    rebuild_index();
}

void hash_database::save() const {
    if (!fs::exists(db_path_)) {
        fs::create_directories(db_path_);
    }
    save_binary(db_path_ / "entries.dat");
}

void hash_database::load() {
    auto entries_path = db_path_ / "entries.dat";
    if (fs::exists(entries_path)) {
        load_binary(entries_path);
    }
}

void hash_database::rebuild_index() {
    for (int i = 0; i < 4; ++i) index_[i].clear();
    for (size_t i = 0; i < entries_.size(); ++i) {
        index_[0][entries_[i].ahash].push_back(i);
        index_[1][entries_[i].dhash].push_back(i);
        index_[2][entries_[i].phash].push_back(i);
        index_[3][entries_[i].chash].push_back(i);
    }
}

void hash_database::save_binary(const fs::path& path) const {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return;

    size_t count = entries_.size();
    ofs.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (auto& e : entries_) {
        long long uid_val = e.uid.get_uid();
        ofs.write(reinterpret_cast<const char*>(&uid_val), sizeof(uid_val));
        ofs.write(reinterpret_cast<const char*>(&e.ahash), sizeof(e.ahash));
        ofs.write(reinterpret_cast<const char*>(&e.dhash), sizeof(e.dhash));
        ofs.write(reinterpret_cast<const char*>(&e.phash), sizeof(e.phash));
        ofs.write(reinterpret_cast<const char*>(&e.chash), sizeof(e.chash));
    }
}

void hash_database::load_binary(const fs::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return;

    size_t count = 0;
    ifs.read(reinterpret_cast<char*>(&count), sizeof(count));

    entries_.clear();
    entries_.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        hash_entry e;
        long long uid_val = 0;
        ifs.read(reinterpret_cast<char*>(&uid_val), sizeof(uid_val));
        ifs.read(reinterpret_cast<char*>(&e.ahash), sizeof(e.ahash));
        ifs.read(reinterpret_cast<char*>(&e.dhash), sizeof(e.dhash));
        ifs.read(reinterpret_cast<char*>(&e.phash), sizeof(e.phash));
        ifs.read(reinterpret_cast<char*>(&e.chash), sizeof(e.chash));
        std::string uid_str = std::to_string(uid_val);
        e.uid.set(uid_str);
        entries_.push_back(e);
    }

    rebuild_index();
}

size_t hash_database::size() const {
    return entries_.size();
}

const std::string& hash_database::name() const {
    return name_;
}

} // namespace CV::image_hash
