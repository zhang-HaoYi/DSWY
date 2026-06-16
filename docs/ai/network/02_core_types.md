# 02 — 核心类型系统

> `result<T>`、`tensor_data`、量化类型、二进制解析器、模型元数据

## 错误处理：`result<T>`

**头文件**: `core/error.h`
**命名空间**: `AI::network`

### `network_error` — 错误码枚举

```cpp
enum class network_error {
    success = 0,
    not_initialized,       // 网络未初始化
    invalid_dimension,     // 无效维度
    dimension_mismatch,    // 维度不匹配
    invalid_argument,      // 无效参数
    file_not_found,        // 文件不存在
    file_write_error,      // 文件写入失败
    serialization_error,   // 序列化错误
    gpu_unavailable,       // GPU 不可用
    gpu_error,             // GPU 错误
    numerical_error,       // NaN/Inf 检测
    training_failed,       // 训练失败
    inference_failed,      // 推理失败
    unknown_error          // 未知错误
};

std::string network_error_message(network_error err);  // 错误码 → 描述
```

### `result<T>` — 统一返回值

```cpp
template<typename T>
struct result {
    network_error error = network_error::success;
    std::optional<T> value;
    std::string message;

    bool ok() const;                         // 检查是否成功
    explicit operator bool() const;          // 同上
    const T& value() const;                  // 获取值（调用前检查 ok()）
    T& value();                              // 可写版本
    const T& value_or(const T& def) const;   // 获取值或默认值
    std::string error_string() const;        // 错误描述

    static result success(T val);
    static result failure(network_error err, std::string msg = "");
};

// void 特化（仅成功/失败，无返回值）
template<>
struct result<void> {
    network_error error = network_error::success;
    std::string message;

    bool ok() const;
    static result success();
    static result failure(network_error err, std::string msg = "");
    std::string error_string() const;
};
```

**使用示例**:

```cpp
// 同步调用
auto tensor = core::tensor_data(core::tensor_shape({2, 3}));
if (!tensor.shape().nelements()) {
    return core::result<void>::failure(network_error::invalid_dimension, "空张量");
}

// 函数返回值
core::result<layers::dense_layer> create_layer(int in, int out) {
    if (in <= 0 || out <= 0) {
        return core::result<layers::dense_layer>::failure(
            network_error::invalid_argument, "维度必须为正");
    }
    return core::result<layers::dense_layer>::success(
        layers::dense_layer(in, out));
}
```

---

## 张量类型

**头文件**: `core/tensor.h`
**命名空间**: `AI::network::core`

### `tensor_shape` — 张量维度描述

```cpp
struct tensor_shape {
    std::vector<size_t> dims;

    tensor_shape();
    tensor_shape(std::initializer_list<size_t> init);
    tensor_shape(const std::vector<size_t>& d);

    size_t ndim() const;                        // 维度数
    size_t nelements() const;                   // 元素总数
    size_t nbytes(size_t es = sizeof(float)) const;  // 字节大小
    size_t operator[](size_t i) const;          // 访问维度
    std::string to_string() const;              // "(2, 3, 4)"
    bool operator==(const tensor_shape& other) const;
    bool operator!=(const tensor_shape& other) const;
};
```

### `tensor_location` — 存储位置

```cpp
enum class tensor_location {
    CPU,      // CPU 内存
    GPU,      // GPU 显存
    SHARED    // 共享内存
};
```

### `tensor_info` — 张量元信息

```cpp
struct tensor_info {
    std::string name;
    tensor_shape shape;
    quantization_type dtype = quantization_type::F32;
    tensor_location location = tensor_location::CPU;
    size_t offset = 0;

    size_t nelements() const;
    size_t data_size() const;      // 字节大小
    std::string to_string() const;
};
```

### `tensor_data` — 张量数据容器

