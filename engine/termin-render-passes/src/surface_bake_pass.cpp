#include <termin/render/surface_bake_pass.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <tcbase/tc_log.hpp>
#include <termin/materials/bake_surface.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/material_ubo_apply.hpp>
#include <termin/render/standard_gbuffer_pass.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>

namespace termin {
    namespace {

        constexpr size_t VERTEX_FLOATS = 12;
        constexpr size_t TRIANGLE_FLOATS = 3 * VERTEX_FLOATS;
        constexpr size_t TEXEL_FLOATS = 12;

        // Emit both halves front-facing: the tile winding is synthetic and
        // must never reverse the authored normal in a two-sided evaluator.
        // Each tile has two triangles ACB and BCA. The second triangle maps
        // (u,v) to (1-v,1-u), so either side of the rasterizer's top-left rule
        // gives identical attributes for texel centers exactly on edge BC.
        constexpr std::array<size_t, 6> TILE_VERTICES = {0, 2, 1, 1, 2, 0};
        constexpr const char* BAKE_VERTEX_SOURCE = R"slang(
import termin_prelude;
import termin_vertex_transform;
import termin_material_vertex_output_adapter;

struct BakeDraw {
    uint4 grid;
};
[[TerminScope("draw")]]
ConstantBuffer<BakeDraw> bake_draw;

[shader("vertex")]
VertexOutput vs_main(TerminMeshVertexInput input, uint vertex_id : SV_VertexID) {
    TerminWorldVertex world;
    world.position = input.position;
    world.normal = normalize(input.normal);
    world.uv = input.uv;
    world.tangent = float4(0.0);
    float3 t = input.tangent.xyz - dot(input.tangent.xyz, world.normal) * world.normal;
    if (abs(input.tangent.w) > 0.5 && length(t) > 0.001) {
        world.tangent = float4(normalize(t), input.tangent.w);
    }

    VertexOutput output = termin_material_vertex_output(world);
    uint tri = vertex_id / 6;
    uint k = vertex_id % 6;
    float2 tile = float2(tri % bake_draw.grid.x, tri / bake_draw.grid.x);
    float2 corner = float2((k == 2 || k == 3 || k == 5) ? 1.0 : 0.0,
                           (k == 1 || k == 4 || k == 5) ? 1.0 : 0.0);
    output.position = termin_to_native_clip(
        termin_pixel_to_clip(tile + corner, 0.5, 1.0, float2(bake_draw.grid.xy)));
    return output;
}
)slang";

