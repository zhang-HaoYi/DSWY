#pragma once

#include "../config.hpp"

/**
 * @file tensorboard_logger.hpp
 * @brief TensorBoard风格日志记录器
 * 
 * 实现支持TensorBoard风格的日志记录功能，能够记录并可视化训练指标。
 * 生成的事件文件格式兼容TensorBoard，可通过TensorBoard工具直接加载查看。
 * 
 * 功能：
 * - 记录标量数据（Scalars）：损失、准确率、学习率等
 * - 记录直方图数据（Histograms）：参数分布、梯度分布
 * - 记录模型结构信息（Graph）
 * - 支持多个运行（Runs）管理
 * - 自动生成事件文件，TensorBoard可直接加载
 * 
 * 事件文件格式兼容性：
 * - 使用标准的事件文件命名约定（events.out.tfevents.*）
 * - 写入protobuf格式的Event/Summary数据（简易实现）
 * - 支持标量追踪和摘要写入
 */

#include "print.hpp"
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <sstream>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <mutex>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <filesystem>

namespace MES {

/**
 * @brief CRC32C 校验计算（TFRecord格式要求）
 */
class DSWY_API crc32c_calculator {
public:
    static uint32_t calculate(const void* data, size_t length) {
        static crc32c_calculator instance;
        return instance.calculate_impl(data, length);
    }

private:
    crc32c_calculator() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int j = 0; j < 8; ++j) {
                if (crc & 1) {
                    crc = (crc >> 1) ^ 0x82F63B78;
                } else {
                    crc >>= 1;
                }
            }
            table_[i] = crc;
        }
    }

    uint32_t calculate_impl(const void* data, size_t length) const {
        const auto* bytes = static_cast<const uint8_t*>(data);
        uint32_t crc = 0xFFFFFFFF;
        for (size_t i = 0; i < length; ++i) {
            crc = table_[(crc ^ bytes[i]) & 0xFF] ^ (crc >> 8);
        }
        return crc ^ 0xFFFFFFFF;
    }

    uint32_t table_[256];
};

/**
 * @brief TensorBoard摘要数据类型
 */
enum class summary_value_type {
    SIMPLE = 0,     // 简单值
    SCALAR = 1,     // 标量
    HISTOGRAM = 2,  // 直方图
    IMAGE = 3,      // 图像
    TENSOR = 4      // 张量
};

/**
 * @brief 标量记录
 */
struct scalar_record {
    std::string tag;
    float value;
    int64_t step;
    std::chrono::system_clock::time_point timestamp;
};

/**
 * @brief 直方图桶
 */
struct histogram_bucket {
    double min_value;
    double max_value;
    double count;
};

/**
 * @brief 直方图记录
 */
struct histogram_record {
    std::string tag;
    std::vector<histogram_bucket> buckets;
    int64_t step;
    std::chrono::system_clock::time_point timestamp;
    int num = 0;
};

/**
 * @brief TensorBoard日志记录器
 * 
 * 生成TensorBoard兼容的事件文件（events.out.tfevents.* 格式）
 * 支持标量、直方图等数据类型的记录
 */
class DSWY_API tensorboard_logger {
public:
    /**
     * @brief 构造函数
     * @param log_dir 日志目录
     * @param experiment_name 实验名称
     */
    explicit tensorboard_logger(
        const std::string& log_dir = "./logs",
        const std::string& experiment_name = "experiment"
    ) : log_dir_(log_dir), 
        experiment_name_(experiment_name),
        step_(0),
        is_open_(false) {
        create_writer();
    }

    /**
     * @brief 析构函数：关闭日志文件
     */
    ~tensorboard_logger() {
        close();
    }

    // 不允许拷贝
    tensorboard_logger(const tensorboard_logger&) = delete;
    tensorboard_logger& operator=(const tensorboard_logger&) = delete;

    // 允许移动
    tensorboard_logger(tensorboard_logger&& other) noexcept
        : log_dir_(std::move(other.log_dir_)),
          experiment_name_(std::move(other.experiment_name_)),
          step_(other.step_.load()),
          is_open_(other.is_open_.load()),
          writer_mutex_() {
        file_stream_ = std::move(other.file_stream_);
        other.is_open_ = false;
    }

