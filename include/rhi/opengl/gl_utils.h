#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../types.h"
#include "glew_init.h"
#include <string>
#include <unordered_map>
#include <cstdio>
#include <utility>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // OpenGL类型转换工具类
    class gl_utils {
    public:
        // 将RHI纹理格式转换为OpenGL内部格式
        static GLenum to_gl_internal_format(texture_format format) {
            static const std::unordered_map<texture_format, GLenum> format_map = {
                // 颜色格式
                {texture_format::r8_unorm, GL_R8},
                {texture_format::r8g8_unorm, GL_RG8},
                {texture_format::r8g8b8a8_unorm, GL_RGBA8},
                {texture_format::r8g8b8a8_srgb, GL_SRGB8_ALPHA8},
                {texture_format::b8g8r8a8_unorm, GL_RGBA8},
                {texture_format::b8g8r8a8_srgb, GL_SRGB8_ALPHA8},
                {texture_format::r16_unorm, GL_R16},
                {texture_format::r16g16_unorm, GL_RG16},
                {texture_format::r16g16b16a16_unorm, GL_RGBA16},
                {texture_format::r16g16b16a16_float, GL_RGBA16F},
                {texture_format::r16g16_float, GL_RG16F},
                {texture_format::r32_float, GL_R32F},
                {texture_format::r32g32_float, GL_RG32F},
                {texture_format::r32g32b32_float, GL_RGB32F},
                {texture_format::r32g32b32a32_float, GL_RGBA32F},
                // 整数格式
                {texture_format::r32_uint, GL_R32UI},
                {texture_format::r32g32_uint, GL_RG32UI},
                // 深度格式
                {texture_format::d16_unorm, GL_DEPTH_COMPONENT16},
                {texture_format::d24_unorm_s8_uint, GL_DEPTH24_STENCIL8},
                {texture_format::d32_float, GL_DEPTH_COMPONENT32F},
                {texture_format::d32_float_s8_uint, GL_DEPTH32F_STENCIL8},
                // 压缩格式
                {texture_format::bc1_rgb_unorm, GL_COMPRESSED_RGB_S3TC_DXT1_EXT},
                {texture_format::bc1_rgba_unorm, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT},
                {texture_format::bc2_unorm, GL_COMPRESSED_RGBA_S3TC_DXT3_EXT},
                {texture_format::bc3_unorm, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT},
                {texture_format::bc4_unorm, GL_COMPRESSED_RED_RGTC1},
                {texture_format::bc5_unorm, GL_COMPRESSED_RG_RGTC2},
                {texture_format::bc6h_ufloat, GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT},
                {texture_format::bc7_unorm, GL_COMPRESSED_RGBA_BPTC_UNORM}
            };
            auto it = format_map.find(format);
            if (it == format_map.end()) {
                throw rhi_error("不支持的纹理格式");
            }
            return it->second;
        }

        // 将RHI纹理格式转换为OpenGL格式
        static GLenum to_gl_format(texture_format format) {
            static const std::unordered_map<texture_format, GLenum> format_map = {
                // 颜色格式
                {texture_format::r8_unorm, GL_RED},
                {texture_format::r8g8_unorm, GL_RG},
                {texture_format::r8g8b8a8_unorm, GL_RGBA},
                {texture_format::r8g8b8a8_srgb, GL_RGBA},
                {texture_format::b8g8r8a8_unorm, GL_BGRA},
                {texture_format::b8g8r8a8_srgb, GL_BGRA},
                {texture_format::r16_unorm, GL_RED},
                {texture_format::r16g16_unorm, GL_RG},
                {texture_format::r16g16b16a16_unorm, GL_RGBA},
                {texture_format::r16g16b16a16_float, GL_RGBA},
                {texture_format::r16g16_float, GL_RG},
                {texture_format::r32_float, GL_RED},
                {texture_format::r32g32_float, GL_RG},
                {texture_format::r32g32b32_float, GL_RGB},
                {texture_format::r32g32b32a32_float, GL_RGBA},
                // 整数格式：外部格式必须用 *_INTEGER，否则 GL 按归一化浮点解读整数纹理
                {texture_format::r32_uint, GL_RED_INTEGER},
                {texture_format::r32g32_uint, GL_RG_INTEGER},
                // 深度格式
                {texture_format::d16_unorm, GL_DEPTH_COMPONENT},
                {texture_format::d24_unorm_s8_uint, GL_DEPTH_STENCIL},
                {texture_format::d32_float, GL_DEPTH_COMPONENT},
                {texture_format::d32_float_s8_uint, GL_DEPTH_STENCIL}
            };
            auto it = format_map.find(format);
            if (it == format_map.end()) {
                throw rhi_error("不支持的纹理格式");
            }
            return it->second;
        }

        // 将RHI纹理格式转换为OpenGL类型
        static GLenum to_gl_type(texture_format format) {
            static const std::unordered_map<texture_format, GLenum> type_map = {
                // 颜色格式
                {texture_format::r8_unorm, GL_UNSIGNED_BYTE},
                {texture_format::r8g8_unorm, GL_UNSIGNED_BYTE},
                {texture_format::r8g8b8a8_unorm, GL_UNSIGNED_BYTE},
                {texture_format::r8g8b8a8_srgb, GL_UNSIGNED_BYTE},
                {texture_format::b8g8r8a8_unorm, GL_UNSIGNED_BYTE},
                {texture_format::b8g8r8a8_srgb, GL_UNSIGNED_BYTE},
                {texture_format::r16_unorm, GL_UNSIGNED_SHORT},
                {texture_format::r16g16_unorm, GL_UNSIGNED_SHORT},
                {texture_format::r16g16b16a16_unorm, GL_UNSIGNED_SHORT},
                {texture_format::r16g16b16a16_float, GL_HALF_FLOAT},
                {texture_format::r16g16_float, GL_HALF_FLOAT},
                {texture_format::r32_float, GL_FLOAT},
                {texture_format::r32g32_float, GL_FLOAT},
                {texture_format::r32g32b32_float, GL_FLOAT},
                {texture_format::r32g32b32a32_float, GL_FLOAT},
                // 整数格式
                {texture_format::r32_uint, GL_UNSIGNED_INT},
                {texture_format::r32g32_uint, GL_UNSIGNED_INT},
                // 深度格式
                {texture_format::d16_unorm, GL_UNSIGNED_SHORT},
                {texture_format::d24_unorm_s8_uint, GL_UNSIGNED_INT_24_8},
                {texture_format::d32_float, GL_FLOAT},
                {texture_format::d32_float_s8_uint, GL_FLOAT_32_UNSIGNED_INT_24_8_REV}
            };
            auto it = type_map.find(format);
            if (it == type_map.end()) {
                throw rhi_error("不支持的纹理格式");
            }
            return it->second;
        }

        // 是否为整数纹理格式（着色器侧以 uvecN/ivecN 采样，不能线性过滤）
        static bool is_integer_format(texture_format format) {
            switch (format) {
                case texture_format::r32_uint:
                case texture_format::r32g32_uint:
                    return true;
                default:
                    return false;
            }
        }

        // 将RHI纹理类型转换为OpenGL纹理目标
        static GLenum to_gl_target(texture_type type) {
            static const std::unordered_map<texture_type, GLenum> target_map = {
                {texture_type::texture_2d, GL_TEXTURE_2D},
                {texture_type::texture_3d, GL_TEXTURE_3D},
                {texture_type::texture_cube, GL_TEXTURE_CUBE_MAP}
            };
            auto it = target_map.find(type);
            if (it == target_map.end()) {
                throw rhi_error("不支持的纹理类型");
            }
            return it->second;
        }

        // 将RHI过滤模式转换为OpenGL过滤模式
        static GLenum to_gl_filter(filter_mode filter) {
            switch (filter) {
                case filter_mode::nearest: return GL_NEAREST;
                case filter_mode::linear: return GL_LINEAR;
                default: throw rhi_error("未知的过滤模式");
            }
        }

        // 将RHI地址模式转换为OpenGL地址模式
        static GLenum to_gl_wrap(address_mode mode) {
            static const std::unordered_map<address_mode, GLenum> wrap_map = {
                {address_mode::repeat, GL_REPEAT},
                {address_mode::mirrored_repeat, GL_MIRRORED_REPEAT},
                {address_mode::clamp_to_edge, GL_CLAMP_TO_EDGE},
                {address_mode::clamp_to_border, GL_CLAMP_TO_BORDER}
            };
            auto it = wrap_map.find(mode);
            if (it == wrap_map.end()) {
                throw rhi_error("不支持的地址模式");
            }
            return it->second;
        }

        // 将RHI比较操作转换为OpenGL比较操作
        static GLenum to_gl_compare_op(compare_op op) {
            static const std::unordered_map<compare_op, GLenum> compare_map = {
                {compare_op::never, GL_NEVER},
                {compare_op::less, GL_LESS},
                {compare_op::equal, GL_EQUAL},
                {compare_op::less_or_equal, GL_LEQUAL},
                {compare_op::greater, GL_GREATER},
                {compare_op::not_equal, GL_NOTEQUAL},
                {compare_op::greater_or_equal, GL_GEQUAL},
                {compare_op::always, GL_ALWAYS}
            };
            auto it = compare_map.find(op);
            if (it == compare_map.end()) {
                throw rhi_error("不支持的比较操作");
            }
            return it->second;
        }

        // 将RHI剔除模式转换为OpenGL剔除模式
        static GLenum to_gl_cull_mode(cull_mode mode) {
            switch (mode) {
                case cull_mode::front: return GL_FRONT;
                case cull_mode::back: return GL_BACK;
                case cull_mode::none: return GL_BACK; // 默认值，实际使用时会禁用剔除
                default: throw rhi_error("未知的剔除模式");
            }
        }

        // 将RHI多边形模式转换为OpenGL多边形模式
        static GLenum to_gl_polygon_mode(polygon_mode mode) {
            static const std::unordered_map<polygon_mode, GLenum> polygon_map = {
                {polygon_mode::fill, GL_FILL},
                {polygon_mode::line, GL_LINE},
                {polygon_mode::point, GL_POINT}
            };
            auto it = polygon_map.find(mode);
            if (it == polygon_map.end()) {
                throw rhi_error("不支持的多边形模式");
            }
            return it->second;
        }

        // 将RHI图元拓扑转换为OpenGL图元类型
        static GLenum to_gl_primitive(primitive_topology topology) {
            static const std::unordered_map<primitive_topology, GLenum> primitive_map = {
                {primitive_topology::point_list, GL_POINTS},
                {primitive_topology::line_list, GL_LINES},
                {primitive_topology::line_strip, GL_LINE_STRIP},
                {primitive_topology::triangle_list, GL_TRIANGLES},
                {primitive_topology::triangle_strip, GL_TRIANGLE_STRIP},
                {primitive_topology::triangle_fan, GL_TRIANGLE_FAN},
                {primitive_topology::line_list_with_adjacency, GL_LINES_ADJACENCY},
                {primitive_topology::line_strip_with_adjacency, GL_LINE_STRIP_ADJACENCY},
                {primitive_topology::triangle_list_with_adjacency, GL_TRIANGLES_ADJACENCY},
                {primitive_topology::triangle_strip_with_adjacency, GL_TRIANGLE_STRIP_ADJACENCY},
                {primitive_topology::patch_list, GL_PATCHES}
            };
            auto it = primitive_map.find(topology);
            if (it == primitive_map.end()) {
                throw rhi_error("不支持的图元拓扑");
            }
            return it->second;
        }

        // 将RHI混合因子转换为OpenGL混合因子
        static GLenum to_gl_blend_factor(blend_factor factor) {
            static const std::unordered_map<blend_factor, GLenum> blend_map = {
                {blend_factor::zero, GL_ZERO},
                {blend_factor::one, GL_ONE},
                {blend_factor::src_color, GL_SRC_COLOR},
                {blend_factor::one_minus_src_color, GL_ONE_MINUS_SRC_COLOR},
                {blend_factor::dst_color, GL_DST_COLOR},
                {blend_factor::one_minus_dst_color, GL_ONE_MINUS_DST_COLOR},
                {blend_factor::src_alpha, GL_SRC_ALPHA},
                {blend_factor::one_minus_src_alpha, GL_ONE_MINUS_SRC_ALPHA},
                {blend_factor::dst_alpha, GL_DST_ALPHA},
                {blend_factor::one_minus_dst_alpha, GL_ONE_MINUS_DST_ALPHA},
                {blend_factor::constant_color, GL_CONSTANT_COLOR},
                {blend_factor::one_minus_constant_color, GL_ONE_MINUS_CONSTANT_COLOR},
                {blend_factor::constant_alpha, GL_CONSTANT_ALPHA},
                {blend_factor::one_minus_constant_alpha, GL_ONE_MINUS_CONSTANT_ALPHA},
                {blend_factor::src_alpha_saturate, GL_SRC_ALPHA_SATURATE},
                {blend_factor::src1_color, GL_SRC1_COLOR},
                {blend_factor::one_minus_src1_color, GL_ONE_MINUS_SRC1_COLOR},
                {blend_factor::src1_alpha, GL_SRC1_ALPHA},
                {blend_factor::one_minus_src1_alpha, GL_ONE_MINUS_SRC1_ALPHA}
            };
            auto it = blend_map.find(factor);
            if (it == blend_map.end()) {
                throw rhi_error("不支持的混合因子");
            }
            return it->second;
        }

        // 将RHI混合操作转换为OpenGL混合操作
        static GLenum to_gl_blend_op(blend_op op) {
            static const std::unordered_map<blend_op, GLenum> op_map = {
                {blend_op::add, GL_FUNC_ADD},
                {blend_op::subtract, GL_FUNC_SUBTRACT},
                {blend_op::reverse_subtract, GL_FUNC_REVERSE_SUBTRACT},
                {blend_op::min, GL_MIN},
                {blend_op::max, GL_MAX}
            };
            auto it = op_map.find(op);
            if (it == op_map.end()) {
                throw rhi_error("不支持的混合操作");
            }
            return it->second;
        }

        // 将RHI模板操作转换为OpenGL模板操作
        static GLenum to_gl_stencil_op(stencil_op op) {
            static const std::unordered_map<stencil_op, GLenum> stencil_map = {
                {stencil_op::keep, GL_KEEP},
                {stencil_op::zero, GL_ZERO},
                {stencil_op::replace, GL_REPLACE},
                {stencil_op::increment_and_clamp, GL_INCR},
                {stencil_op::decrement_and_clamp, GL_DECR},
                {stencil_op::invert, GL_INVERT},
                {stencil_op::increment_and_wrap, GL_INCR_WRAP},
                {stencil_op::decrement_and_wrap, GL_DECR_WRAP}
            };
            auto it = stencil_map.find(op);
            if (it == stencil_map.end()) {
                throw rhi_error("不支持的模板操作");
            }
            return it->second;
        }

        // 将RHI顶点格式转换为OpenGL类型
        static GLenum to_gl_vertex_type(vertex_format format) {
            static const std::unordered_map<vertex_format, GLenum> type_map = {
                {vertex_format::float32x1, GL_FLOAT},
                {vertex_format::float32x2, GL_FLOAT},
                {vertex_format::float32x3, GL_FLOAT},
                {vertex_format::float32x4, GL_FLOAT},
                {vertex_format::int32x1, GL_INT},
                {vertex_format::int32x2, GL_INT},
                {vertex_format::int32x3, GL_INT},
                {vertex_format::int32x4, GL_INT},
                {vertex_format::uint32x1, GL_UNSIGNED_INT},
                {vertex_format::uint32x2, GL_UNSIGNED_INT},
                {vertex_format::uint32x3, GL_UNSIGNED_INT},
                {vertex_format::uint32x4, GL_UNSIGNED_INT},
                // 归一化 RGBA8（UI 顶点色）：GL 侧按 UNSIGNED_BYTE + normalized 消费
                {vertex_format::unorm8x4, GL_UNSIGNED_BYTE}
            };
            auto it = type_map.find(format);
            if (it == type_map.end()) {
                throw rhi_error("不支持的顶点格式");
            }
            return it->second;
        }

        // 获取顶点格式组件数量
        static GLint get_vertex_component_count(vertex_format format) {
            static const std::unordered_map<vertex_format, GLint> count_map = {
                {vertex_format::float32x1, 1},
                {vertex_format::float32x2, 2},
                {vertex_format::float32x3, 3},
                {vertex_format::float32x4, 4},
                {vertex_format::int32x1, 1},
                {vertex_format::int32x2, 2},
                {vertex_format::int32x3, 3},
                {vertex_format::int32x4, 4},
                {vertex_format::uint32x1, 1},
                {vertex_format::uint32x2, 2},
                {vertex_format::uint32x3, 3},
                {vertex_format::uint32x4, 4},
                {vertex_format::unorm8x4, 4}
            };
            auto it = count_map.find(format);
            if (it == count_map.end()) {
                throw rhi_error("不支持的顶点格式");
            }
            return it->second;
        }

        // 获取顶点格式大小（字节）
        static size_t get_vertex_format_size(vertex_format format) {
            static const std::unordered_map<vertex_format, size_t> size_map = {
                {vertex_format::float32x1, 4},
                {vertex_format::float32x2, 8},
                {vertex_format::float32x3, 12},
                {vertex_format::float32x4, 16},
                {vertex_format::int32x1, 4},
                {vertex_format::int32x2, 8},
                {vertex_format::int32x3, 12},
                {vertex_format::int32x4, 16},
                {vertex_format::uint32x1, 4},
                {vertex_format::uint32x2, 8},
                {vertex_format::uint32x3, 12},
                {vertex_format::uint32x4, 16},
                {vertex_format::unorm8x4, 4}
            };
            auto it = size_map.find(format);
            if (it == size_map.end()) {
                throw rhi_error("不支持的顶点格式");
            }
            return it->second;
        }

        // 将RHI索引类型转换为OpenGL索引类型
        static GLenum to_gl_index_type(index_type type) {
            switch (type) {
                case index_type::uint16: return GL_UNSIGNED_SHORT;
                case index_type::uint32: return GL_UNSIGNED_INT;
                default: throw rhi_error("未知的索引类型");
            }
        }

        // 将RHI着色器阶段转换为OpenGL着色器类型
        static GLenum to_gl_shader_type(shader_stage stage) {
            static const std::unordered_map<shader_stage, GLenum> shader_map = {
                {shader_stage::vertex, GL_VERTEX_SHADER},
                {shader_stage::fragment, GL_FRAGMENT_SHADER},
                {shader_stage::geometry, GL_GEOMETRY_SHADER},
                {shader_stage::compute, GL_COMPUTE_SHADER},
                {shader_stage::tess_control, GL_TESS_CONTROL_SHADER},
                {shader_stage::tess_evaluation, GL_TESS_EVALUATION_SHADER}
            };
            auto it = shader_map.find(stage);
            if (it == shader_map.end()) {
                throw rhi_error("不支持的着色器阶段");
            }
            return it->second;
        }

        // 检查OpenGL错误
        static void check_gl_error(const std::string& operation) {
            GLenum error = glGetError();
            if (error != GL_NO_ERROR) {
                std::string error_str;
                switch (error) {
                    case GL_INVALID_ENUM: error_str = "GL_INVALID_ENUM"; break;
                    case GL_INVALID_VALUE: error_str = "GL_INVALID_VALUE"; break;
                    case GL_INVALID_OPERATION: error_str = "GL_INVALID_OPERATION"; break;
                    case GL_OUT_OF_MEMORY: error_str = "GL_OUT_OF_MEMORY"; break;
                    case GL_INVALID_FRAMEBUFFER_OPERATION: error_str = "GL_INVALID_FRAMEBUFFER_OPERATION"; break;
                    default: error_str = "未知错误"; break;
                }
                throw rhi_error("OpenGL错误 [" + operation + "]: " + error_str);
            }
        }
    };

    // ==================== GL 错误转译与传递工具（header-only） ====================

    // GL 错误码 → 短名（如 "GL_INVALID_VALUE"）
    inline const char* gl_error_name(GLenum error) {
        switch (error) {
            case GL_INVALID_ENUM:                   return "GL_INVALID_ENUM";
            case GL_INVALID_VALUE:                  return "GL_INVALID_VALUE";
            case GL_INVALID_OPERATION:              return "GL_INVALID_OPERATION";
            case GL_STACK_OVERFLOW:                 return "GL_STACK_OVERFLOW";
            case GL_STACK_UNDERFLOW:                return "GL_STACK_UNDERFLOW";
            case GL_OUT_OF_MEMORY:                  return "GL_OUT_OF_MEMORY";
            case GL_INVALID_FRAMEBUFFER_OPERATION:  return "GL_INVALID_FRAMEBUFFER_OPERATION";
#ifdef GL_CONTEXT_LOST
            case GL_CONTEXT_LOST:                   return "GL_CONTEXT_LOST";
#endif
            default: return "未知GL错误";
        }
    }

    // GL 错误码 → 完整描述："0x0501 GL_INVALID_VALUE（常见原因: ...）"
    inline std::string gl_error_string(GLenum error) {
        char hex[16];
        std::snprintf(hex, sizeof(hex), "0x%04X", static_cast<unsigned>(error));
        std::string text = std::string(hex) + " " + gl_error_name(error);
        switch (error) {
            case GL_INVALID_ENUM:
                text += "（常见原因: 传入非法枚举值）";
                break;
            case GL_INVALID_VALUE:
                text += "（常见原因: 数值参数越界——dispatch 组数超 GL_MAX_COMPUTE_WORK_GROUP_COUNT、"
                        "绑定点索引越界、缓冲区 ID=0 或大小=0、offset 不对齐）";
                break;
            case GL_INVALID_OPERATION:
                text += "（常见原因: 当前状态不允许该操作——绑定已删除的缓冲对象、"
                        "描述符与着色器接口不匹配、程序未就绪）";
                break;
            case GL_OUT_OF_MEMORY:
                text += "（常见原因: 显存不足）";
                break;
            case GL_INVALID_FRAMEBUFFER_OPERATION:
                text += "（常见原因: 帧缓冲不完整）";
                break;
#ifdef GL_CONTEXT_LOST
            case GL_CONTEXT_LOST:
                text += "（常见原因: GL 上下文丢失）";
                break;
#endif
            default:
                break;
        }
        return text;
    }

    // 线程局部 GL 错误暂存区：GL 后端各处（dispatch / 描述符绑定）将
    // 「错误码 + 组数/绑定点/缓冲字节数等上下文细节」写入此处，由
    // gl_command_buffer::take_last_error() 取走并清空，再经
    // compute_shader_dispatcher::dispatch 的返回链传递到上层 result.error_message。
    // 线程局部保证 UI / 训练等多线程各自的错误互不串扰。
    inline std::string& gl_thread_error_text() {
        static thread_local std::string text;
        return text;
    }

    // 追加一条错误描述（分号拼接，拍平存储避免跨 dispatch 嵌套增长）
    inline void gl_record_error_text(const std::string& message) {
        auto& text = gl_thread_error_text();
        if (!text.empty()) {
            text += "; ";
        }
        text += message;
    }

    // 取走并清空错误描述（无记录返回空串）
    inline std::string gl_take_error_text() {
        auto& text = gl_thread_error_text();
        std::string taken = std::move(text);
        text.clear();
        return taken;
    }

} // namespace opengl
} // namespace rhi
