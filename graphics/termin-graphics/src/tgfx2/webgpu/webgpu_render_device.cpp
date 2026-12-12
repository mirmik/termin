#include "tgfx2/webgpu/webgpu_render_device.hpp"

#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/webgpu/webgpu_command_list.hpp"
#include "webgpu_primitive_state.hpp"
#include "webgpu_raster_state.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <tcbase/tc_log.h>

extern "C" {
#include "tgfx/resources/tc_mesh_registry.h"
#include "tgfx/resources/tc_shader_registry.h"
#include "tgfx/resources/tc_texture_registry.h"
}

namespace {

    void webgpu_invalidate_tc_shader(uint32_t pool_index, void* user) {
        static_cast<tgfx::WebGpuRenderDevice*>(user)->invalidate_tc_shader_cache(pool_index);
    }

    void webgpu_invalidate_tc_texture(uint32_t pool_index, void* user) {
        static_cast<tgfx::WebGpuRenderDevice*>(user)->invalidate_tc_texture_cache(pool_index);
    }

    void webgpu_invalidate_tc_mesh(uint32_t pool_index, void* user) {
        static_cast<tgfx::WebGpuRenderDevice*>(user)->invalidate_tc_mesh_cache(pool_index);
    }

} // namespace

namespace tgfx {
    namespace {

        constexpr std::string_view texture_op_clear_wgsl = R"wgsl(
struct ClearParams {
    color: vec4<f32>,
};

@group(0) @binding(0) var<uniform> params: ClearParams;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let positions = array<vec2<f32>, 3>(
        vec2<f32>(-1.0, 1.0),
        vec2<f32>(3.0, 1.0),
        vec2<f32>(-1.0, -3.0));
    return vec4<f32>(positions[index], 0.0, 1.0);
}

@fragment
fn fs_main() -> @location(0) vec4<f32> {
    return params.color;
}
)wgsl";

        constexpr std::string_view texture_op_clear_layout = R"json({
  "version": 3,
  "target": "webgpu",
  "resources": [
    {
      "name": "params",
      "kind": "constant_buffer",
      "stage_mask": 2,
      "size": 16,
      "webgpu": {"group": 0, "binding": 0}
    }
  ]
})json";

        constexpr std::string_view texture_op_blit_wgsl = R"wgsl(
struct BlitParams {
    uv_min: vec2<f32>,
    uv_size: vec2<f32>,
};

struct VertexOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@group(0) @binding(0) var<uniform> params: BlitParams;
@group(0) @binding(1) var source_texture: texture_2d<f32>;
@group(0) @binding(2) var source_sampler: sampler;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> VertexOutput {
    let coordinates = array<vec2<f32>, 3>(
        vec2<f32>(0.0, 0.0),
        vec2<f32>(2.0, 0.0),
        vec2<f32>(0.0, 2.0));
    let coordinate = coordinates[index];
    var output: VertexOutput;
    output.position = vec4<f32>(
        coordinate * vec2<f32>(2.0, -2.0) + vec2<f32>(-1.0, 1.0),
        0.0, 1.0);
    output.uv = params.uv_min + coordinate * params.uv_size;
    return output;
}

