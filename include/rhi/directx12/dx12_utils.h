#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../types.h"
#include <string>
#include <unordered_map>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    class dx12_utils {
    public:
        static DXGI_FORMAT to_dxgi_format(texture_format format) {
            static const std::unordered_map<texture_format, DXGI_FORMAT> format_map = {
                // 颜色格式
                {texture_format::r8_unorm, DXGI_FORMAT_R8_UNORM},
                {texture_format::r8g8_unorm, DXGI_FORMAT_R8G8_UNORM},
                {texture_format::r8g8b8a8_unorm, DXGI_FORMAT_R8G8B8A8_UNORM},
                {texture_format::r8g8b8a8_srgb, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB},
                {texture_format::b8g8r8a8_unorm, DXGI_FORMAT_B8G8R8A8_UNORM},
                {texture_format::b8g8r8a8_srgb, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB},
                {texture_format::r16_unorm, DXGI_FORMAT_R16_UNORM},
                {texture_format::r16g16_unorm, DXGI_FORMAT_R16G16_UNORM},
                {texture_format::r16g16b16a16_unorm, DXGI_FORMAT_R16G16B16A16_UNORM},
                {texture_format::r16g16b16a16_float, DXGI_FORMAT_R16G16B16A16_FLOAT},
                {texture_format::r16g16_float, DXGI_FORMAT_R16G16_FLOAT},
                {texture_format::r32_float, DXGI_FORMAT_R32_FLOAT},
                {texture_format::r32g32_float, DXGI_FORMAT_R32G32_FLOAT},
                {texture_format::r32g32b32_float, DXGI_FORMAT_R32G32B32_FLOAT},
                {texture_format::r32g32b32a32_float, DXGI_FORMAT_R32G32B32A32_FLOAT},
                // 整数格式
                {texture_format::r32_uint, DXGI_FORMAT_R32_UINT},
                {texture_format::r32g32_uint, DXGI_FORMAT_R32G32_UINT},
                // 深度格式
                {texture_format::d16_unorm, DXGI_FORMAT_D16_UNORM},
                {texture_format::d24_unorm_s8_uint, DXGI_FORMAT_D24_UNORM_S8_UINT},
                {texture_format::d32_float, DXGI_FORMAT_D32_FLOAT},
                {texture_format::d32_float_s8_uint, DXGI_FORMAT_D32_FLOAT_S8X24_UINT},
                // 压缩格式
                {texture_format::bc1_rgb_unorm, DXGI_FORMAT_BC1_UNORM},
                {texture_format::bc1_rgba_unorm, DXGI_FORMAT_BC1_UNORM},
                {texture_format::bc2_unorm, DXGI_FORMAT_BC2_UNORM},
                {texture_format::bc3_unorm, DXGI_FORMAT_BC3_UNORM},
                {texture_format::bc4_unorm, DXGI_FORMAT_BC4_UNORM},
                {texture_format::bc5_unorm, DXGI_FORMAT_BC5_UNORM},
                {texture_format::bc6h_ufloat, DXGI_FORMAT_BC6H_UF16},
                {texture_format::bc7_unorm, DXGI_FORMAT_BC7_UNORM}
            };
            auto it = format_map.find(format);
            if (it == format_map.end()) {
                throw rhi_error("不支持的纹理格式");
            }
            return it->second;
        }

        static D3D12_RESOURCE_DIMENSION to_dxgi_dimension(texture_type type) {
            switch (type) {
                case texture_type::texture_2d: return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                case texture_type::texture_3d: return D3D12_RESOURCE_DIMENSION_TEXTURE3D;
                case texture_type::texture_cube: return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                default: throw rhi_error("未知的纹理类型");
            }
        }

        static D3D12_FILTER to_dx12_filter(filter_mode mag, filter_mode min, bool comparison = false) {
            if (mag == filter_mode::nearest && min == filter_mode::nearest) {
                return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_POINT;
            } else if (mag == filter_mode::linear && min == filter_mode::linear) {
                return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            } else if (mag == filter_mode::nearest && min == filter_mode::linear) {
                return comparison ? D3D12_FILTER_COMPARISON_MIN_LINEAR_MAG_MIP_POINT : D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT;
            } else {
                return comparison ? D3D12_FILTER_COMPARISON_MIN_POINT_MAG_LINEAR_MIP_POINT : D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR;
            }
        }

        static D3D12_TEXTURE_ADDRESS_MODE to_dx12_address_mode(address_mode mode) {
            switch (mode) {
                case address_mode::repeat: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                case address_mode::mirrored_repeat: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
                case address_mode::clamp_to_edge: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                case address_mode::clamp_to_border: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
                default: throw rhi_error("未知的地址模式");
            }
        }

        static D3D12_COMPARISON_FUNC to_dx12_compare_op(compare_op op) {
            switch (op) {
                case compare_op::never: return D3D12_COMPARISON_FUNC_NEVER;
                case compare_op::less: return D3D12_COMPARISON_FUNC_LESS;
                case compare_op::equal: return D3D12_COMPARISON_FUNC_EQUAL;
                case compare_op::less_or_equal: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
                case compare_op::greater: return D3D12_COMPARISON_FUNC_GREATER;
                case compare_op::not_equal: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
                case compare_op::greater_or_equal: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                case compare_op::always: return D3D12_COMPARISON_FUNC_ALWAYS;
                default: throw rhi_error("未知的比较操作");
            }
        }

        static D3D12_CULL_MODE to_dx12_cull_mode(cull_mode mode) {
            switch (mode) {
                case cull_mode::none: return D3D12_CULL_MODE_NONE;
                case cull_mode::front: return D3D12_CULL_MODE_FRONT;
                case cull_mode::back: return D3D12_CULL_MODE_BACK;
                default: throw rhi_error("未知的剔除模式");
            }
        }

        static D3D12_FILL_MODE to_dx12_fill_mode(polygon_mode mode) {
            switch (mode) {
                case polygon_mode::fill: return D3D12_FILL_MODE_SOLID;
                case polygon_mode::line: return D3D12_FILL_MODE_WIREFRAME;
                case polygon_mode::point: return D3D12_FILL_MODE_SOLID;
                default: throw rhi_error("未知的多边形模式");
            }
        }

        static D3D12_PRIMITIVE_TOPOLOGY to_dx12_primitive(primitive_topology topology) {
            switch (topology) {
                case primitive_topology::point_list: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
                case primitive_topology::line_list: return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
                case primitive_topology::line_strip: return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
                case primitive_topology::triangle_list: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                case primitive_topology::triangle_strip: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
                case primitive_topology::triangle_fan: return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
                case primitive_topology::patch_list: return D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST;
                default: throw rhi_error("不支持的图元拓扑");
            }
        }

        static D3D12_BLEND to_dx12_blend_factor(blend_factor factor) {
            switch (factor) {
                case blend_factor::zero: return D3D12_BLEND_ZERO;
                case blend_factor::one: return D3D12_BLEND_ONE;
                case blend_factor::src_color: return D3D12_BLEND_SRC_COLOR;
                case blend_factor::one_minus_src_color: return D3D12_BLEND_INV_SRC_COLOR;
                case blend_factor::dst_color: return D3D12_BLEND_DEST_COLOR;
                case blend_factor::one_minus_dst_color: return D3D12_BLEND_INV_DEST_COLOR;
                case blend_factor::src_alpha: return D3D12_BLEND_SRC_ALPHA;
                case blend_factor::one_minus_src_alpha: return D3D12_BLEND_INV_SRC_ALPHA;
                case blend_factor::dst_alpha: return D3D12_BLEND_DEST_ALPHA;
                case blend_factor::one_minus_dst_alpha: return D3D12_BLEND_INV_DEST_ALPHA;
                case blend_factor::constant_color: return D3D12_BLEND_BLEND_FACTOR;
                case blend_factor::one_minus_constant_color: return D3D12_BLEND_INV_BLEND_FACTOR;
                case blend_factor::src_alpha_saturate: return D3D12_BLEND_SRC_ALPHA_SAT;
                case blend_factor::src1_color: return D3D12_BLEND_SRC1_COLOR;
                case blend_factor::one_minus_src1_color: return D3D12_BLEND_INV_SRC1_COLOR;
                case blend_factor::src1_alpha: return D3D12_BLEND_SRC1_ALPHA;
                case blend_factor::one_minus_src1_alpha: return D3D12_BLEND_INV_SRC1_ALPHA;
                default: throw rhi_error("未知的混合因子");
            }
        }

        static D3D12_BLEND_OP to_dx12_blend_op(blend_op op) {
            switch (op) {
                case blend_op::add: return D3D12_BLEND_OP_ADD;
                case blend_op::subtract: return D3D12_BLEND_OP_SUBTRACT;
                case blend_op::reverse_subtract: return D3D12_BLEND_OP_REV_SUBTRACT;
                case blend_op::min: return D3D12_BLEND_OP_MIN;
                case blend_op::max: return D3D12_BLEND_OP_MAX;
                default: throw rhi_error("未知的混合操作");
            }
        }

        static D3D12_STENCIL_OP to_dx12_stencil_op(stencil_op op) {
            switch (op) {
                case stencil_op::keep: return D3D12_STENCIL_OP_KEEP;
                case stencil_op::zero: return D3D12_STENCIL_OP_ZERO;
                case stencil_op::replace: return D3D12_STENCIL_OP_REPLACE;
                case stencil_op::increment_and_clamp: return D3D12_STENCIL_OP_INCR_SAT;
                case stencil_op::decrement_and_clamp: return D3D12_STENCIL_OP_DECR_SAT;
                case stencil_op::invert: return D3D12_STENCIL_OP_INVERT;
                case stencil_op::increment_and_wrap: return D3D12_STENCIL_OP_INCR;
                case stencil_op::decrement_and_wrap: return D3D12_STENCIL_OP_DECR;
                default: throw rhi_error("未知的模板操作");
            }
        }

        static DXGI_FORMAT to_dxgi_vertex_format(vertex_format format) {
            switch (format) {
                case vertex_format::float32x1: return DXGI_FORMAT_R32_FLOAT;
                case vertex_format::float32x2: return DXGI_FORMAT_R32G32_FLOAT;
                case vertex_format::float32x3: return DXGI_FORMAT_R32G32B32_FLOAT;
                case vertex_format::float32x4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case vertex_format::int32x1: return DXGI_FORMAT_R32_SINT;
                case vertex_format::int32x2: return DXGI_FORMAT_R32G32_SINT;
                case vertex_format::int32x3: return DXGI_FORMAT_R32G32B32_SINT;
                case vertex_format::int32x4: return DXGI_FORMAT_R32G32B32A32_SINT;
                case vertex_format::uint32x1: return DXGI_FORMAT_R32_UINT;
                case vertex_format::uint32x2: return DXGI_FORMAT_R32G32_UINT;
                case vertex_format::uint32x3: return DXGI_FORMAT_R32G32B32_UINT;
                case vertex_format::uint32x4: return DXGI_FORMAT_R32G32B32A32_UINT;
                case vertex_format::unorm8x4: return DXGI_FORMAT_R8G8B8A8_UNORM;
                default: throw rhi_error("未知的顶点格式");
            }
        }

        static UINT get_vertex_format_size(vertex_format format) {
            switch (format) {
                case vertex_format::float32x1: return 4;
                case vertex_format::float32x2: return 8;
                case vertex_format::float32x3: return 12;
                case vertex_format::float32x4: return 16;
                case vertex_format::int32x1: return 4;
                case vertex_format::int32x2: return 8;
                case vertex_format::int32x3: return 12;
                case vertex_format::int32x4: return 16;
                case vertex_format::uint32x1: return 4;
                case vertex_format::uint32x2: return 8;
                case vertex_format::uint32x3: return 12;
                case vertex_format::uint32x4: return 16;
                case vertex_format::unorm8x4: return 4;
                default: throw rhi_error("未知的顶点格式");
            }
        }

        static DXGI_FORMAT to_dxgi_index_format(index_type type) {
            switch (type) {
                case index_type::uint16: return DXGI_FORMAT_R16_UINT;
                case index_type::uint32: return DXGI_FORMAT_R32_UINT;
                default: throw rhi_error("未知的索引类型");
            }
        }

        static D3D12_RESOURCE_STATES to_dx12_resource_state(resource_state state) {
            switch (state) {
                case resource_state::undefined: return D3D12_RESOURCE_STATE_COMMON;
                case resource_state::common: return D3D12_RESOURCE_STATE_COMMON;
                case resource_state::vertex_and_constant_buffer: return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
                case resource_state::index_buffer: return D3D12_RESOURCE_STATE_INDEX_BUFFER;
                case resource_state::render_target: return D3D12_RESOURCE_STATE_RENDER_TARGET;
                case resource_state::depth_write: return D3D12_RESOURCE_STATE_DEPTH_WRITE;
                case resource_state::depth_read: return D3D12_RESOURCE_STATE_DEPTH_READ;
                case resource_state::shader_resource: return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                case resource_state::unordered_access: return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                case resource_state::copy_source: return D3D12_RESOURCE_STATE_COPY_SOURCE;
                case resource_state::copy_destination: return D3D12_RESOURCE_STATE_COPY_DEST;
                default: return D3D12_RESOURCE_STATE_COMMON;
            }
        }

        static D3D12_HEAP_TYPE to_dx12_heap_type(memory_property properties) {
            if (static_cast<int>(properties) & static_cast<int>(memory_property::host_visible)) {
                return D3D12_HEAP_TYPE_UPLOAD;
            }
            return D3D12_HEAP_TYPE_DEFAULT;
        }

        static D3D12_RESOURCE_FLAGS to_dx12_resource_flags(texture_usage usage) {
            D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
            if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) {
                flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            }
            if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) {
                flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            }
            if (static_cast<int>(usage) & static_cast<int>(texture_usage::storage)) {
                flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            }
            return flags;
        }

        static std::string hresult_to_string(HRESULT hr) {
            switch (hr) {
                case S_OK: return "S_OK";
                case E_FAIL: return "E_FAIL";
                case E_INVALIDARG: return "E_INVALIDARG";
                case E_OUTOFMEMORY: return "E_OUTOFMEMORY";
                case E_NOINTERFACE: return "E_NOINTERFACE";
                case DXGI_ERROR_DEVICE_REMOVED: return "DXGI_ERROR_DEVICE_REMOVED";
                case DXGI_ERROR_DEVICE_RESET: return "DXGI_ERROR_DEVICE_RESET";
                case DXGI_ERROR_DEVICE_HUNG: return "DXGI_ERROR_DEVICE_HUNG";
                default: return "Unknown HRESULT: " + std::to_string(hr);
            }
        }

        static void check_hresult(HRESULT hr, const std::string& operation) {
            if (FAILED(hr)) {
                throw rhi_error("DirectX 12 错误 [" + operation + "]: " + hresult_to_string(hr));
            }
        }
    };

}
}