        tgfx::VertexLayoutDesc bake_vertex_layout() {
            tgfx::VertexLayoutDesc layout;
            layout.stride = VERTEX_FLOATS * sizeof(float);
            layout.use_shader_input_locations = true;
            layout.attribute_count = 4;
            layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, "position"};
            layout.attributes[1] = {1, tgfx::VertexFormat::Float3, 3 * sizeof(float), "normal"};
            layout.attributes[2] = {2, tgfx::VertexFormat::Float2, 6 * sizeof(float), "uv"};
            layout.attributes[3] = {3, tgfx::VertexFormat::Float4, 8 * sizeof(float), "tangent"};
            return layout;
        }

        const tc_material_phase* bake_phase(const tc_material* raw) {
            if (!raw) {
                throw std::invalid_argument("SurfaceBakePass requires a loaded material");
            }
            if (raw->texture_source_count != 0) {
                throw std::invalid_argument("SurfaceBakePass cannot bake dynamic material texture sources");
            }
            const tc_material_phase* phases[TC_MATERIAL_MAX_PHASES]{};
            if (tc_material_get_phases_for_phase(raw, TC_PHASE_OPAQUE, phases, TC_MATERIAL_MAX_PHASES) != 1) {
                throw std::invalid_argument("SurfaceBakePass requires exactly one opaque phase");
            }
            return phases[0];
        }

        TcShader assemble_bake_shader(const TcShader& producer) {
            MaterialPipelineShaderAssemblyRequest request;
            request.material = material_pipeline_material_contract_from_shader(producer);
            request.pass.debug_name = "surface_bake";
            request.pass.fragment_composition = MaterialFragmentComposition::SurfaceConsumer;
            request.pass.surface_consumer = standard_gbuffer_material_pass_contract().surface_consumer;
            request.vertex_transform.debug_name = "surface_bake_tiles_v2";
            request.vertex_transform.vertex_inputs = material_pipeline_full_material_mesh_input();
            request.vertex_transform.produced_fragment_input = material_pipeline_standard_material_fragment_interface();
            request.vertex_transform.resources.push_back(
                material_pipeline_draw_resource_decl("bake_draw", TC_SHADER_STAGE_VERTEX, 16u));
            request.vertex_source_override = BAKE_VERTEX_SOURCE;
            request.variant_op = TC_SHADER_VARIANT_NONE;
            request.shader_name = std::string("SurfaceBake_") + producer.name();
            request.shader_uuid = material_pipeline_shader_intent_fingerprint(
                producer, TC_SHADER_VARIANT_NONE, request.vertex_transform, request.pass);
            auto result = material_pipeline_assemble_shader(request);
            if (!result.ok()) {
                std::string message = "Cannot assemble " + request.shader_name;
                for (const auto& diagnostic : result.diagnostics) {
                    message += "\n" + diagnostic.message;
                }
                throw std::runtime_error(message);
            }
            return std::move(result.shader);
        }

        std::unique_ptr<tgfx::IRenderDevice> create_bake_device() {
            auto device = tgfx::create_device(tgfx::BackendType::Vulkan);
            if (!device || device->backend_type() != tgfx::BackendType::Vulkan) {
                throw std::runtime_error("SurfaceBakePass requires a Vulkan device");
            }
            return device;
        }

    } // namespace

    struct SurfaceBakePass::Impl {
        struct Variant {
            TcShader source;
            uint32_t version;
            TcShader shader;
        };
        std::unique_ptr<tgfx::IRenderDevice> device = create_bake_device();
        tgfx::PipelineCache cache{*device};
        tgfx::RenderContext2 context{*device, cache};
        std::unordered_map<std::string, Variant> variants;
        tgfx::RenderPassDesc pass;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<float> stream;
        std::vector<float> readback;

        ~Impl() {
            device->wait_idle();
            release_targets();
        }

        void release_targets() {
            for (const auto& color : pass.colors) {
                device->destroy(color.texture);
            }
            pass.colors.clear();
            width = height = 0;
        }

        void ensure_targets(uint32_t w, uint32_t h) {
            if (w == width && h == height) {
                return;
            }
            release_targets();
            tgfx::TextureDesc desc;
            desc.width = w;
            desc.height = h;
            desc.format = tgfx::PixelFormat::RGBA32F;
            desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc;
            for (size_t i = 0; i < 3; ++i) {
                auto texture = device->create_texture(desc);
                if (!texture) {
                    throw std::runtime_error("SurfaceBakePass failed to allocate float color attachments");
                }
                pass.colors.emplace_back().texture = texture;
            }
            width = w;
            height = h;
        }

        TcShader shader_for(const TcShader& source) {
            const auto read = source.read();
            validate_bake_surface(read.get());
            const auto cached = variants.find(source.uuid());
            if (cached != variants.end() && tc_shader_handle_eq(cached->second.source.handle, source.handle) &&
                cached->second.version == source.version()) {
                return cached->second.shader;
            }
            TcShader shader = assemble_bake_shader(source);
            variants.insert_or_assign(source.uuid(), Variant{source, source.version(), shader});
            return shader;
        }

        void render(const tc_material_phase* phase, const MaterialPhaseTextureReads& textures,
                    const TcShader& shader, uint32_t columns, uint32_t rows) {
            tgfx::RenderContextFrameScope frame;
            frame.begin(context);
            if (!context.begin_pass(pass)) {
                throw std::runtime_error("SurfaceBakePass could not begin the Vulkan render pass");
            }
            context.set_viewport(0, 0, width, height);
            context.set_depth_test(false);
            context.set_depth_write(false);
            context.set_blend(false);
            context.set_cull(tgfx::CullMode::Back);
            context.set_polygon_mode(tgfx::PolygonMode::Fill);
            context.clear_resource_bindings();
            MaterialPipelineShaderBinding binding;
            const auto read = shader.read();
            if (!ensure_material_pipeline_shader(context, *device, read.get(), "SurfaceBakePass", binding)) {
                throw std::runtime_error(std::string("SurfaceBakePass cannot load shader ") + shader.name());
            }
            const uint32_t grid[4] = {columns, rows, 0, 0};
            const MaterialPipelineUniformUpload draw{
                tc_shader_find_resource_binding(binding.shader, "bake_draw"), grid, sizeof(grid)};
            MaterialPipelineResourceView resources;
            resources.uniforms = &draw;
            resources.uniform_count = 1;
            if (!draw.binding ||
                !prepare_material_pipeline_resources(context, *device, binding.shader, phase, resources,
                                                     textures.captured())) {
                throw std::runtime_error("SurfaceBakePass cannot bind material resources");
            }
            context.draw_transient_arrays(stream.data(),
                                          static_cast<uint32_t>(stream.size() * sizeof(float)),
                                          static_cast<uint32_t>(stream.size() / VERTEX_FLOATS),
                                          bake_vertex_layout(),
                                          tgfx::PrimitiveTopology::TriangleList);
            context.end_pass();
            frame.finish();
            device->wait_idle();
        }

        void read_tiles(size_t count, uint32_t columns, uint32_t resolution, float* output) {
            readback.resize(size_t(width) * height * 4);
            for (size_t i = 0; i < pass.colors.size(); ++i) {
                if (!device->read_texture_rgba_float(pass.colors[i].texture, readback.data())) {
                    throw std::runtime_error("SurfaceBakePass Vulkan texture readback failed");
                }
                for (size_t tri = 0; tri < count; ++tri) {
                    const size_t origin = ((tri / columns) * width + tri % columns) * resolution;
                    for (size_t y = 0; y < resolution; ++y) {
                        const float* src = readback.data() + (origin + y * width) * 4;
                        float* dst = output + ((tri * resolution + y) * resolution) * TEXEL_FLOATS + i * 4;
                        for (size_t x = 0; x < resolution; ++x, src += 4, dst += TEXEL_FLOATS) {
                            if (!std::isfinite(src[0]) || !std::isfinite(src[1]) || !std::isfinite(src[2]) ||
                                !std::isfinite(src[3]) || (i == 1 && src[0] == 0.f && src[1] == 0.f && src[2] == 0.f)) {
                                throw std::runtime_error("SurfaceBakePass received invalid or uncovered texels");
                            }
                            std::copy_n(src, 4, dst);
                        }
                    }
                }
            }
        }
    };

    SurfaceBakePass::SurfaceBakePass() try
        : impl_(std::make_unique<Impl>()) {
    } catch (const std::exception& e) {
        tc::Log::error("[SurfaceBakePass] initialization failed: %s", e.what());
        throw;
    }

    SurfaceBakePass::~SurfaceBakePass() = default;

    void SurfaceBakePass::configure_shader_artifacts(const std::string& artifact_root,
                                                     const std::string& cache_root,
                                                     const std::string& compiler_path,
                                                     bool dev_compile_enabled) {
        impl_->device->configure_shader_artifacts(
            ShaderArtifactResolver(artifact_root, cache_root, compiler_path, dev_compile_enabled));
    }

    void SurfaceBakePass::bake(const TcMaterial& material,
                               std::span<const float> vertices,
                               uint32_t resolution,
                               std::span<float> output) try {
        if (resolution == 0 || resolution > 32 || vertices.size() % TRIANGLE_FLOATS != 0) {
            throw std::invalid_argument("Expected [N,3,12] vertices and resolution in [1,32]");
        }
        const size_t count = vertices.size() / TRIANGLE_FLOATS;
        const size_t tile_size = resolution * resolution * TEXEL_FLOATS;
        if (output.size() % tile_size != 0 || output.size() / tile_size != count) {
            throw std::invalid_argument("SurfaceBakePass output must have shape [N,R,R,12]");
        }
        const auto held = material.read_loaded();
        const tc_material_phase* phase = bake_phase(held.get());
        // A multi-batch bake must see one image and sampler per authored slot.
        const MaterialPhaseTextureReads textures(*phase, MaterialPhaseTextureReads::Access::Synchronous);
        const TcShader shader = impl_->shader_for(TcShader(phase->shader).pinned());
        // Bound both GPU attachments and expanded vertex data even for R=1.
        const uint32_t max_axis = std::min(2048u, impl_->device->capabilities().max_texture_dimension_2d) / resolution;
        if (!max_axis) {
            throw std::runtime_error("SurfaceBakePass resolution exceeds the Vulkan texture limit");
        }
        const size_t batch_limit = std::min(65536u, max_axis * max_axis);
        for (size_t start = 0; start < count; start += batch_limit) {
            const size_t batch = std::min(count - start, batch_limit);
            const uint32_t columns = std::min(static_cast<uint32_t>(batch), max_axis);
            const uint32_t rows = static_cast<uint32_t>((batch + columns - 1) / columns);
            impl_->ensure_targets(columns * resolution, rows * resolution);
            impl_->stream.resize(batch * TILE_VERTICES.size() * VERTEX_FLOATS);
            auto dst = impl_->stream.begin();
            for (size_t tri = start; tri < start + batch; ++tri) {
                for (const size_t index : TILE_VERTICES) {
                    dst = std::copy_n(
                        vertices.data() + tri * TRIANGLE_FLOATS + index * VERTEX_FLOATS, VERTEX_FLOATS, dst);
                }
            }
            impl_->render(phase, textures, shader, columns, rows);
            impl_->read_tiles(batch, columns, resolution, output.data() + start * tile_size);
        }
    } catch (const std::exception& e) {
        tc::Log::error("[SurfaceBakePass] material '%s': %s", material.name(), e.what());
        throw;
    }

} // namespace termin