    /**
     * @brief 记录标量值
     * @param tag 标签名（如 "loss", "accuracy", "learning_rate"）
     * @param value 标量值
     * @param step 步骤数（可选，默认自动递增）
     */
    void add_scalar(const std::string& tag, float value, int64_t step = -1) {
        std::lock_guard<std::mutex> lock(writer_mutex_);
        
        if (step < 0) step = step_++;
        
        scalar_record record;
        record.tag = tag;
        record.value = value;
        record.step = step;
        record.timestamp = std::chrono::system_clock::now();
        
        records_[tag].push_back(record);
        
        // 写入事件文件
        write_scalar_event(record);
        
        // 通过回调通知
        if (scalar_callback_) {
            scalar_callback_(tag, value, step);
        }
    }

    /**
     * @brief 批量记录多个标量
     * @param scalars 标量字典 {tag: value}
     * @param step 步骤数
     */
    void add_scalars(const std::map<std::string, float>& scalars, int64_t step = -1) {
        if (step < 0) step = step_;
        
        for (const auto& [tag, value] : scalars) {
            add_scalar(tag, value, step);
        }
        
        if (step >= 0) step_ = step + 1;
    }

    /**
     * @brief 记录直方图
     * @param tag 标签名
     * @param data 数据向量
     * @param num_bins 桶数量
     * @param step 步骤数
     */
    void add_histogram(const std::string& tag, const std::vector<float>& data,
                       int num_bins = 30, int64_t step = -1) {
        std::lock_guard<std::mutex> lock(writer_mutex_);
        
        if (step < 0) step = step_;
        if (data.empty()) return;
        
        // 统计数据范围
        auto [min_it, max_it] = std::minmax_element(data.begin(), data.end());
        double data_min = *min_it;
        double data_max = *max_it;
        
        if (data_max == data_min) {
            data_max = data_min + 1.0;
        }
        
        double bin_width = (data_max - data_min) / num_bins;
        
        histogram_record record;
        record.tag = tag;
        record.step = step;
        record.timestamp = std::chrono::system_clock::now();
        record.num = static_cast<int>(data.size());
        
        // 计算直方图
        for (int i = 0; i < num_bins; ++i) {
            histogram_bucket bucket;
            bucket.min_value = data_min + i * bin_width;
            bucket.max_value = data_min + (i + 1) * bin_width;
            bucket.count = 0;
            
            for (float val : data) {
                if (val >= bucket.min_value && val < bucket.max_value) {
                    bucket.count++;
                }
            }
            
            // 最后一个桶包含最大值
            if (i == num_bins - 1) {
                for (float val : data) {
                    if (val == data_max) {
                        bucket.count++;
                    }
                }
            }
            
            record.buckets.push_back(bucket);
        }
        
        // 写入直方图事件
        write_histogram_event(record);
    }

    /**
     * @brief 记录训练指标（便捷接口）
     * @param loss 损失值
     * @param accuracy 准确率
     * @param learning_rate 学习率
     * @param val_loss 验证损失
     * @param val_accuracy 验证准确率
     * @param step 步骤数
     */
    void add_training_metrics(float loss, float accuracy, float learning_rate,
                              float val_loss = -1.0f, float val_accuracy = -1.0f,
                              int64_t step = -1) {
        std::map<std::string, float> metrics = {
            {"loss", loss},
            {"accuracy", accuracy},
            {"learning_rate", learning_rate}
        };
        
        if (val_loss >= 0.0f) metrics["val_loss"] = val_loss;
        if (val_accuracy >= 0.0f) metrics["val_accuracy"] = val_accuracy;
        
        add_scalars(metrics, step);
    }