```cpp
class tensor_data {
public:
    tensor_data();
    explicit tensor_data(const tensor_shape& shape,
                         quantization_type dtype = quantization_type::F32);
    tensor_data(const tensor_shape& shape, const std::vector<float>& data);

    // 调整大小
    void resize(const tensor_shape& shape, quantization_type dtype = quantization_type::F32);
    void clear();

    // 数据访问
    float* data();
    const float* data() const;
    float& at(size_t i);
    float at(size_t i) const;
    float& at(const std::vector<size_t>& indices);  // 多维索引
    float at(const std::vector<size_t>& indices) const;
    const tensor_shape& shape() const;
    size_t ndim() const;
    size_t nelements() const;
    quantization_type dtype() const;
    size_t size() const;
    size_t nbytes() const;

    // 填充
    void fill(float value);
    void zeros();
    template<typename RNG> void random(RNG& rng, float min_val = -1.0f, float max_val = 1.0f);

    // 张量操作
    tensor_data reshape(const tensor_shape& new_shape) const;
    tensor_data slice(size_t start, size_t end) const;   // 沿第 0 维
    tensor_data transpose() const;                        // 仅 2D

    // 数学运算
    tensor_data operator+(const tensor_data& other) const;  // 逐元素加
    tensor_data operator-(const tensor_data& other) const;  // 逐元素减
    tensor_data operator*(float scalar) const;              // 标量乘
    float dot(const tensor_data& other) const;             // 点积 (1D)
    tensor_data matmul(const tensor_data& other) const;    // 矩阵乘 (2D)
};
```

**工厂函数**:

| 函数 | 说明 | 示例 |
|------|------|------|
| `core::zeros(shape)` | 创建零张量 | `zeros({3, 4})` → 3×4 全零 |
| `core::ones(shape)` | 创建全 1 张量 | `ones({2, 2})` → 2×2 全一 |
| `core::eye(n)` | 创建 n×n 单位矩阵 | `eye(3)` → 3×3 对角线为 1 |

**使用示例**:

```cpp
// 创建张量
auto t = core::tensor_data(core::tensor_shape({2, 3}));
t.fill(1.0f);
t.at({0, 1}) = 5.0f;

// 矩阵乘法
auto A = core::ones({3, 4});
auto B = core::ones({4, 2});
auto C = A.matmul(B);  // shape: {3, 2}

// 重塑
auto d = core::ones({24});
auto reshaped = d.reshape({2, 3, 4});  // shape: {2, 3, 4}
```

---

## 量化类型

**头文件**: `core/quantization.h`
**命名空间**: `AI::network::core`

### `quantization_type` — 量化类型枚举

```cpp
enum class quantization_type {
    F32,        // 32 位浮点
    F16,        // 16 位浮点
    Q8_0,       // 8 位整数量化
    Q4_0,       // 4 位整数量化（block size 32）
    Q4_1,       // 4 位整数量化（改进版）
};
```

### 量化块

```cpp
struct block_q4_0 {
    float d;                        // 量化尺度
    int8_t qs[32];                  // 量化后的值（每字节 2 个）
};

struct block_q4_1 {
    float d, dmin;                  // 量化尺度与最小值
    int8_t qs[32];
};

struct block_q8_0 {
    float d;                        // 量化尺度
    int8_t qs[32];                  // 量化后的值（每字节 1 个）
};
```

### 量化/反量化函数

```cpp
// 量化：float32 → 指定类型
std::vector<uint8_t> quantize_from_f32(const float* data, size_t count,
                                        quantization_type type);

// 反量化：指定类型 → float32
std::vector<float> dequantize_to_f32(const uint8_t* data, size_t count,
                                      quantization_type type);
```

**使用示例**:

```cpp
std::vector<float> weights = {0.1f, 0.2f, -0.3f, 0.4f};

// 量化为 Q4_0
auto quantized = core::quantize_from_f32(weights.data(), weights.size(),
                                          core::quantization_type::Q4_0);

// 反量化回 float32
auto restored = core::dequantize_to_f32(quantized.data(), quantized.size(),
                                          core::quantization_type::Q4_0);
```