@fragment
fn fs_main(input: VertexOutput) -> @location(0) vec4<f32> {
    return textureSample(source_texture, source_sampler, input.uv);
}
)wgsl";

        constexpr std::string_view texture_op_blit_layout = R"json({
  "version": 3,
  "target": "webgpu",
  "resources": [
    {
      "name": "params",
      "kind": "constant_buffer",
      "stage_mask": 1,
      "size": 16,
      "webgpu": {"group": 0, "binding": 0}
    },
    {
      "name": "source_texture",
      "kind": "texture",
      "stage_mask": 2,
      "webgpu": {
        "group": 0,
        "binding": 1,
        "sampler_binding": 2,
        "sample_type": "float",
        "sampler_kind": "filtering",
        "view_aspect": "all",
        "view_dimension": "2d",
        "multisampled": false
      }
    }
  ]
})json";

        [[noreturn]] void fail(const std::string& message) {
            tc_log_error("WebGPU: %s", message.c_str());
            throw std::runtime_error(message);
        }

        wgpu::BlendFactor blend_factor(BlendFactor value) {
            switch (value) {
            case BlendFactor::Zero:
                return wgpu::BlendFactor::Zero;
            case BlendFactor::One:
                return wgpu::BlendFactor::One;
            case BlendFactor::SrcAlpha:
                return wgpu::BlendFactor::SrcAlpha;
            case BlendFactor::OneMinusSrcAlpha:
                return wgpu::BlendFactor::OneMinusSrcAlpha;
            case BlendFactor::DstAlpha:
                return wgpu::BlendFactor::DstAlpha;
            case BlendFactor::OneMinusDstAlpha:
                return wgpu::BlendFactor::OneMinusDstAlpha;
            case BlendFactor::SrcColor:
                return wgpu::BlendFactor::Src;
            case BlendFactor::OneMinusSrcColor:
                return wgpu::BlendFactor::OneMinusSrc;
            case BlendFactor::DstColor:
                return wgpu::BlendFactor::Dst;
            case BlendFactor::OneMinusDstColor:
                return wgpu::BlendFactor::OneMinusDst;
            }
            fail("unsupported blend factor");
        }

        wgpu::BlendOperation blend_operation(BlendOp value) {
            switch (value) {
            case BlendOp::Add:
                return wgpu::BlendOperation::Add;
            case BlendOp::Subtract:
                return wgpu::BlendOperation::Subtract;
            case BlendOp::ReverseSubtract:
                return wgpu::BlendOperation::ReverseSubtract;
            case BlendOp::Min:
                return wgpu::BlendOperation::Min;
            case BlendOp::Max:
                return wgpu::BlendOperation::Max;
            }
            fail("unsupported blend operation");
        }

        std::vector<WebGpuLayoutEntry> parse_layout(const ShaderDesc& desc) {
            webgpu::BindingLayoutParseResult result =
                webgpu::parse_binding_layout(desc.resource_layout_json, desc.debug_name);
            if (!result)
                fail(result.error);
            return std::move(result.entries);
        }

        wgpu::TextureSampleType texture_sample_type(webgpu::TextureSampleType value) {
            switch (value) {
            case webgpu::TextureSampleType::Float:
                return wgpu::TextureSampleType::Float;
            case webgpu::TextureSampleType::UnfilterableFloat:
                return wgpu::TextureSampleType::UnfilterableFloat;
            case webgpu::TextureSampleType::Depth:
                return wgpu::TextureSampleType::Depth;
            case webgpu::TextureSampleType::Sint:
                return wgpu::TextureSampleType::Sint;
            case webgpu::TextureSampleType::Uint:
                return wgpu::TextureSampleType::Uint;
            case webgpu::TextureSampleType::Undefined:
                break;
            }
            fail("undefined WebGPU texture sample type");
        }

        wgpu::SamplerBindingType sampler_binding_type(webgpu::SamplerKind value) {
            switch (value) {
            case webgpu::SamplerKind::Filtering:
                return wgpu::SamplerBindingType::Filtering;
            case webgpu::SamplerKind::NonFiltering:
                return wgpu::SamplerBindingType::NonFiltering;
            case webgpu::SamplerKind::Comparison:
                return wgpu::SamplerBindingType::Comparison;
            case webgpu::SamplerKind::None:
                break;
            }
            fail("undefined WebGPU sampler kind");
        }

        wgpu::TextureViewDimension texture_view_dimension(webgpu::TextureViewDimension value) {
            switch (value) {
            case webgpu::TextureViewDimension::e1D:
                return wgpu::TextureViewDimension::e1D;
            case webgpu::TextureViewDimension::e2D:
                return wgpu::TextureViewDimension::e2D;
            case webgpu::TextureViewDimension::e2DArray:
                return wgpu::TextureViewDimension::e2DArray;
            case webgpu::TextureViewDimension::Cube:
                return wgpu::TextureViewDimension::Cube;
            case webgpu::TextureViewDimension::CubeArray:
                return wgpu::TextureViewDimension::CubeArray;
            case webgpu::TextureViewDimension::e3D:
                return wgpu::TextureViewDimension::e3D;
            case webgpu::TextureViewDimension::Undefined:
                break;
            }
            fail("undefined WebGPU texture view dimension");
        }

        wgpu::ShaderStage shader_visibility(uint32_t mask) {
            wgpu::ShaderStage result = wgpu::ShaderStage::None;
            if (mask & (1u << 0))
                result |= wgpu::ShaderStage::Vertex;
            if (mask & (1u << 1))
                result |= wgpu::ShaderStage::Fragment;
            if (mask & (1u << 3))
                result |= wgpu::ShaderStage::Compute;
            return result;
        }

        wgpu::BufferUsage buffer_usage(const BufferDesc& desc) {
            wgpu::BufferUsage usage = wgpu::BufferUsage::None;
            if (has_flag(desc.usage, BufferUsage::Vertex))
                usage |= wgpu::BufferUsage::Vertex;
            if (has_flag(desc.usage, BufferUsage::Index))
                usage |= wgpu::BufferUsage::Index;
            if (has_flag(desc.usage, BufferUsage::Uniform))
                usage |= wgpu::BufferUsage::Uniform;
            if (has_flag(desc.usage, BufferUsage::Storage))
                usage |= wgpu::BufferUsage::Storage;
            if (has_flag(desc.usage, BufferUsage::CopySrc))
                usage |= wgpu::BufferUsage::CopySrc;
            if (has_flag(desc.usage, BufferUsage::CopyDst))
                usage |= wgpu::BufferUsage::CopyDst;
            // WebGPU has no synchronous host-visible buffer mode. The portable
            // cpu_visible flag means that the runtime will update this buffer from
            // CPU memory, which maps naturally to Queue::WriteBuffer + CopyDst.
            if (desc.cpu_visible)
                usage |= wgpu::BufferUsage::CopyDst;
            return usage;
        }

        wgpu::TextureUsage texture_usage(TextureUsage value) {
            wgpu::TextureUsage usage = wgpu::TextureUsage::None;
            if (has_flag(value, TextureUsage::Sampled))
                usage |= wgpu::TextureUsage::TextureBinding;
            if (has_flag(value, TextureUsage::Storage))
                usage |= wgpu::TextureUsage::StorageBinding;
            if (has_flag(value, TextureUsage::ColorAttachment) ||
                has_flag(value, TextureUsage::DepthStencilAttachment)) {
                usage |= wgpu::TextureUsage::RenderAttachment;
            }
            if (has_flag(value, TextureUsage::CopySrc))
                usage |= wgpu::TextureUsage::CopySrc;
            if (has_flag(value, TextureUsage::CopyDst))
                usage |= wgpu::TextureUsage::CopyDst;
            return usage;
        }

        wgpu::TextureFormat texture_format(PixelFormat format) {
            switch (format) {
            case PixelFormat::R8_UNorm:
                return wgpu::TextureFormat::R8Unorm;
            case PixelFormat::RG8_UNorm:
                return wgpu::TextureFormat::RG8Unorm;
            case PixelFormat::RGBA8_UNorm:
                return wgpu::TextureFormat::RGBA8Unorm;
            case PixelFormat::BGRA8_UNorm:
                return wgpu::TextureFormat::BGRA8Unorm;
            case PixelFormat::R16F:
                return wgpu::TextureFormat::R16Float;
            case PixelFormat::RG16F:
                return wgpu::TextureFormat::RG16Float;
            case PixelFormat::RGBA16F:
                return wgpu::TextureFormat::RGBA16Float;
            case PixelFormat::R32F:
                return wgpu::TextureFormat::R32Float;
            case PixelFormat::RG32F:
                return wgpu::TextureFormat::RG32Float;
            case PixelFormat::RGBA32F:
                return wgpu::TextureFormat::RGBA32Float;
            case PixelFormat::D24_UNorm:
                return wgpu::TextureFormat::Depth24Plus;
            case PixelFormat::D24_UNorm_S8_UInt:
                return wgpu::TextureFormat::Depth24PlusStencil8;
            case PixelFormat::D32F:
                return wgpu::TextureFormat::Depth32Float;
            case PixelFormat::RGBA8_sRGB:
                return wgpu::TextureFormat::RGBA8UnormSrgb;
            case PixelFormat::BGRA8_sRGB:
                return wgpu::TextureFormat::BGRA8UnormSrgb;
            case PixelFormat::RGB8_UNorm:
            case PixelFormat::Undefined:
                fail("unsupported pixel format");
            }
            fail("unknown pixel format");
        }

        uint32_t bytes_per_pixel(PixelFormat format) {
            switch (format) {
            case PixelFormat::R8_UNorm:
                return 1;
            case PixelFormat::RG8_UNorm:
                return 2;
            case PixelFormat::RGBA8_UNorm:
            case PixelFormat::BGRA8_UNorm:
            case PixelFormat::R32F:
            case PixelFormat::D32F:
            case PixelFormat::RGBA8_sRGB:
            case PixelFormat::BGRA8_sRGB:
                return 4;
            case PixelFormat::R16F:
                return 2;
            case PixelFormat::RG16F:
                return 4;
            case PixelFormat::RGBA16F:
            case PixelFormat::RG32F:
                return 8;
            case PixelFormat::RGBA32F:
                return 16;
            default:
                fail("texture upload format is unsupported");
            }
        }

        wgpu::FilterMode filter(FilterMode mode) {
            return mode == FilterMode::Nearest ? wgpu::FilterMode::Nearest : wgpu::FilterMode::Linear;
        }

        wgpu::MipmapFilterMode mip_filter(FilterMode mode) {
            return mode == FilterMode::Nearest ? wgpu::MipmapFilterMode::Nearest : wgpu::MipmapFilterMode::Linear;
        }

        wgpu::AddressMode address(AddressMode mode) {
            switch (mode) {
            case AddressMode::Repeat:
                return wgpu::AddressMode::Repeat;
            case AddressMode::MirroredRepeat:
                return wgpu::AddressMode::MirrorRepeat;
            case AddressMode::ClampToEdge:
                return wgpu::AddressMode::ClampToEdge;
            case AddressMode::ClampToBorder:
                fail("ClampToBorder samplers are unsupported by WebGPU");
            }
            fail("unknown sampler address mode");
        }

        bool color_format(PixelFormat format) {
            switch (format) {
            case PixelFormat::R8_UNorm:
            case PixelFormat::RG8_UNorm:
            case PixelFormat::RGBA8_UNorm:
            case PixelFormat::BGRA8_UNorm:
            case PixelFormat::R16F:
            case PixelFormat::RG16F:
            case PixelFormat::RGBA16F:
            case PixelFormat::R32F:
            case PixelFormat::RG32F:
            case PixelFormat::RGBA32F:
            case PixelFormat::RGBA8_sRGB:
            case PixelFormat::BGRA8_sRGB:
                return true;
            case PixelFormat::RGB8_UNorm:
            case PixelFormat::D24_UNorm:
            case PixelFormat::D24_UNorm_S8_UInt:
            case PixelFormat::D32F:
            case PixelFormat::Undefined:
                return false;
            }
            return false;
        }

        bool linearly_filterable_color_format(PixelFormat format) {
            return color_format(format) && format != PixelFormat::R32F && format != PixelFormat::RG32F &&
                   format != PixelFormat::RGBA32F;
        }

        bool depth_format(PixelFormat format) {
            return format == PixelFormat::D24_UNorm || format == PixelFormat::D24_UNorm_S8_UInt ||
                   format == PixelFormat::D32F;
        }

        bool sampler_matches(webgpu::SamplerKind kind, const SamplerDesc& desc) {
            if (kind == webgpu::SamplerKind::Comparison)
                return desc.compare_enable;
            if (desc.compare_enable)
                return false;
            if (kind != webgpu::SamplerKind::NonFiltering)
                return kind == webgpu::SamplerKind::Filtering;
            return desc.min_filter == FilterMode::Nearest && desc.mag_filter == FilterMode::Nearest &&
                   desc.mip_filter == FilterMode::Nearest && desc.max_anisotropy <= 1.0f;
        }

        bool rect_inside(termin::Bounds2i rect, uint32_t width, uint32_t height) {
            return rect.width() > 0 && rect.height() > 0 && rect.x0 >= 0 && rect.y0 >= 0 &&
                   rect.x1 <= static_cast<int>(width) && rect.y1 <= static_cast<int>(height);
        }

        wgpu::CompareFunction compare(CompareOp op) {
            switch (op) {
            case CompareOp::Never:
                return wgpu::CompareFunction::Never;
            case CompareOp::Less:
                return wgpu::CompareFunction::Less;
            case CompareOp::Equal:
                return wgpu::CompareFunction::Equal;
            case CompareOp::LessEqual:
                return wgpu::CompareFunction::LessEqual;
            case CompareOp::Greater:
                return wgpu::CompareFunction::Greater;
            case CompareOp::NotEqual:
                return wgpu::CompareFunction::NotEqual;
            case CompareOp::GreaterEqual:
                return wgpu::CompareFunction::GreaterEqual;
            case CompareOp::Always:
                return wgpu::CompareFunction::Always;
            }
            fail("unknown compare operation");
        }

        wgpu::VertexFormat vertex_format(VertexFormat format) {
            switch (format) {
            case VertexFormat::Float:
                return wgpu::VertexFormat::Float32;
            case VertexFormat::Float2:
                return wgpu::VertexFormat::Float32x2;
            case VertexFormat::Float3:
                return wgpu::VertexFormat::Float32x3;
            case VertexFormat::Float4:
                return wgpu::VertexFormat::Float32x4;
            case VertexFormat::Int:
                return wgpu::VertexFormat::Sint32;
            case VertexFormat::Int2:
                return wgpu::VertexFormat::Sint32x2;
            case VertexFormat::Int3:
                return wgpu::VertexFormat::Sint32x3;
            case VertexFormat::Int4:
                return wgpu::VertexFormat::Sint32x4;
            case VertexFormat::UInt:
                return wgpu::VertexFormat::Uint32;
            case VertexFormat::UInt2:
                return wgpu::VertexFormat::Uint32x2;
            case VertexFormat::UInt3:
                return wgpu::VertexFormat::Uint32x3;
            case VertexFormat::UInt4:
                return wgpu::VertexFormat::Uint32x4;
            case VertexFormat::Short2:
                return wgpu::VertexFormat::Sint16x2;
            case VertexFormat::Short4:
                return wgpu::VertexFormat::Sint16x4;
            case VertexFormat::UShort2:
                return wgpu::VertexFormat::Uint16x2;
            case VertexFormat::UShort4:
                return wgpu::VertexFormat::Uint16x4;
            case VertexFormat::Byte4:
                return wgpu::VertexFormat::Sint8x4;
            case VertexFormat::UByte4:
                return wgpu::VertexFormat::Uint8x4;
            case VertexFormat::UByte4N:
                return wgpu::VertexFormat::Unorm8x4;
            case VertexFormat::Short:
            case VertexFormat::Short3:
            case VertexFormat::UShort:
            case VertexFormat::UShort3:
                fail("WebGPU vertex formats cannot have one or three 16-bit components");
            }
            fail("unknown vertex format");
        }

        wgpu::PrimitiveTopology topology(PrimitiveTopology value) {
            switch (value) {
            case PrimitiveTopology::PointList:
                return wgpu::PrimitiveTopology::PointList;
            case PrimitiveTopology::LineList:
                return wgpu::PrimitiveTopology::LineList;
            case PrimitiveTopology::LineStrip:
                return wgpu::PrimitiveTopology::LineStrip;
            case PrimitiveTopology::TriangleList:
                return wgpu::PrimitiveTopology::TriangleList;
            case PrimitiveTopology::TriangleStrip:
                return wgpu::PrimitiveTopology::TriangleStrip;
            }
            fail("unknown primitive topology");
        }

    } // namespace

    struct WebGpuRenderDevice::TextureOpState {
        ShaderHandle clear_vertex;
        ShaderHandle clear_fragment;
        ShaderHandle blit_vertex;
        ShaderHandle blit_fragment;
        BufferHandle clear_params;
        BufferHandle blit_params;
        SamplerHandle linear_sampler;
        std::unordered_map<uint64_t, PipelineHandle> clear_pipelines;
        std::unordered_map<uint64_t, PipelineHandle> blit_pipelines;
        std::unordered_map<uint32_t, ResourceSetHandle> clear_sets;
        std::unordered_map<uint64_t, ResourceSetHandle> blit_sets;
    };

    void WebGpuRenderDevice::request_async(const WebGpuDeviceRequest& request, WebGpuDeviceCallback callback) {
        if (!callback)
            fail("request_async requires a callback");
        if (request.stop.stop_requested())
            return;
        const wgpu::Instance instance = wgpuCreateInstance(nullptr);
        if (!instance) {
            callback(nullptr, "wgpuCreateInstance failed");
            return;
        }
        wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector canvas;
        canvas.selector = request.canvas_selector;
        wgpu::SurfaceDescriptor surface_desc;
        surface_desc.nextInChain = &canvas;
        const wgpu::Surface surface = instance.CreateSurface(&surface_desc);
        if (!surface) {
            callback(nullptr, "WebGPU canvas surface creation failed");
            return;
        }
        wgpu::RequestAdapterOptions options;
        options.compatibleSurface = surface;
        instance.RequestAdapter(
            &options,
            wgpu::CallbackMode::AllowSpontaneous,
            [instance, surface, request, callback = std::move(callback)](
                wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView message) mutable {
                if (request.stop.stop_requested())
                    return;
                if (status != wgpu::RequestAdapterStatus::Success) {
                    callback(nullptr, "WebGPU adapter request failed: " + std::string(message.data, message.length));
                    return;
                }
                wgpu::DeviceDescriptor device_desc;
                auto error_state = std::make_shared<WebGpuErrorState>();
                device_desc.SetUncapturedErrorCallback(
                    [](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView error, WebGpuErrorState* state) {
                        state->failed = true;
                        state->message.assign(error.data, error.length);
                        tc_log_error("WebGPU uncaptured error (%u): %.*s",
                                     static_cast<unsigned>(type),
                                     static_cast<int>(error.length),
                                     error.data);
                    },
                    error_state.get());
                device_desc.SetDeviceLostCallback(
                    wgpu::CallbackMode::AllowSpontaneous,
                    [weak_state = std::weak_ptr<WebGpuErrorState>(error_state)](
                        const wgpu::Device& device, wgpu::DeviceLostReason reason, wgpu::StringView error) {
                        // Emdawn drops the device handle when releasing the final API reference.
                        const auto state = weak_state.lock();
                        if (!device || !state)
                            return;
                        state->failed = true;
                        state->message = "device lost: " + std::string(error.data, error.length);
                        tc_log_error("WebGPU device lost (%u): %.*s",
                                     static_cast<unsigned>(reason),
                                     static_cast<int>(error.length),
                                     error.data);
                    });
                adapter.RequestDevice(
                    &device_desc,
                    wgpu::CallbackMode::AllowSpontaneous,
                    [instance, surface, adapter, request, error_state, callback = std::move(callback)](
                        wgpu::RequestDeviceStatus device_status,
                        wgpu::Device device,
                        wgpu::StringView device_message) mutable {
                        if (request.stop.stop_requested())
                            return;
                        if (device_status != wgpu::RequestDeviceStatus::Success) {
                            callback(nullptr,
                                     "WebGPU device request failed: " +
                                         std::string(device_message.data, device_message.length));
                            return;
                        }
                        try {
                            callback(
                                std::unique_ptr<WebGpuRenderDevice>(new WebGpuRenderDevice(
                                    instance, adapter, device, surface, request.width, request.height, error_state)),
                                {});
                        } catch (const std::exception& error) {
                            callback(nullptr, error.what());
                        }
                    });
            });
    }

    WebGpuRenderDevice::WebGpuRenderDevice(wgpu::Instance instance,
                                           wgpu::Adapter adapter,
                                           wgpu::Device device,
                                           wgpu::Surface surface,
                                           uint32_t width,
                                           uint32_t height,
                                           std::shared_ptr<WebGpuErrorState> error_state)
        : error_state_(std::move(error_state)),
          instance_(std::move(instance)),
          adapter_(std::move(adapter)),
          device_(std::move(device)),
          queue_(device_.GetQueue()),
          surface_(std::move(surface)) {
        float32_filterable_enabled_ = device_.HasFeature(wgpu::FeatureName::Float32Filterable);
        wgpu::SurfaceCapabilities surface_caps;
        if (surface_.GetCapabilities(adapter_, &surface_caps) != wgpu::Status::Success ||
            surface_caps.formatCount == 0) {
            fail("canvas surface has no supported formats");
        }
        surface_format_ = surface_caps.formats[0];
        for (size_t index = 0; index < surface_caps.formatCount; ++index) {
            if (surface_caps.formats[index] == wgpu::TextureFormat::RGBA8Unorm) {
                // Termin's canonical scene/display render targets are RGBA8. Keep
                // the browser surface copy-compatible when the adapter exposes it.
                surface_format_ = wgpu::TextureFormat::RGBA8Unorm;
                break;
            }
        }
        caps_.backend = BackendType::WebGPU;
        caps_.supports_compute = false;
        caps_.supports_geometry_shaders = false;
        caps_.supports_timestamp_queries = false;
        caps_.supports_multisample_resolve = true;
        caps_.supports_hdr_msaa4 = true;
        caps_.supports_dynamic_uniform_offsets = false;
        caps_.supports_storage_textures = false;
        caps_.max_color_attachments = 4;
        caps_.max_texture_dimension_2d = 8192;
        caps_.max_texture_units = 16;
        // Keep the receiver's shadow block in sync with its scalar WGSL binding.
        caps_.max_shadow_maps = 1;
        configure_surface(width, height);
        default_sampler_ = create_sampler({});
        tc_shader_registry_add_destroy_hook(&webgpu_invalidate_tc_shader, this);
        tc_texture_registry_add_destroy_hook(&webgpu_invalidate_tc_texture, this);
        tc_mesh_registry_add_destroy_hook(&webgpu_invalidate_tc_mesh, this);
    }

    WebGpuRenderDevice::~WebGpuRenderDevice() {
        tc_mesh_registry_remove_destroy_hook(&webgpu_invalidate_tc_mesh, this);
        tc_texture_registry_remove_destroy_hook(&webgpu_invalidate_tc_texture, this);
        tc_shader_registry_remove_destroy_hook(&webgpu_invalidate_tc_shader, this);
        release_texture_op_state();
        for (auto& [_, entry] : tc_mesh_cache_) {
            if (entry.vbo)
                destroy(entry.vbo);
            if (entry.ebo)
                destroy(entry.ebo);
        }
        for (auto& [_, entry] : tc_texture_cache_) {
            if (entry.handle)
                destroy(entry.handle);
        }
        for (auto& [_, entry] : tc_shader_cache_) {
            if (entry.vs)
                destroy(entry.vs);
            if (entry.fs)
                destroy(entry.fs);
        }
        if (default_sampler_)
            destroy(default_sampler_);
        if (surface_)
            surface_.Unconfigure();
    }

    void WebGpuRenderDevice::wait_idle() {
        tc_log_warn("WebGPU: wait_idle is asynchronous and intentionally a no-op");
    }

    void WebGpuRenderDevice::ensure_texture_op_state() {
        if (texture_ops_)
            return;
        texture_ops_ = std::make_unique<TextureOpState>();

        auto create_op_shader =
            [this](ShaderStage stage, std::string_view source, std::string_view layout, const char* name) {
                ShaderDesc desc;
                desc.stage = stage;
                desc.source = source;
                desc.resource_layout_json = layout;
                desc.entry_point = stage == ShaderStage::Vertex ? "vs_main" : "fs_main";
                desc.debug_name = name;
                return create_shader(desc);
            };
        texture_ops_->clear_vertex = create_op_shader(
            ShaderStage::Vertex, texture_op_clear_wgsl, texture_op_clear_layout, "webgpu-texture-clear-vs");
        texture_ops_->clear_fragment = create_op_shader(
            ShaderStage::Fragment, texture_op_clear_wgsl, texture_op_clear_layout, "webgpu-texture-clear-fs");
        texture_ops_->blit_vertex = create_op_shader(
            ShaderStage::Vertex, texture_op_blit_wgsl, texture_op_blit_layout, "webgpu-texture-blit-vs");
        texture_ops_->blit_fragment = create_op_shader(
            ShaderStage::Fragment, texture_op_blit_wgsl, texture_op_blit_layout, "webgpu-texture-blit-fs");

        BufferDesc params;
        params.size = sizeof(float) * 4;
        params.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
        texture_ops_->clear_params = create_buffer(params);
        texture_ops_->blit_params = create_buffer(params);

        SamplerDesc sampler;
        sampler.min_filter = FilterMode::Linear;
        sampler.mag_filter = FilterMode::Linear;
        sampler.mip_filter = FilterMode::Nearest;
        sampler.address_u = AddressMode::ClampToEdge;
        sampler.address_v = AddressMode::ClampToEdge;
        sampler.address_w = AddressMode::ClampToEdge;
        texture_ops_->linear_sampler = create_sampler(sampler);
    }

    PipelineHandle WebGpuRenderDevice::texture_op_pipeline(PixelFormat format, uint32_t sample_count, bool blit) {
        ensure_texture_op_state();
        const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(format)) << 32) | sample_count;
        auto& cache = blit ? texture_ops_->blit_pipelines : texture_ops_->clear_pipelines;
        const auto found = cache.find(key);
        if (found != cache.end())
            return found->second;

        PipelineDesc desc;
        desc.vertex_shader = blit ? texture_ops_->blit_vertex : texture_ops_->clear_vertex;
        desc.fragment_shader = blit ? texture_ops_->blit_fragment : texture_ops_->clear_fragment;
        desc.color_formats = {format};
        desc.depth_format = PixelFormat::Undefined;
        desc.sample_count = sample_count;
        desc.raster.cull = CullMode::None;
        const PipelineHandle pipeline = create_pipeline(desc);
        cache.emplace(key, pipeline);
        return pipeline;
    }

    ResourceSetHandle
    WebGpuRenderDevice::texture_op_resource_set(PipelineHandle pipeline, TextureHandle source, bool blit) {
        ensure_texture_op_state();
        if (!blit) {
            const auto found = texture_ops_->clear_sets.find(pipeline.id);
            if (found != texture_ops_->clear_sets.end())
                return found->second;
        } else {
            const uint64_t key = (static_cast<uint64_t>(pipeline.id) << 32) | source.id;
            const auto found = texture_ops_->blit_sets.find(key);
            if (found != texture_ops_->blit_sets.end())
                return found->second;
        }

        std::array<BoundResourceBinding, 2> bindings;
        bindings[0].slot.kind = ShaderResourceKind::ConstantBuffer;
        bindings[0].slot.scope = ShaderResourceScope::Material;
        bindings[0].slot.stage_mask = blit ? 1u : 2u;
        bindings[0].slot.placement.kind = BackendPlacementKind::WebGPU;
        bindings[0].slot.placement.webgpu.binding = 0;
        bindings[0].slot.debug_name = blit ? "blit_params" : "clear_params";
        bindings[0].value.kind = BoundResourceKind::UniformBuffer;
        bindings[0].value.buffer = blit ? texture_ops_->blit_params : texture_ops_->clear_params;
        bindings[0].value.range = sizeof(float) * 4;

        uint32_t binding_count = 1;
        if (blit) {
            bindings[1].slot.kind = ShaderResourceKind::Texture;
            bindings[1].slot.scope = ShaderResourceScope::Material;
            bindings[1].slot.stage_mask = 2;
            bindings[1].slot.placement.kind = BackendPlacementKind::WebGPU;
            bindings[1].slot.placement.webgpu.binding = 1;
            bindings[1].slot.placement.webgpu.has_sampler_binding = true;
            bindings[1].slot.placement.webgpu.sampler_binding = 2;
            bindings[1].slot.debug_name = "source_texture";
            bindings[1].value.kind = BoundResourceKind::SampledTexture;
            bindings[1].value.texture = source;
            bindings[1].value.sampler = texture_ops_->linear_sampler;
            binding_count = 2;
        }

        BoundResourceGroupView group;
        group.scope = ShaderResourceScope::Material;
        group.bindings = bindings.data();
        group.binding_count = binding_count;
        BoundResourceSetDesc desc;
        desc.resource_layout_token = pipeline_resource_layout_token(pipeline);
        desc.groups = &group;
        desc.group_count = 1;
        const ResourceSetHandle set = create_bound_resource_set(desc);
        if (blit) {
            const uint64_t key = (static_cast<uint64_t>(pipeline.id) << 32) | source.id;
            texture_ops_->blit_sets.emplace(key, set);
        } else {
            texture_ops_->clear_sets.emplace(pipeline.id, set);
        }
        return set;
    }

    void WebGpuRenderDevice::release_texture_op_source(TextureHandle source) {
        if (!texture_ops_)
            return;
        for (auto it = texture_ops_->blit_sets.begin(); it != texture_ops_->blit_sets.end();) {
            if (static_cast<uint32_t>(it->first) == source.id) {
                destroy(it->second);
                it = texture_ops_->blit_sets.erase(it);
            } else {
                ++it;
            }
        }
    }

    void WebGpuRenderDevice::release_texture_op_state() {
        if (!texture_ops_)
            return;
        for (const auto& [_, set] : texture_ops_->blit_sets)
            destroy(set);
        for (const auto& [_, set] : texture_ops_->clear_sets)
            destroy(set);
        for (const auto& [_, pipeline] : texture_ops_->blit_pipelines)
            destroy(pipeline);
        for (const auto& [_, pipeline] : texture_ops_->clear_pipelines)
            destroy(pipeline);
        if (texture_ops_->clear_vertex)
            destroy(texture_ops_->clear_vertex);
        if (texture_ops_->clear_fragment)
            destroy(texture_ops_->clear_fragment);
        if (texture_ops_->blit_vertex)
            destroy(texture_ops_->blit_vertex);
        if (texture_ops_->blit_fragment)
            destroy(texture_ops_->blit_fragment);
        if (texture_ops_->clear_params)
            destroy(texture_ops_->clear_params);
        if (texture_ops_->blit_params)
            destroy(texture_ops_->blit_params);
        if (texture_ops_->linear_sampler)
            destroy(texture_ops_->linear_sampler);
        texture_ops_.reset();
    }

    void
    WebGpuRenderDevice::clear_texture(TextureHandle dst_handle, termin::LinearColor color, termin::Bounds2i viewport) {
        const WebGpuTexture* dst = textures_.get(dst_handle.id);
        if (!dst)
            fail("clear_texture requires a valid destination texture");
        if (!color_format(dst->desc.format) || !has_flag(dst->desc.usage, TextureUsage::ColorAttachment)) {
            fail("clear_texture requires a color-attachment destination texture");
        }
        const int width = static_cast<int>(dst->desc.width);
        const int height = static_cast<int>(dst->desc.height);
        if (viewport.x1 <= viewport.x0 || viewport.y1 <= viewport.y0)
            return;
        const int x0 = std::clamp(viewport.x0, 0, width);
        const int y0 = std::clamp(viewport.y0, 0, height);
        const int x1 = std::clamp(viewport.x1, 0, width);
        const int y1 = std::clamp(viewport.y1, 0, height);
        if (x1 <= x0 || y1 <= y0)
            return;

        RenderPassDesc pass;
        ColorAttachmentDesc attachment;
        attachment.texture = dst_handle;
        attachment.clear_color.r = color.r;
        attachment.clear_color.g = color.g;
        attachment.clear_color.b = color.b;
        attachment.clear_color.a = color.a;
        const bool full = x0 == 0 && y0 == 0 && x1 == width && y1 == height;
        attachment.load = full ? LoadOp::Clear : LoadOp::Load;
        pass.colors.push_back(attachment);
        PipelineHandle partial_pipeline;
        ResourceSetHandle partial_set;
        if (!full) {
            const termin::LinearColor params{color.r, color.g, color.b, color.a};
            ensure_texture_op_state();
            upload_buffer(texture_ops_->clear_params,
                          std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&params), sizeof(params)));
            partial_pipeline = texture_op_pipeline(dst->desc.format, dst->desc.sample_count, false);
            partial_set = texture_op_resource_set(partial_pipeline, {}, false);
        }
        std::unique_ptr<ICommandList> commands = create_command_list();
        commands->begin();
        commands->begin_render_pass(pass);
        if (!full) {
            commands->set_viewport(x0, y0, x1 - x0, y1 - y0);
            commands->set_scissor(x0, y0, x1 - x0, y1 - y0);
            commands->bind_pipeline(partial_pipeline);
            commands->bind_resource_set(partial_set);
            commands->draw(3);
        }
        commands->end_render_pass();
        commands->end();
        submit(*commands);
    }

    void WebGpuRenderDevice::blit_to_texture(TextureHandle dst_handle,
                                             TextureHandle src_handle,
                                             termin::Bounds2i src_rect,
                                             termin::Bounds2i dst_rect) {
        const WebGpuTexture* src = textures_.get(src_handle.id);
        const WebGpuTexture* dst = textures_.get(dst_handle.id);
        if (!src || !dst)
            fail("blit_to_texture requires valid textures");
        if (src_handle == dst_handle)
            fail("blit_to_texture does not support self-blits");
        if (!rect_inside(src_rect, src->desc.width, src->desc.height) ||
            !rect_inside(dst_rect, dst->desc.width, dst->desc.height)) {
            fail("blit_to_texture requires non-empty in-bounds regions");
        }
        if (!color_format(src->desc.format) || !color_format(dst->desc.format)) {
            fail("blit_to_texture requires color textures");
        }
        const bool fast_copy = src_rect.width() == dst_rect.width() && src_rect.height() == dst_rect.height() &&
                               src->desc.format == dst->desc.format && src->desc.sample_count == 1 &&
                               dst->desc.sample_count == 1 && has_flag(src->desc.usage, TextureUsage::CopySrc) &&
                               has_flag(dst->desc.usage, TextureUsage::CopyDst);
        if (fast_copy) {
            wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
            wgpu::TexelCopyTextureInfo source;
            source.texture = src->object;
            source.origin = {static_cast<uint32_t>(src_rect.x0), static_cast<uint32_t>(src_rect.y0), 0};
            wgpu::TexelCopyTextureInfo destination;
            destination.texture = dst->object;
            destination.origin = {static_cast<uint32_t>(dst_rect.x0), static_cast<uint32_t>(dst_rect.y0), 0};
            const wgpu::Extent3D extent{
                static_cast<uint32_t>(src_rect.width()), static_cast<uint32_t>(src_rect.height()), 1};
            encoder.CopyTextureToTexture(&source, &destination, &extent);
            wgpu::CommandBuffer command = encoder.Finish();
            queue_.Submit(1, &command);
            return;
        }
        if (src->desc.sample_count != 1) {
            if (src_rect.width() != static_cast<int>(src->desc.width) ||
                src_rect.height() != static_cast<int>(src->desc.height) ||
                dst_rect.width() != static_cast<int>(dst->desc.width) ||
                dst_rect.height() != static_cast<int>(dst->desc.height))
                fail("MSAA resolve requires full attachment rectangles");
            auto commands = create_command_list();
            commands->begin();
            commands->copy_texture(src_handle, dst_handle);
            commands->end();
            submit(*commands);
            return;
        }
        if (!linearly_filterable_color_format(src->desc.format)) {
            fail("shader blit source format does not support portable linear filtering");
        }
        if (!has_flag(src->desc.usage, TextureUsage::Sampled) ||
            !has_flag(dst->desc.usage, TextureUsage::ColorAttachment)) {
            fail("shader blit requires Sampled source and ColorAttachment destination usage");
        }

        const std::array<float, 4> params{{
            static_cast<float>(src_rect.x0) / static_cast<float>(src->desc.width),
            static_cast<float>(src_rect.y0) / static_cast<float>(src->desc.height),
            static_cast<float>(src_rect.width()) / static_cast<float>(src->desc.width),
            static_cast<float>(src_rect.height()) / static_cast<float>(src->desc.height),
        }};
        ensure_texture_op_state();
        upload_buffer(texture_ops_->blit_params,
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(params.data()), sizeof(params)));
        const PipelineHandle pipeline = texture_op_pipeline(dst->desc.format, dst->desc.sample_count, true);
        RenderPassDesc pass;
        ColorAttachmentDesc attachment;
        attachment.texture = dst_handle;
        attachment.load = LoadOp::Load;
        pass.colors.push_back(attachment);
        std::unique_ptr<ICommandList> commands = create_command_list();
        commands->begin();
        commands->begin_render_pass(pass);
        commands->set_viewport(dst_rect.x0, dst_rect.y0, dst_rect.width(), dst_rect.height());
        commands->set_scissor(dst_rect.x0, dst_rect.y0, dst_rect.width(), dst_rect.height());
        commands->bind_pipeline(pipeline);
        commands->bind_resource_set(texture_op_resource_set(pipeline, src_handle, true));
        commands->draw(3);
        commands->end_render_pass();
        commands->end();
        submit(*commands);
    }

    BufferHandle WebGpuRenderDevice::create_buffer(const BufferDesc& desc) {
        if (desc.size == 0)
            fail("create_buffer requires non-zero size");
        wgpu::BufferDescriptor native;
        native.size = desc.size;
        native.usage = buffer_usage(desc);
        if (native.usage == wgpu::BufferUsage::None)
            fail("create_buffer requires usage flags");
        wgpu::Buffer object = device_.CreateBuffer(&native);
        if (!object)
            fail("CreateBuffer failed");
        return {buffers_.add({std::move(object), desc})};
    }

    TextureHandle WebGpuRenderDevice::create_texture(const TextureDesc& desc) {
        if (desc.array_layers != 1) {
            tc_log(TC_LOG_ERROR, "WebGpuRenderDevice::create_texture: layered textures are not supported");
            return {};
        }
        if (desc.width == 0 || desc.height == 0 || desc.mip_levels == 0) {
            fail("create_texture requires a non-zero extent and mip count");
        }
        wgpu::TextureDescriptor native;
        native.size = {desc.width, desc.height, 1};
        native.mipLevelCount = desc.mip_levels;
        native.sampleCount = desc.sample_count;
        native.dimension = wgpu::TextureDimension::e2D;
        native.format = texture_format(desc.format);
        native.usage = texture_usage(desc.usage);
        if (native.usage == wgpu::TextureUsage::None)
            fail("create_texture requires usage flags");
        wgpu::Texture object = device_.CreateTexture(&native);
        if (!object)
            fail("CreateTexture failed");
        wgpu::TextureView view;
        wgpu::TextureView attachment_view;
        wgpu::TextureViewDescriptor view_desc;
        view_desc.baseMipLevel = 0;
        view_desc.mipLevelCount = desc.mip_levels;
        view_desc.baseArrayLayer = 0;
        view_desc.arrayLayerCount = 1;
        if (has_flag(desc.usage, TextureUsage::Sampled) || has_flag(desc.usage, TextureUsage::Storage)) {
            view_desc.aspect = color_format(desc.format) ? wgpu::TextureAspect::All : wgpu::TextureAspect::DepthOnly;
            view = object.CreateView(&view_desc);
        }
        if (has_flag(desc.usage, TextureUsage::ColorAttachment) ||
            has_flag(desc.usage, TextureUsage::DepthStencilAttachment)) {
            view_desc.aspect = wgpu::TextureAspect::All;
            view_desc.mipLevelCount = 1;
            attachment_view = object.CreateView(&view_desc);
        }
        return {textures_.add({std::move(object), std::move(view), std::move(attachment_view), desc, false})};
    }

    SamplerHandle WebGpuRenderDevice::create_sampler(const SamplerDesc& desc) {
        if (!std::isfinite(desc.max_anisotropy) || desc.max_anisotropy < 1.0f || desc.max_anisotropy > 16.0f ||
            std::floor(desc.max_anisotropy) != desc.max_anisotropy) {
            tc_log_error("WebGPU: unsupported sampler anisotropy=%g (integer range 1..16)", desc.max_anisotropy);
            return {};
        }
        if (desc.max_anisotropy > 1.0f && (desc.min_filter != FilterMode::Linear ||
                                         desc.mag_filter != FilterMode::Linear ||
                                         desc.mip_filter != FilterMode::Linear)) {
            tc_log_error("WebGPU: anisotropic sampler requires linear min/mag/mip filters");
            return {};
        }
        wgpu::SamplerDescriptor native;
        native.minFilter = filter(desc.min_filter);
        native.magFilter = filter(desc.mag_filter);
        native.mipmapFilter = mip_filter(desc.mip_filter);
        native.addressModeU = address(desc.address_u);
        native.addressModeV = address(desc.address_v);
        native.addressModeW = address(desc.address_w);
        native.maxAnisotropy = static_cast<uint16_t>(desc.max_anisotropy);
        if (desc.compare_enable)
            native.compare = compare(desc.compare_op);
        wgpu::Sampler object = device_.CreateSampler(&native);
        if (!object)
            fail("CreateSampler failed");
        return {samplers_.add({std::move(object), desc})};
    }

    ShaderHandle WebGpuRenderDevice::create_shader(const ShaderDesc& desc) {
        if (desc.stage == ShaderStage::Geometry)
            fail("geometry shaders are unsupported");
        if (desc.source.empty())
            fail("WebGPU shader requires prebuilt WGSL source");
        wgpu::ShaderSourceWGSL wgsl;
        wgsl.code = std::string_view(desc.source);
        wgpu::ShaderModuleDescriptor native;
        native.nextInChain = &wgsl;
        native.label = std::string_view(desc.debug_name);
        wgpu::ShaderModule object = device_.CreateShaderModule(&native);
        if (!object)
            fail("CreateShaderModule failed for '" + desc.debug_name + "'");
        return {shaders_.add({std::move(object), desc, parse_layout(desc)})};
    }

    PipelineHandle WebGpuRenderDevice::create_pipeline(const PipelineDesc& desc) {
        const WebGpuShader* vertex = shaders_.get(desc.vertex_shader.id);
        const WebGpuShader* fragment = shaders_.get(desc.fragment_shader.id);
        if (!vertex || !fragment)
            fail("pipeline references invalid shaders");
        if (desc.geometry_shader)
            fail("geometry shaders are unsupported");

        std::vector<WebGpuLayoutEntry> layout = vertex->layout;
        for (const WebGpuLayoutEntry& incoming : fragment->layout) {
            auto existing = std::find_if(
                layout.begin(), layout.end(), [&](const auto& item) { return item.binding == incoming.binding; });
            if (existing == layout.end()) {
                layout.push_back(incoming);
            } else {
                WebGpuLayoutEntry existing_contract = *existing;
                WebGpuLayoutEntry incoming_contract = incoming;
                existing_contract.stage_mask = 0;
                incoming_contract.stage_mask = 0;
                if (existing_contract != incoming_contract)
                    fail("shader stages disagree on WebGPU resource layout");
                existing->stage_mask |= incoming.stage_mask;
            }
        }

        std::vector<wgpu::BindGroupLayoutEntry> native_layout;
        for (const WebGpuLayoutEntry& item : layout) {
            if (item.kind == ShaderResourceKind::StorageTexture) {
                fail("storage textures are not enabled in this WebGPU slice");
            }
            wgpu::BindGroupLayoutEntry entry;
            entry.binding = item.binding;
            entry.visibility = shader_visibility(item.stage_mask);
            switch (item.kind) {
            case ShaderResourceKind::ConstantBuffer:
                entry.buffer.type = wgpu::BufferBindingType::Uniform;
                entry.buffer.minBindingSize = item.size;
                break;
            case ShaderResourceKind::StorageBuffer:
                if (item.access == webgpu::ResourceAccess::ReadOnly) {
                    entry.buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
                } else if (item.access == webgpu::ResourceAccess::ReadWrite) {
                    entry.buffer.type = wgpu::BufferBindingType::Storage;
                } else {
                    fail("unsupported WebGPU storage-buffer access for '" + item.name + "'");
                }
                entry.buffer.minBindingSize = item.size;
                break;
            case ShaderResourceKind::Texture:
                entry.texture.sampleType = texture_sample_type(item.sample_type);
                entry.texture.viewDimension = texture_view_dimension(item.view_dimension);
                entry.texture.multisampled = item.multisampled;
                break;
            case ShaderResourceKind::Sampler:
                entry.sampler.type = sampler_binding_type(item.sampler_kind);
                break;
            default:
                fail("unsupported WebGPU resource layout kind");
            }
            native_layout.push_back(entry);
            if (item.has_sampler_binding) {
                wgpu::BindGroupLayoutEntry sampler;
                sampler.binding = item.sampler_binding;
                sampler.visibility = entry.visibility;
                sampler.sampler.type = sampler_binding_type(item.sampler_kind);
                native_layout.push_back(sampler);
            }
        }
        std::sort(native_layout.begin(), native_layout.end(), [](const auto& a, const auto& b) {
            return a.binding < b.binding;
        });
        for (size_t index = 1; index < native_layout.size(); ++index) {
            if (native_layout[index - 1].binding == native_layout[index].binding) {
                fail("WebGPU bind group contains a binding collision");
            }
        }
        wgpu::BindGroupLayoutDescriptor bgl_desc;
        bgl_desc.entryCount = native_layout.size();
        bgl_desc.entries = native_layout.data();
        wgpu::BindGroupLayout bind_group_layout = device_.CreateBindGroupLayout(&bgl_desc);
        wgpu::PipelineLayoutDescriptor pipeline_layout_desc;
        pipeline_layout_desc.bindGroupLayoutCount = 1;
        pipeline_layout_desc.bindGroupLayouts = &bind_group_layout;
        wgpu::PipelineLayout pipeline_layout = device_.CreatePipelineLayout(&pipeline_layout_desc);

        std::vector<std::vector<wgpu::VertexAttribute>> attributes(desc.vertex_layouts.size());
        std::vector<wgpu::VertexBufferLayout> buffers(desc.vertex_layouts.size());
        for (size_t i = 0; i < desc.vertex_layouts.size(); ++i) {
            const VertexLayoutDesc& source = desc.vertex_layouts[i];
            if (source.use_shader_input_locations) {
                fail("WebGPU requires explicit vertex input locations");
            }
            attributes[i].reserve(source.attribute_count);
            for (uint32_t j = 0; j < source.attribute_count; ++j) {
                wgpu::VertexAttribute attribute;
                attribute.shaderLocation = source.attributes[j].location;
                attribute.offset = source.attributes[j].offset;
                attribute.format = vertex_format(source.attributes[j].format);
                attributes[i].push_back(attribute);
            }
            buffers[i].arrayStride = source.stride;
            buffers[i].stepMode = source.per_instance ? wgpu::VertexStepMode::Instance : wgpu::VertexStepMode::Vertex;
            buffers[i].attributeCount = attributes[i].size();
            buffers[i].attributes = attributes[i].data();
        }

        std::vector<wgpu::BlendState> blend_states(desc.color_formats.size());
        std::vector<wgpu::ColorTargetState> color_targets(desc.color_formats.size());
        for (size_t i = 0; i < color_targets.size(); ++i) {
            color_targets[i].format = texture_format(desc.color_formats[i]);
            color_targets[i].writeMask = static_cast<wgpu::ColorWriteMask>(
                (desc.color_mask.r ? static_cast<uint64_t>(wgpu::ColorWriteMask::Red) : 0) |
                (desc.color_mask.g ? static_cast<uint64_t>(wgpu::ColorWriteMask::Green) : 0) |
                (desc.color_mask.b ? static_cast<uint64_t>(wgpu::ColorWriteMask::Blue) : 0) |
                (desc.color_mask.a ? static_cast<uint64_t>(wgpu::ColorWriteMask::Alpha) : 0));
            if (desc.blend.enabled) {
                blend_states[i].color.operation = blend_operation(desc.blend.color_op);
                blend_states[i].color.srcFactor = blend_factor(desc.blend.src_color);
                blend_states[i].color.dstFactor = blend_factor(desc.blend.dst_color);
                blend_states[i].alpha.operation = blend_operation(desc.blend.alpha_op);
                blend_states[i].alpha.srcFactor = blend_factor(desc.blend.src_alpha);
                blend_states[i].alpha.dstFactor = blend_factor(desc.blend.dst_alpha);
                color_targets[i].blend = &blend_states[i];
            }
        }
        wgpu::FragmentState fragment_state;
        fragment_state.module = fragment->object;
        fragment_state.entryPoint = std::string_view(fragment->desc.entry_point);
        fragment_state.targetCount = color_targets.size();
        fragment_state.targets = color_targets.data();

        wgpu::DepthStencilState depth_state;
        wgpu::RenderPipelineDescriptor native;

        webgpu::NativeRasterState raster_state;
        switch (webgpu::map_raster_state(desc.raster, raster_state)) {
        case webgpu::RasterStateError::None:
            break;
        case webgpu::RasterStateError::UnsupportedPolygonMode:
            fail("only fill polygon mode is supported");
        case webgpu::RasterStateError::NonFiniteDepthBias:
            fail("depth bias values must be finite");
        case webgpu::RasterStateError::FractionalDepthBiasConstant:
            fail("depth bias constant must be an integer for WebGPU");
        case webgpu::RasterStateError::DepthBiasConstantOutOfRange:
            fail("depth bias constant is outside the WebGPU i32 range");
        }
        if (desc.raster.depth_bias_enabled && desc.depth_format == PixelFormat::Undefined) {
            fail("depth bias requires a depth attachment");
        }

        webgpu::NativePrimitiveState primitive_state;
        switch (webgpu::map_primitive_state(desc.topology, desc.strip_index_format, primitive_state)) {
        case webgpu::PrimitiveStateError::None:
            break;
        case webgpu::PrimitiveStateError::StripIndexFormatOnListTopology:
            fail("strip index format is only valid for line-strip and triangle-strip pipelines");
        }

        native.layout = pipeline_layout;
        native.vertex.module = vertex->object;
        native.vertex.entryPoint = std::string_view(vertex->desc.entry_point);
        native.vertex.bufferCount = buffers.size();
        native.vertex.buffers = buffers.data();
        native.fragment = &fragment_state;
        native.primitive.topology = topology(desc.topology);
        switch (primitive_state.strip_index_format) {
        case webgpu::NativeStripIndexFormat::Undefined:
            native.primitive.stripIndexFormat = wgpu::IndexFormat::Undefined;
            break;
        case webgpu::NativeStripIndexFormat::Uint16:
            native.primitive.stripIndexFormat = wgpu::IndexFormat::Uint16;
            break;
        case webgpu::NativeStripIndexFormat::Uint32:
            native.primitive.stripIndexFormat = wgpu::IndexFormat::Uint32;
            break;
        }
        native.primitive.frontFace =
            desc.raster.front_face == FrontFace::CCW ? wgpu::FrontFace::CCW : wgpu::FrontFace::CW;
        native.primitive.cullMode =
            desc.raster.cull == CullMode::None
                ? wgpu::CullMode::None
                : (desc.raster.cull == CullMode::Front ? wgpu::CullMode::Front : wgpu::CullMode::Back);
        native.multisample.count = desc.sample_count;
        if (desc.depth_format != PixelFormat::Undefined) {
            depth_state.format = texture_format(desc.depth_format);
            depth_state.depthWriteEnabled = desc.depth_stencil.depth_write;
            depth_state.depthCompare = desc.depth_stencil.depth_test ? compare(desc.depth_stencil.depth_compare)
                                                                     : wgpu::CompareFunction::Always;
            depth_state.depthBias = raster_state.depth_bias;
            depth_state.depthBiasSlopeScale = raster_state.depth_bias_slope_scale;
            depth_state.depthBiasClamp = raster_state.depth_bias_clamp;
            native.depthStencil = &depth_state;
        }
        wgpu::RenderPipeline object = device_.CreateRenderPipeline(&native);
        if (!object)
            fail("CreateRenderPipeline failed");
        WebGpuPipeline pipeline{std::move(object), std::move(bind_group_layout), desc, 0, std::move(layout)};
        const uint32_t id = pipelines_.add(std::move(pipeline));
        pipelines_.get(id)->layout_token = id;
        return {id};
    }

    ResourceSetHandle WebGpuRenderDevice::create_bound_resource_set(const BoundResourceSetDesc& desc) {
        WebGpuPipeline* pipeline = pipelines_.get(static_cast<uint32_t>(desc.resource_layout_token));
        if (!pipeline || desc.resource_layout_token == 0) {
            fail("resource set references an invalid pipeline layout token");
        }
        std::vector<wgpu::BindGroupEntry> entries;
        for (uint32_t group_index = 0; group_index < desc.group_count; ++group_index) {
            const BoundResourceGroupView& group = desc.groups[group_index];
            for (uint32_t binding_index = 0; binding_index < group.binding_count; ++binding_index) {
                const BoundResourceBinding& binding = group.bindings[binding_index];
                if (binding.slot.placement.kind != BackendPlacementKind::WebGPU ||
                    binding.slot.placement.webgpu.group != 0) {
                    fail(std::string("resource '") + bound_resource_debug_name(binding) +
                         "' has no WebGPU group-0 placement");
                }
                const auto layout_item =
                    std::find_if(pipeline->layout.begin(), pipeline->layout.end(), [&](const WebGpuLayoutEntry& item) {
                        return item.binding == binding.slot.placement.webgpu.binding;
                    });
                if (layout_item == pipeline->layout.end() || layout_item->kind != binding.slot.kind) {
                    fail(std::string("resource '") + bound_resource_debug_name(binding) +
                         "' does not match the pipeline layout");
                }
                const bool value_kind_matches = (layout_item->kind == ShaderResourceKind::ConstantBuffer &&
                                                 binding.value.kind == BoundResourceKind::UniformBuffer) ||
                                                (layout_item->kind == ShaderResourceKind::StorageBuffer &&
                                                 binding.value.kind == BoundResourceKind::StorageBuffer) ||
                                                (layout_item->kind == ShaderResourceKind::Texture &&
                                                 binding.value.kind == BoundResourceKind::SampledTexture) ||
                                                (layout_item->kind == ShaderResourceKind::Sampler &&
                                                 binding.value.kind == BoundResourceKind::Sampler);
                if (!value_kind_matches) {
                    fail(std::string("resource '") + bound_resource_debug_name(binding) +
                         "' value kind does not match its shader contract");
                }
                wgpu::BindGroupEntry native;
                native.binding = binding.slot.placement.webgpu.binding;
                switch (binding.value.kind) {
                case BoundResourceKind::UniformBuffer:
                case BoundResourceKind::StorageBuffer: {
                    const WebGpuBuffer* buffer = buffers_.get(binding.value.buffer.id);
                    if (!buffer)
                        fail("resource set references an invalid buffer");
                    native.buffer = buffer->object;
                    native.offset = binding.value.offset;
                    native.size =
                        binding.value.range == 0 ? buffer->desc.size - binding.value.offset : binding.value.range;
                    entries.push_back(native);
                    break;
                }
                case BoundResourceKind::SampledTexture: {
                    const WebGpuTexture* texture = textures_.get(binding.value.texture.id);
                    if (!texture)
                        fail("sampled texture binding references an invalid texture");
                    if (layout_item->view_dimension != webgpu::TextureViewDimension::e2D)
                        fail("sampled texture requires a view dimension unsupported by this WebGPU backend");
                    if (layout_item->multisampled != (texture->desc.sample_count > 1))
                        fail("sampled texture multisample state does not match its shader contract");
                    if ((layout_item->view_aspect == webgpu::TextureViewAspect::DepthOnly) !=
                        depth_format(texture->desc.format)) {
                        fail("sampled texture aspect does not match its shader contract");
                    }
                    const bool sample_type_matches =
                        (layout_item->sample_type == webgpu::TextureSampleType::Depth &&
                         depth_format(texture->desc.format)) ||
                        (layout_item->sample_type == webgpu::TextureSampleType::Float &&
                         color_format(texture->desc.format) &&
                         (linearly_filterable_color_format(texture->desc.format) || float32_filterable_enabled_)) ||
                        (layout_item->sample_type == webgpu::TextureSampleType::UnfilterableFloat &&
                         color_format(texture->desc.format));
                    if (!sample_type_matches)
                        fail("sampled texture format does not match its shader sample type");
                    native.textureView = texture->view;
                    entries.push_back(native);
                    if (layout_item->has_sampler_binding) {
                        const SamplerHandle sampler_handle =
                            binding.value.sampler ? binding.value.sampler : default_sampler_;
                        const WebGpuSampler* sampler = samplers_.get(sampler_handle.id);
                        if (!sampler || !sampler_matches(layout_item->sampler_kind, sampler->desc))
                            fail("sampled texture sampler does not match its shader contract");
                        wgpu::BindGroupEntry sampler_entry;
                        sampler_entry.binding = layout_item->sampler_binding;
                        sampler_entry.sampler = sampler->object;
                        entries.push_back(sampler_entry);
                    } else if (binding.value.sampler) {
                        fail("textureLoad-only resource unexpectedly provides a sampler");
                    }
                    break;
                }
                case BoundResourceKind::Sampler: {
                    const SamplerHandle sampler_handle =
                        binding.value.sampler ? binding.value.sampler : default_sampler_;
                    const WebGpuSampler* sampler = samplers_.get(sampler_handle.id);
                    if (!sampler || !sampler_matches(layout_item->sampler_kind, sampler->desc))
                        fail("sampler does not match its shader contract");
                    native.sampler = sampler->object;
                    entries.push_back(native);
                    break;
                }
                }
            }
        }
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.binding < b.binding; });
        size_t expected_entry_count = 0;
        for (const WebGpuLayoutEntry& item : pipeline->layout) {
            expected_entry_count += item.has_sampler_binding ? 2u : 1u;
        }
        if (entries.size() != expected_entry_count) {
            for (const WebGpuLayoutEntry& item : pipeline->layout) {
                const auto has_binding = [&](uint32_t slot) {
                    return std::any_of(entries.begin(), entries.end(), [&](const auto& e) { return e.binding == slot; });
                };
                if (!has_binding(item.binding) || (item.has_sampler_binding && !has_binding(item.sampler_binding))) {
                    fail("resource set missing WebGPU binding for '" + item.name + "'");
                }
            }
            fail("resource set provides extra WebGPU bindings");
        }
        for (size_t index = 1; index < entries.size(); ++index) {
            if (entries[index - 1].binding == entries[index].binding) {
                fail("resource set provides the same WebGPU binding more than once");
            }
        }
        wgpu::BindGroupDescriptor native;
        native.layout = pipeline->bind_group_layout;
        native.entryCount = entries.size();
        native.entries = entries.data();
        wgpu::BindGroup object = device_.CreateBindGroup(&native);
        if (!object)
            fail("CreateBindGroup failed");
        return {resource_sets_.add({std::move(object), desc.resource_layout_token})};
    }

    void WebGpuRenderDevice::destroy(BufferHandle handle) {
        buffers_.remove(handle.id);
    }
    void WebGpuRenderDevice::destroy(TextureHandle handle) {
        release_texture_op_source(handle);
        if (handle == acquired_surface_texture_)
            acquired_surface_texture_ = {};
        textures_.remove(handle.id);
    }
    void WebGpuRenderDevice::destroy(SamplerHandle handle) {
        samplers_.remove(handle.id);
    }
    void WebGpuRenderDevice::destroy(ShaderHandle handle) {
        shaders_.remove(handle.id);
    }
    void WebGpuRenderDevice::destroy(PipelineHandle handle) {
        pipelines_.remove(handle.id);
    }
    void WebGpuRenderDevice::destroy(ResourceSetHandle handle) {
        resource_sets_.remove(handle.id);
    }

    void WebGpuRenderDevice::upload_buffer(BufferHandle dst, std::span<const uint8_t> data, uint64_t offset) {
        const WebGpuBuffer* buffer = buffers_.get(dst.id);
        if (!buffer || offset + data.size() > buffer->desc.size)
            fail("buffer upload is out of bounds");
        queue_.WriteBuffer(buffer->object, offset, data.data(), data.size());
    }

    void WebGpuRenderDevice::upload_texture(TextureHandle dst, std::span<const uint8_t> data, uint32_t mip) {
        const WebGpuTexture* texture = textures_.get(dst.id);
        if (!texture)
            fail("texture upload references an invalid texture");
        const uint32_t width = std::max(1u, texture->desc.width >> mip);
        const uint32_t height = std::max(1u, texture->desc.height >> mip);
        upload_texture_region(dst, 0, 0, width, height, data, mip);
    }

    void WebGpuRenderDevice::upload_texture_region(TextureHandle dst,
                                                   uint32_t x,
                                                   uint32_t y,
                                                   uint32_t width,
                                                   uint32_t height,
                                                   std::span<const uint8_t> data,
                                                   uint32_t mip) {
        const WebGpuTexture* texture = textures_.get(dst.id);
        if (!texture || mip >= texture->desc.mip_levels)
            fail("invalid texture upload target");
        const uint32_t mip_width = std::max(1u, texture->desc.width >> mip);
        const uint32_t mip_height = std::max(1u, texture->desc.height >> mip);
        const uint32_t stride = width * bytes_per_pixel(texture->desc.format);
        if (x + width > mip_width || y + height > mip_height || data.size() != static_cast<size_t>(stride) * height) {
            fail("texture upload region or byte count is invalid");
        }
        wgpu::TexelCopyTextureInfo destination;
        destination.texture = texture->object;
        destination.mipLevel = mip;
        destination.origin = {x, y, 0};
        wgpu::TexelCopyBufferLayout layout;
        layout.bytesPerRow = stride;
        layout.rowsPerImage = height;
        wgpu::Extent3D extent{width, height, 1};
        queue_.WriteTexture(&destination, data.data(), data.size(), &layout, &extent);
    }

    void WebGpuRenderDevice::read_buffer(BufferHandle, std::span<uint8_t>, uint64_t) {
        fail("synchronous buffer readback is unsupported by WebGPU; use an async API");
    }

    uintptr_t WebGpuRenderDevice::pipeline_resource_layout_token(PipelineHandle handle) const {
        const WebGpuPipeline* pipeline = pipelines_.get(handle.id);
        return pipeline ? pipeline->layout_token : 0;
    }

    TextureDesc WebGpuRenderDevice::texture_desc(TextureHandle handle) const {
        const WebGpuTexture* texture = textures_.get(handle.id);
        return texture ? texture->desc : TextureDesc{};
    }

    std::unique_ptr<ICommandList> WebGpuRenderDevice::create_command_list(QueueType queue) {
        if (queue != QueueType::Graphics)
            fail("only the WebGPU graphics queue is exposed");
        return std::make_unique<WebGpuCommandList>(*this);
    }

    void WebGpuRenderDevice::submit(ICommandList& command_list) {
        auto* webgpu = dynamic_cast<WebGpuCommandList*>(&command_list);
        if (!webgpu)
            fail("command list belongs to another backend");
        wgpu::CommandBuffer command = webgpu->take_command_buffer();
        if (!command)
            fail("command list was not ended before submit");
        queue_.Submit(1, &command);
    }

    void WebGpuRenderDevice::present() {
        if (!acquired_surface_texture_)
            fail("present called without an acquired surface texture");
#if !defined(__EMSCRIPTEN__)
        surface_.Present();
        textures_.remove(acquired_surface_texture_.id);
        acquired_surface_texture_ = {};
#endif
        // Browser WebGPU presents at the end of requestAnimationFrame and
        // wgpuSurfacePresent deliberately aborts. Retain the current texture
        // through that boundary; acquire_surface_texture releases it at the
        // beginning of the next frame.
    }

    void WebGpuRenderDevice::configure_surface(uint32_t width, uint32_t height) {
        if (width == 0 || height == 0)
            fail("surface extent must be non-zero");
        if (acquired_surface_texture_) {
            textures_.remove(acquired_surface_texture_.id);
            acquired_surface_texture_ = {};
        }
        wgpu::SurfaceConfiguration config;
        config.device = device_;
        config.format = surface_format_;
        // Register the compatible alternate attachment view. Chart shaders emit
        // linear-light RGB, whereas pre-encoded display images use the base view.
        const PixelFormat base = surface_pixel_format();
        const auto alternate_encoding = is_srgb_format(base) ? TextureEncoding::Linear : TextureEncoding::SRGB;
        const auto alternate_view = texture_format(pixel_format_for_encoding(base, alternate_encoding));
        config.viewFormatCount = 1;
        config.viewFormats = &alternate_view;
        config.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopyDst;
        config.width = width;
        config.height = height;
        config.presentMode = wgpu::PresentMode::Fifo;
        config.alphaMode = wgpu::CompositeAlphaMode::Opaque;
        surface_.Configure(&config);
        surface_width_ = width;
        surface_height_ = height;
    }

    TextureHandle WebGpuRenderDevice::acquire_surface_texture() {
        return acquire_surface_texture(texture_encoding_for_format(surface_pixel_format()));
    }

    TextureHandle WebGpuRenderDevice::acquire_surface_texture(TextureEncoding attachment_encoding) {
        if (acquired_surface_texture_) {
            textures_.remove(acquired_surface_texture_.id);
            acquired_surface_texture_ = {};
        }
        wgpu::SurfaceTexture surface_texture;
        surface_.GetCurrentTexture(&surface_texture);
        if (surface_texture.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal &&
            surface_texture.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal) {
            fail("GetCurrentTexture failed with status " +
                 std::to_string(static_cast<unsigned>(surface_texture.status)));
        }
        TextureDesc desc;
        desc.width = surface_width_;
        desc.height = surface_height_;
        desc.format = pixel_format_for_encoding(surface_pixel_format(), attachment_encoding);
        desc.usage = TextureUsage::ColorAttachment | TextureUsage::CopyDst;
        wgpu::TextureViewDescriptor view_desc;
        view_desc.format = texture_format(desc.format);
        view_desc.mipLevelCount = 1;
        view_desc.arrayLayerCount = 1;
        wgpu::TextureView attachment_view = surface_texture.texture.CreateView(&view_desc);
        acquired_surface_texture_ = {
            textures_.add({std::move(surface_texture.texture), {}, std::move(attachment_view), desc, true})};
        return acquired_surface_texture_;
    }

    PixelFormat WebGpuRenderDevice::surface_pixel_format() const {
        if (surface_format_ == wgpu::TextureFormat::BGRA8Unorm)
            return PixelFormat::BGRA8_UNorm;
        if (surface_format_ == wgpu::TextureFormat::RGBA8Unorm)
            return PixelFormat::RGBA8_UNorm;
        if (surface_format_ == wgpu::TextureFormat::BGRA8UnormSrgb)
            return PixelFormat::BGRA8_sRGB;
        if (surface_format_ == wgpu::TextureFormat::RGBA8UnormSrgb)
            return PixelFormat::RGBA8_sRGB;
        fail("canvas selected an unsupported surface format");
    }

} // namespace tgfx