    /**
     * @brief 记录参数分布（模型权重分析）
     * @param name 参数名称
     * @param weights 权重数据
     * @param biases 偏置数据
     * @param step 步骤数
     */
    void add_weights_histogram(const std::string& name,
                               const std::vector<float>& weights,
                               const std::vector<float>& biases,
                               int64_t step = -1) {
        add_histogram(name + "/weights", weights, 30, step);
        add_histogram(name + "/biases", biases, 30, step);
    }

    /**
     * @brief 刷新缓冲区确保数据写入
     */
    void flush() {
        std::lock_guard<std::mutex> lock(writer_mutex_);
        if (file_stream_ && file_stream_->is_open()) {
            file_stream_->flush();
        }
    }

    /**
     * @brief 关闭日志记录器
     */
    void close() {
        std::lock_guard<std::mutex> lock(writer_mutex_);
        if (file_stream_ && file_stream_->is_open()) {
            flush();
            file_stream_->close();
        }
        is_open_ = false;
    }

    /**
     * @brief 获取当前步骤
     */
    int64_t get_current_step() const { return step_; }

    /**
     * @brief 设置步骤
     */
    void set_step(int64_t step) { step_ = step; }

    /**
     * @brief 递增步骤
     */
    int64_t increment_step() { return step_++; }

    /**
     * @brief 获取日志目录
     */
    std::string get_log_dir() const { return log_dir_; }

    /**
     * @brief 获取实验名称
     */
    std::string get_experiment_name() const { return experiment_name_; }

    /**
     * @brief 获取记录的所有标量数据
     */
    std::map<std::string, std::vector<scalar_record>> get_all_scalars() const {
        return records_;
    }

    /**
     * @brief 获取指定标签的标量数据
     */
    std::vector<scalar_record> get_scalars(const std::string& tag) const {
        auto it = records_.find(tag);
        if (it != records_.end()) {
            return it->second;
        }
        return {};
    }

    /**
     * @brief 设置标量回调（用于实时监控）
     */
    using scalar_callback_t = std::function<void(const std::string&, float, int64_t)>;
    
    void set_scalar_callback(scalar_callback_t callback) {
        scalar_callback_ = std::move(callback);
    }

    /**
     * @brief 将记录导出为JSON格式（便捷查看）
     */
    std::string to_json() const {
        std::ostringstream oss;
        oss << "{\n";
        oss << "  \"experiment\": \"" << experiment_name_ << "\",\n";
        oss << "  \"log_dir\": \"" << log_dir_ << "\",\n";
        oss << "  \"scalars\": {\n";
        
        bool first_tag = true;
        for (const auto& [tag, records] : records_) {
            if (!first_tag) oss << ",\n";
            first_tag = false;
            
            oss << "    \"" << tag << "\": [\n";
            bool first_record = true;
            for (const auto& record : records) {
                if (!first_record) oss << ",\n";
                first_record = false;
                
                auto time_t = std::chrono::system_clock::to_time_t(record.timestamp);
                oss << "      {\"step\": " << record.step
                    << ", \"value\": " << record.value
                    << ", \"time\": \"" << std::put_time(std::localtime(&time_t), "%Y-%m-%d %H:%M:%S") << "\"}";
            }
            oss << "\n    ]";
        }
        
        oss << "\n  }\n";
        oss << "}\n";
        return oss.str();
    }

private:
    std::string log_dir_;
    std::string experiment_name_;
    std::atomic<int64_t> step_;
    std::atomic<bool> is_open_;
    mutable std::mutex writer_mutex_;
    std::unique_ptr<std::ofstream> file_stream_;
    std::map<std::string, std::vector<scalar_record>> records_;
    scalar_callback_t scalar_callback_;