---

## 二进制解析器

**头文件**: `core/binary_parser.h`
**命名空间**: `AI::network::core`

### `binary_reader` — 二进制读取器

```cpp
class binary_reader {
public:
    explicit binary_reader(const std::string& filename);

    bool is_open() const;
    bool read_bytes(void* dest, size_t size);
    bool read_int32(int32_t& val);
    bool read_uint32(uint32_t& val);
    bool read_float(float& val);
    bool read_string(std::string& val, size_t length);

    bool seek(size_t offset);
    bool seek_relative(size_t offset);
    size_t tell() const;
    size_t file_size() const;
    bool eof() const;
};
```

### `binary_writer` — 二进制写入器

```cpp
class binary_writer {
public:
    explicit binary_writer(const std::string& filename);

    bool is_open() const;
    bool write_bytes(const void* data, size_t size);
    bool write_int32(int32_t val);
    bool write_uint32(uint32_t val);
    bool write_float(float val);
    bool write_string(const std::string& val);

    bool seek(size_t offset);
    size_t tell() const;
    void flush();
};
```

### 对齐工具

```cpp
size_t aligned_offset(size_t offset, size_t alignment);  // 向上对齐
size_t padding_size(size_t offset, size_t alignment);    // 对齐填充量
bool is_aligned(size_t offset, size_t alignment);        // 检查对齐
```

**使用示例**:

```cpp
// 写入模型文件
core::binary_writer writer("model.bin");
writer.write_uint32(0x4D4E5448);  // 魔数 "MNTH"
writer.write_uint32(2);           // 版本
writer.write_uint32(784);         // 输入维度
writer.write_uint32(10);          // 输出维度

// 读取模型文件
core::binary_reader reader("model.bin");
uint32_t magic, version;
reader.read_uint32(magic);
reader.read_uint32(version);
```

---

## 模型元数据

**头文件**: `core/model_metadata.h`
**命名空间**: `AI::network::core`

### `model_architecture` — 模型架构枚举

```cpp
enum class model_architecture {
    UNKNOWN,
    ANN,            // 人工神经网络
    CONVNET,        // 卷积神经网络
    YOLOV8,         // YOLOv8 目标检测
    GGUF,           // GGUF 语言模型
};
```

### `model_metadata` — 模型元数据

```cpp
struct model_metadata {
    model_architecture architecture = model_architecture::UNKNOWN;
    std::string version = "1.0.0";
    std::string description;
    std::vector<size_t> input_shape;
    std::vector<size_t> output_shape;
    size_t total_params = 0;
    size_t total_bytes = 0;
    std::map<std::string, std::string> extra;  // 自定义扩展字段

    std::string to_json() const;
    static model_metadata from_json(const std::string& json);
};
```

### `model_metadata_builder` — 构建器

```cpp
class model_metadata_builder {
public:
    model_metadata_builder& set_architecture(model_architecture arch);
    model_metadata_builder& set_version(const std::string& ver);
    model_metadata_builder& set_description(const std::string& desc);
    model_metadata_builder& set_input_shape(const std::vector<size_t>& shape);
    model_metadata_builder& set_output_shape(const std::vector<size_t>& shape);
    model_metadata_builder& set_total_params(size_t params);
    model_metadata_builder& add_extra(const std::string& key, const std::string& val);

    model_metadata build() const;
};
```

**使用示例**:

```cpp
auto meta = core::model_metadata_builder()
    .set_architecture(core::model_architecture::ANN)
    .set_version("2.0.0")
    .set_description("MNIST 手写数字分类器")
    .set_input_shape({784})
    .set_output_shape({10})
    .set_total_params(101770)
    .add_extra("framework", "mylib_network")
    .build();

// 序列化
std::string json = meta.to_json();

// 反序列化
auto restored = core::model_metadata::from_json(json);
```
