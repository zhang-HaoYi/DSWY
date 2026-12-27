/**
 * @file nal.hpp
 * @brief H.264/H.265 Annex-B 起始码切分与 NAL 类型判定（实现细节）
 * @details 只做「切分 + 分类」，不解码码流：
 *          - 支持 3 字节（00 00 01）与 4 字节（00 00 00 01）起始码，前导零按
 *            Annex-B 规范并入起始码；
 *          - 任意切块喂入（跨块缓冲），不假设输入是完整码流；
 *          - 首个起始码之前的脏字节直接丢弃并计数；
 *          - 零长度 NAL（两个起始码紧邻）丢弃并计数；
 *          - flush() 输出尾部残片（可能被截断，调用方自行判定是否可用）；
 *          - 输出 data 默认统一为 4 字节起始码前缀，原始起始码长度另存。
 *
 * 本头属于 detail 层：符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 * 不 include process_pipe/thread_pool，
 * 不使用 comm::shell；不打热路径日志。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../envelope_view.hpp"

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace comm::adb::detail {

/**
 * @brief NAL 单元分类
 * @details 与具体编码格式无关的语义分类；原始 nal_unit_type 另存于 nalu_unit::type。
 */
enum class nalu_kind : std::uint8_t {
    unknown = 0, ///< 未识别（空数据等）
    vps,         ///< H.265 VPS（32）
    sps,         ///< H.264 SPS（7）/ H.265 SPS（33）
    pps,         ///< H.264 PPS（8）/ H.265 PPS（34）
    sei,         ///< H.264 SEI（6）/ H.265 prefix(39)、suffix(40)
    idr,         ///< H.264 IDR（5）/ H.265 IDR_W_RADL(19)、IDR_N_LP(20)
    irap,        ///< H.265 其他 IRAP：BLA(16..18)、CRA(21)
    slice,       ///< 非关键帧 VCL 片
    other,       ///< 其他非 VCL（AUD/EOS/填充/保留）
};

/// nalu_kind 的短名称（日志/断言用）
inline constexpr const char* nalu_kind_name(nalu_kind kind) noexcept {
    switch (kind) {
        case nalu_kind::unknown: return "unknown";
        case nalu_kind::vps: return "vps";
        case nalu_kind::sps: return "sps";
        case nalu_kind::pps: return "pps";
        case nalu_kind::sei: return "sei";
        case nalu_kind::idr: return "idr";
        case nalu_kind::irap: return "irap";
        case nalu_kind::slice: return "slice";
        case nalu_kind::other: return "other";
        default: return "unknown";
    }
}

/// 使 nalu_kind 可直接用于日志与测试断言
inline std::ostream& operator<<(std::ostream& os, nalu_kind kind) {
    os << nalu_kind_name(kind);
    return os;
}

/**
 * @brief 一个完整 NAL 单元
 * @details data 含起始码（normalize 时固定为 4 字节）；payload() 返回去掉起始码的
 *          NAL 字节（首字节即 NAL 头）。
 */
struct nalu_unit {
    nalu_kind kind = nalu_kind::unknown; ///< 语义分类
    std::uint8_t type = 0;               ///< 原始 nal_unit_type
    bool keyframe = false;               ///< 是否关键帧（IDR/IRAP）
    bool parameter_set = false;          ///< 是否参数集（VPS/SPS/PPS）
    std::size_t start_code_size = 0;     ///< 原始起始码字节数（3/4，含前导零）
    std::size_t prefix_size = 0;         ///< data 内起始码前缀长度（normalize 时为 4）
    std::string data;                    ///< 完整 NAL 字节（含起始码）

    /// 不含起始码的 NAL 字节（首字节为 NAL 头）
    std::string_view payload() const noexcept {
        return std::string_view(data).substr(prefix_size);
    }
};

/**
 * @brief Annex-B 流式切分器
 * @details 一个输入流一个实例，非线程安全。用法：
 * @code
 *   detail::annex_b_parser parser(comm::adb::codec::h265);
 *   for (const auto& unit : parser.feed(chunk)) { ... }
 *   for (const auto& unit : parser.flush()) { ... }   // 流结束
 * @endcode
 * 对 png（非 Annex-B 码流）不适用：feed/flush 恒返回空，applicable() == false。
 */
class DSWY_API annex_b_parser {
public:
    /**
     * @brief 构造切分器
     * @param c 码流格式（h264/h265；png 不适用）
     * @param normalize_start_code 输出是否统一为 4 字节起始码前缀（默认 true）
     */
    explicit annex_b_parser(codec c, bool normalize_start_code = true);

    /**
     * @brief 喂入任意切块，返回本次凑齐的完整 NAL 单元
     * @param chunk 输入字节（可为空）
     * @return 完整的 NAL（含起始码）；未凑齐的尾部保留在内部
     */
    std::vector<nalu_unit> feed(std::string_view chunk);

    /**
     * @brief 流结束时输出尾部残片
     * @return 若存在待完成 NAL 则输出一个（其内容可能被截断）；随后清空缓冲
     */
    std::vector<nalu_unit> flush();

    /// 清空缓冲与状态（计数保留）
    void reset() noexcept;

    /// 尚未成帧的待解析字节数
    std::size_t pending_bytes() const noexcept { return buffer_.size(); }

    /// 码流格式
    codec codec_type() const noexcept { return codec_; }

    /// 该格式是否适用 Annex-B 切分（png 不适用）
    bool applicable() const noexcept { return codec_ != codec::png; }

    /// 首个起始码之前被丢弃的脏字节累计
    std::size_t dropped_bytes() const noexcept { return dropped_bytes_; }

    /// 零长度 NAL 丢弃次数
    std::size_t empty_units() const noexcept { return empty_units_; }

    /// 已输出的 NAL 单元数
    std::size_t units() const noexcept { return units_; }

private:
    /// 生成一个输出单元（data 取 buffer_ 的 [0, data_end)）
    nalu_unit make_unit(std::size_t data_end) const;

    codec codec_;
    bool normalize_;
    std::string buffer_;              ///< 从当前起始码（或尾部残片）开始累积
    bool pending_ = false;            ///< 是否已有起始码、正在等待下一个起始码
    std::size_t start_code_size_ = 0; ///< 当前起始码长度（相对 buffer_ 起点）
    std::size_t scan_pos_ = 0;        ///< pending_ 时下次搜索下一个起始码的起点
    std::size_t search_from_ = 0;     ///< 非 pending_ 时搜索首个起始码的起点

    std::size_t dropped_bytes_ = 0;
    std::size_t empty_units_ = 0;
    std::size_t units_ = 0;
};

} // namespace comm::adb::detail