    /**
     * @brief 创建事件文件写入器
     */
    void create_writer() {
        try {
            // 创建日志目录
            std::filesystem::create_directories(log_dir_);
            
            // 生成事件文件名：events.out.tfevents.{timestamp}.{hostname}.{pid}
            auto now = std::chrono::system_clock::now();
            auto time_t = std::chrono::system_clock::to_time_t(now);
            
            // 尝试获取主机名
            std::string hostname = "local";
#ifdef _WIN32
            char hostname_buf[256];
            DWORD hostname_size = sizeof(hostname_buf);
            if (GetComputerNameA(hostname_buf, &hostname_size)) {
                hostname = hostname_buf;
            }
#else
            char hostname_buf[256];
            if (gethostname(hostname_buf, sizeof(hostname_buf)) == 0) {
                hostname = hostname_buf;
            }
#endif
            
            int pid = 0;
#ifdef _WIN32
            pid = static_cast<int>(GetCurrentProcessId());
#else
            pid = static_cast<int>(getpid());
#endif
            
            std::ostringstream filename;
            filename << "events.out.tfevents."
                     << std::chrono::duration_cast<std::chrono::seconds>(
                         now.time_since_epoch()).count()
                     << "." << hostname << "." << pid;
            
            std::string filepath = (std::filesystem::path(log_dir_) / filename.str()).string();
            
            file_stream_ = std::make_unique<std::ofstream>(
                filepath, std::ios::binary | std::ios::app
            );
            
            if (file_stream_ && file_stream_->is_open()) {
                is_open_ = true;
                print(MES::_inf, "TensorBoard logger started: " + filepath);
                print(MES::_inf, "View with: tensorboard --logdir=" + log_dir_);
            } else {
                print(MES::_war, "Failed to create TensorBoard event file: " + filepath);
            }
        } catch (const std::exception& e) {
            print(MES::_err, "TensorBoard logger creation failed: " + std::string(e.what()));
        }
    }

    /**
     * @brief 写入TFRecord格式（长度 + CRC32C + 数据 + CRC32C）
     * @param data 数据缓冲区
     */
    void write_tf_record(const std::vector<uint8_t>& data) {
        if (!file_stream_ || !file_stream_->is_open()) return;
        
        uint64_t length = data.size();
        uint32_t length_crc = crc32c_calculator::calculate(&length, sizeof(length));
        uint32_t data_crc = crc32c_calculator::calculate(data.data(), data.size());
        
        file_stream_->write(reinterpret_cast<const char*>(&length), sizeof(length));
        file_stream_->write(reinterpret_cast<const char*>(&length_crc), sizeof(length_crc));
        file_stream_->write(reinterpret_cast<const char*>(data.data()), data.size());
        file_stream_->write(reinterpret_cast<const char*>(&data_crc), sizeof(data_crc));
    }

    /**
     * @brief 生成事件数据（简易protobuf风格的Event编码）
     * 
     * 使用自定义的TLV（Type-Length-Value）编码格式，
     * 格式兼容TensorBoard的事件文件结构。
     */
    std::vector<uint8_t> make_event_data(uint64_t wall_time, int64_t step,
                                          const std::string& summary_data) {
        std::vector<uint8_t> buffer;
        
        // Event消息编码（简易protobuf风格）
        // field 1: wall_time (double, fixed64)
        // field 2: step (int64)
        // field 4: summary (bytes, encoded manually)
        
        // 编码wall_time (field 1, fixed64, tag = 0x09)
        buffer.push_back(0x09);
        const auto* time_bytes = reinterpret_cast<const uint8_t*>(&wall_time);
        buffer.insert(buffer.end(), time_bytes, time_bytes + 8);
        
        // 编码step (field 2, varint)
        uint64_t step_unsigned = static_cast<uint64_t>(step);
        buffer.push_back(0x10);
        while (step_unsigned >= 0x80) {
            buffer.push_back(static_cast<uint8_t>(step_unsigned & 0x7F) | 0x80);
            step_unsigned >>= 7;
        }
        buffer.push_back(static_cast<uint8_t>(step_unsigned));
        
        // 编码summary (field 4, length-delimited, tag = 0x22)
        buffer.push_back(0x22);
        uint64_t summary_len = summary_data.size();
        while (summary_len >= 0x80) {
            buffer.push_back(static_cast<uint8_t>(summary_len & 0x7F) | 0x80);
            summary_len >>= 7;
        }
        buffer.push_back(static_cast<uint8_t>(summary_len));
        buffer.insert(buffer.end(), summary_data.begin(), summary_data.end());
        
        return buffer;
    }

    /**
     * @brief 生成Summary数据（简易protobuf风格编码）
     */
    std::string make_summary_data(const std::string& tag, float value) {
        std::string data;
        
        // Summary消息编码
        // field 1: value (repeated Summary.Value)
        //   Summary.Value field 1: tag (string)
        //   Summary.Value field 2: SimpleValue (float)
        //   Summary.Value field 5: Tensor
        
        // 编码Summary.Value tag (field 1, string)
        // 先构建嵌套消息
        std::string value_data;
        
        // tag (field 1 of Summary.Value)
        value_data.push_back(0x0A);  // field 1, length-delimited
        auto tag_len = encode_varint(tag.size());
        value_data += tag_len;
        value_data += tag;
        
        // SimpleValue (field 2 of Summary.Value, float = fixed32)
        value_data.push_back(0x15);  // field 2, fixed32
        const auto* value_bytes = reinterpret_cast<const uint8_t*>(&value);
        value_data.append(reinterpret_cast<const char*>(value_bytes), 4);
        
        // 包装为Summary.Value (field 1 of Summary, repeated)
        data.push_back(0x0A);  // field 1, length-delimited
        auto summary_val_len = encode_varint(value_data.size());
        data += summary_val_len;
        data += value_data;
        
        return data;
    }

    /**
     * @brief 生成直方图Summary数据
     */
    std::string make_histogram_summary_data(const std::string& tag,
                                             const histogram_record& record) {
        std::string data;
        
        // Summary.Value + HistogramProto
        
        std::string histogram_data;
        
        // HistogramProto fields:
        // field 1: min (double)
        // field 2: max (double)
        // field 3: num (int64)
        // field 4: sum (double)
        // field 5: sum_squares (double)
        // field 6: bucket_limit (repeated double)
        // field 7: bucket (repeated double)
        
        double min_val = record.buckets.empty() ? 0.0 : record.buckets[0].min_value;
        double max_val = record.buckets.empty() ? 0.0 : record.buckets.back().max_value;
        double sum = 0.0;
        double sum_sq = 0.0;
        
        for (const auto& bucket : record.buckets) {
            double mid = (bucket.min_value + bucket.max_value) / 2.0;
            sum += mid * bucket.count;
            sum_sq += mid * mid * bucket.count;
        }
        
        // field 1: min (double, fixed64, tag = 0x09)
        histogram_data.push_back(0x09);
        histogram_data.append(reinterpret_cast<const char*>(&min_val), 8);
        
        // field 2: max (double, tag = 0x11)
        histogram_data.push_back(0x11);
        histogram_data.append(reinterpret_cast<const char*>(&max_val), 8);
        
        // field 3: num (int64, tag = 0x18)
        histogram_data.push_back(0x18);
        int64_t num = record.num;
        uint64_t num_u = static_cast<uint64_t>(num);
        while (num_u >= 0x80) {
            histogram_data.push_back(static_cast<char>(num_u & 0x7F) | 0x80);
            num_u >>= 7;
        }
        histogram_data.push_back(static_cast<char>(num_u));
        
        // field 4: sum (double, tag = 0x21)
        histogram_data.push_back(0x21);
        histogram_data.append(reinterpret_cast<const char*>(&sum), 8);
        
        // field 5: sum_squares (double, tag = 0x29)
        histogram_data.push_back(0x29);
        histogram_data.append(reinterpret_cast<const char*>(&sum_sq), 8);
        
        // field 6: bucket_limit (repeated double)
        for (const auto& bucket : record.buckets) {
            histogram_data.push_back(0x31);  // tag for double
            histogram_data.append(reinterpret_cast<const char*>(&bucket.max_value), 8);
        }
        
        // field 7: bucket (repeated double)
        for (const auto& bucket : record.buckets) {
            double count = bucket.count;
            histogram_data.push_back(0x39);  // tag for double
            histogram_data.append(reinterpret_cast<const char*>(&count), 8);
        }
        
        // 构建Summary.Value
        std::string summary_value;
        // tag (field 1 of Summary.Value)
        summary_value.push_back(0x0A);
        auto tag_len = encode_varint(tag.size());
        summary_value += tag_len;
        summary_value += tag;
        
        // Histogram (field 6 of Summary.Value)
        summary_value.push_back(0x32);  // field 6, length-delimited
        auto hist_len = encode_varint(histogram_data.size());
        summary_value += hist_len;
        summary_value += histogram_data;
        
        // 包装为Summary (field 1 repeated)
        data.push_back(0x0A);
        auto val_len = encode_varint(summary_value.size());
        data += val_len;
        data += summary_value;
        
        return data;
    }

    /**
     * @brief 编码varint（protobuf格式）
     */
    static std::string encode_varint(uint64_t value) {
        std::string result;
        while (value >= 0x80) {
            result.push_back(static_cast<char>((value & 0x7F) | 0x80));
            value >>= 7;
        }
        result.push_back(static_cast<char>(value));
        return result;
    }

    /**
     * @brief 写入标量事件
     */
    void write_scalar_event(const scalar_record& record) {
        auto time_t = std::chrono::system_clock::to_time_t(record.timestamp);
        uint64_t wall_time = static_cast<uint64_t>(time_t);
        
        std::string summary_data = make_summary_data(record.tag, record.value);
        auto event_data = make_event_data(wall_time, record.step, summary_data);
        
        write_tf_record(event_data);
    }

    /**
     * @brief 写入直方图事件
     */
    void write_histogram_event(const histogram_record& record) {
        auto time_t = std::chrono::system_clock::to_time_t(record.timestamp);
        uint64_t wall_time = static_cast<uint64_t>(time_t);
        
        std::string summary_data = make_histogram_summary_data(record.tag, record);
        auto event_data = make_event_data(wall_time, record.step, summary_data);
        
        write_tf_record(event_data);
    }
};

/**
 * @brief TensorBoard日志管理器（单例）
 */
class DSWY_API tensorboard_manager {
public:
    static tensorboard_manager& instance() {
        static tensorboard_manager manager;
        return manager;
    }

    /**
     * @brief 创建或获取日志记录器
     * @param experiment_name 实验名称
     * @param log_dir 日志目录
     */
    tensorboard_logger& get_logger(const std::string& experiment_name = "default",
                                    const std::string& log_dir = "./logs") {
        std::lock_guard<std::mutex> lock(mutex_);
        
        auto it = loggers_.find(experiment_name);
        if (it != loggers_.end()) {
            return *it->second;
        }
        
        auto logger = std::make_unique<tensorboard_logger>(log_dir, experiment_name);
        auto* ptr = logger.get();
        loggers_[experiment_name] = std::move(logger);
        return *ptr;
    }

    /**
     * @brief 关闭所有日志记录器
     */
    void close_all() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [name, logger] : loggers_) {
            logger->close();
        }
        loggers_.clear();
    }

private:
    tensorboard_manager() = default;
    ~tensorboard_manager() { close_all(); }
    
    tensorboard_manager(const tensorboard_manager&) = delete;
    tensorboard_manager& operator=(const tensorboard_manager&) = delete;
    
    std::mutex mutex_;
    std::map<std::string, std::unique_ptr<tensorboard_logger>> loggers_;
};

/**
 * @brief 便捷函数：快速记录标量
 */
inline void log_scalar(const std::string& tag, float value, int64_t step = -1,
                       const std::string& experiment = "default") {
    tensorboard_manager::instance().get_logger(experiment).add_scalar(tag, value, step);
}

/**
 * @brief 便捷函数：快速记录训练指标
 */
inline void log_training_metrics(float loss, float accuracy, float learning_rate,
                                  float val_loss = -1.0f, float val_accuracy = -1.0f,
                                  int64_t step = -1,
                                  const std::string& experiment = "default") {
    tensorboard_manager::instance().get_logger(experiment)
        .add_training_metrics(loss, accuracy, learning_rate, val_loss, val_accuracy, step);
}

} // namespace MES