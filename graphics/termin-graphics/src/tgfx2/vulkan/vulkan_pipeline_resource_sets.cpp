#include "tcbase/profiler_scope.hpp"
#ifdef TGFX2_HAS_VULKAN

#include <vulkan/vulkan.h>

#include "tgfx2/internal/shader_logging.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"
#include "tgfx2/vulkan/vulkan_shader_compiler.hpp"
#include "tgfx2/vulkan/vulkan_type_conversions.hpp"
#include "vulkan_spirv_reflection.hpp"
#include "tgfx2/vulkan/internal/spirv_input_validation.hpp"
#include "tgfx2/vulkan/internal/shader_target.hpp"
#include "vulkan_stats.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
#include <utility>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

extern "C" {
#include <tcbase/tc_log.h>
}

namespace tgfx {

    // --- Per-pipeline descriptor set layout ---

    static uint64_t hash_descriptor_bindings(const std::vector<VkShaderResource::DescriptorBinding>& bindings) {
        // FNV-1a over descriptor layout and fallback requirements. Sorted for determinism
        // because reflection order is not guaranteed stable.
        auto sorted = bindings;
        std::sort(sorted.begin(),
                  sorted.end(),
                  [](const VkShaderResource::DescriptorBinding& a, const VkShaderResource::DescriptorBinding& b) {
                      return a.binding < b.binding;
                  });
        uint64_t h = 0xcbf29ce484222325ull;
        for (const auto& b : sorted) {
            h ^= static_cast<uint64_t>(b.binding);
            h *= 0x100000001b3ull;
            h ^= static_cast<uint64_t>(b.descriptor_type);
            h *= 0x100000001b3ull;
            h ^= static_cast<uint64_t>(b.count);
            h *= 0x100000001b3ull;
            h ^= static_cast<uint64_t>(b.depth_comparison);
            h *= 0x100000001b3ull;
        }
        return h;
    }

    VkDescriptorSetLayout VulkanRenderDevice::get_or_create_descriptor_set_layout(
        const std::vector<VkShaderResource::DescriptorBinding>& bindings) {
        if (bindings.empty())
            return VK_NULL_HANDLE;

        const uint64_t hash = hash_descriptor_bindings(bindings);
        {
            auto it = descriptor_layout_cache_.find(hash);
            if (it != descriptor_layout_cache_.end())
                return it->second;
        }

        DescriptorLayout metadata;
        auto& vk_bindings = metadata.bindings;
        // Deduplicate: VS and FS may share the same binding (e.g. per_frame UBO).
        // Keep the first occurrence; count sums if the same binding is used for
        // an array in both stages, but for simplicity we just deduplicate by key.
        std::unordered_map<uint32_t, VkDescriptorSetLayoutBinding> seen;
        for (const auto& b : bindings) {
            if (b.depth_comparison)
                metadata.depth_comparison_bindings.push_back(b.binding);
            auto it = seen.find(b.binding);
            if (it != seen.end()) {
                // Same binding from both stages — keep the one with the higher
                // descriptorCount and merge stageFlags.
                it->second.descriptorCount = std::max(it->second.descriptorCount, b.count);
                it->second.stageFlags |= VK_SHADER_STAGE_ALL_GRAPHICS;
                continue;
            }
            VkDescriptorSetLayoutBinding lb{};
            lb.binding = b.binding;
            lb.descriptorType = b.descriptor_type;
            lb.descriptorCount = b.count;
            lb.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;
            seen[b.binding] = lb;
        }
        vk_bindings.reserve(seen.size());
        for (auto& [_, lb] : seen)
            vk_bindings.push_back(lb);

        VkDescriptorSetLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = static_cast<uint32_t>(vk_bindings.size());
        ci.pBindings = vk_bindings.data();

        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkResult rc = vkCreateDescriptorSetLayout(device_, &ci, nullptr, &layout);
        if (rc != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice: vkCreateDescriptorSetLayout failed for %zu bindings: VkResult=%d",
                   vk_bindings.size(),
                   static_cast<int>(rc));
            descriptor_layout_cache_.emplace(hash, VK_NULL_HANDLE);
            return VK_NULL_HANDLE;
        }
        descriptor_layout_cache_.emplace(hash, layout);
        descriptor_layouts_.emplace(layout, std::move(metadata));
        return layout;
    }

    VkPipelineLayout VulkanRenderDevice::get_or_create_pipeline_layout(VkDescriptorSetLayout set_layout) {
        // A pipeline with no descriptor resources still needs a valid
        // VkPipelineLayout (e.g. for push constants). Vulkan allows
        // setLayoutCount=0; use a sentinel to cache the "null set" layout.
        VkDescriptorSetLayout cache_key =
            set_layout ? set_layout : reinterpret_cast<VkDescriptorSetLayout>(static_cast<uintptr_t>(1));
        {
            auto it = pipeline_layout_cache_.find(cache_key);
            if (it != pipeline_layout_cache_.end())
                return it->second;
        }

        VkPushConstantRange pc_range{};
        pc_range.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS;
        pc_range.offset = 0;
        pc_range.size = 128;

        VkPipelineLayoutCreateInfo pl_ci{};
        pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        if (set_layout) {
            pl_ci.setLayoutCount = 1;
            pl_ci.pSetLayouts = &set_layout;
        }
        pl_ci.pushConstantRangeCount = 1;
        pl_ci.pPushConstantRanges = &pc_range;

        VkPipelineLayout layout = VK_NULL_HANDLE;
        if (vkCreatePipelineLayout(device_, &pl_ci, nullptr, &layout) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create pipeline layout");
        }
        pipeline_layout_cache_.emplace(cache_key, layout);
        return layout;
    }

    // --- Shader ---

    ShaderHandle VulkanRenderDevice::create_shader(const ShaderDesc& desc) {
        std::vector<uint32_t> spirv;

        try {
            if (desc.stage == ShaderStage::Geometry && !enabled_features_.geometryShader)
                throw std::runtime_error("Vulkan geometry shaders are unsupported by this device");
            if (!desc.bytecode.empty()) {
                if (const char* error = vulkan_detail::spirv_input_error(desc.bytecode))
                    throw std::runtime_error(error);
                spirv.resize(desc.bytecode.size() / sizeof(uint32_t));
                std::memcpy(spirv.data(), desc.bytecode.data(), desc.bytecode.size());
            } else if (!desc.source.empty()) {
                vk::SpirvCompileResult result;
                {
                    VulkanStatsTimer timer(g_shader_compile_us);
                    result = vk::compile_glsl_to_spirv(desc.source, desc.stage, api_version_, desc.entry_point);
                }
                if (!result.success) {
                    throw std::runtime_error("Shader compilation failed: " + result.error_message);
                }
                spirv = std::move(result.spirv);
            } else {
                throw std::runtime_error("Shader has neither SPIR-V bytecode nor source");
            }

            const auto binary = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(spirv.data()),
                                                         spirv.size() * sizeof(uint32_t));
            if (const char* error = vulkan_detail::spirv_input_error(binary))
                throw std::runtime_error(error);
            const auto target = vulkan_detail::shader_target(api_version_);
            if (spirv[1] > target.spirv) {
                throw std::runtime_error("SPIR-V version " + std::to_string((spirv[1] >> 16) & 0xff) + "." +
                                         std::to_string((spirv[1] >> 8) & 0xff) + " exceeds Vulkan " +
                                         std::to_string(VK_API_VERSION_MAJOR(api_version_)) + "." +
                                         std::to_string(VK_API_VERSION_MINOR(api_version_)) + " core baseline");
            }

            VkShaderResource res;
            res.stage = desc.stage;
            res.entry_point = desc.entry_point;
            res.debug_name = desc.debug_name;
            if (!spirv.empty()) {
                std::string reflected_entry = reflect_spirv_stage_entry_point(spirv, desc.stage);
                if (reflected_entry.empty())
                    throw std::runtime_error("SPIR-V has no entry point for the requested shader stage");
                if (!reflected_entry.empty()) {
                    if (reflected_entry != desc.entry_point && internal::shader_verbose_logging_enabled()) {
                        tc_log(TC_LOG_DEBUG,
                               "[VulkanRenderDevice] shader entry remapped from source entry "
                               "to SPIR-V entry: debug='%s' stage=%d source_entry='%s' "
                               "spirv_entry='%s'",
                               desc.debug_name.c_str(),
                               static_cast<int>(desc.stage),
                               desc.entry_point.c_str(),
                               reflected_entry.c_str());
                    }
                    res.entry_point = std::move(reflected_entry);
                }
            }
            if (desc.stage == ShaderStage::Vertex) {
                SpirvVertexInputs inputs;
                {
                    VulkanStatsTimer timer(g_shader_reflect_us);
                    inputs = reflect_spirv_vertex_inputs(spirv, res.entry_point);
                }
                res.vertex_input_locations_known = inputs.known;
                res.vertex_input_locations = std::move(inputs.locations);
            }

            // Reflect descriptor bindings from SPIR-V for per-pipeline layouts.
            res.descriptor_bindings = reflect_spirv_descriptor_bindings(spirv);

            VkShaderModuleCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            ci.codeSize = spirv.size() * sizeof(uint32_t);
            ci.pCode = spirv.data();

            {
                VulkanStatsTimer timer(g_shader_module_us);
                if (vkCreateShaderModule(device_, &ci, nullptr, &res.module) != VK_SUCCESS) {
                    throw std::runtime_error("Failed to create shader module");
                }
            }
            vulkan_stats_increment(g_shader_count);

            return {shaders_.add(std::move(res))};
        } catch (const std::bad_alloc& e) {
            tc_log(TC_LOG_ERROR,
                   "[VulkanRenderDevice] create_shader bad_alloc: debug='%s' stage=%d entry='%s' "
                   "source_bytes=%zu bytecode_bytes=%zu spirv_words=%zu: %s",
                   desc.debug_name.c_str(),
                   static_cast<int>(desc.stage),
                   desc.entry_point.c_str(),
                   desc.source.size(),
                   desc.bytecode.size(),
                   spirv.size(),
                   e.what());
            throw;
        } catch (const std::exception& e) {
            tc_log(TC_LOG_ERROR,
                   "[VulkanRenderDevice] create_shader failed: debug='%s' stage=%d entry='%s' "
                   "source_bytes=%zu bytecode_bytes=%zu spirv_words=%zu: %s",
                   desc.debug_name.c_str(),
                   static_cast<int>(desc.stage),
                   desc.entry_point.c_str(),
                   desc.source.size(),
                   desc.bytecode.size(),
                   spirv.size(),
                   e.what());
            throw;
        }
    }

    // --- Pipeline ---

    struct VulkanRenderDevice::PreparedPipeline {
        VkPipelineResource resource;
        std::array<VkShaderResource, 3> stages{};
        size_t color_count = 0;
    };

    PipelineHandle VulkanRenderDevice::create_pipeline(const PipelineDesc& desc) {
        PreparedPipeline input;
        if (!prepare_pipeline(desc, input))
            return {};
        compile_pipeline(device_, pipeline_cache_, input);
        return {pipelines_.add(std::move(input.resource))};
    }

    bool VulkanRenderDevice::prepare_pipeline(const PipelineDesc& desc, PreparedPipeline& out) {
        if (desc.view_count == 0 || desc.view_count >= 32 ||
            (desc.view_count > 1 && (!multiview_enabled_ || desc.view_count > max_multiview_views_))) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice: invalid pipeline view_count=%u (multiview=%d max=%u)",
                   desc.view_count,
                   multiview_enabled_ ? 1 : 0,
                   max_multiview_views_);
            return false;
        }
        auto& res = out.resource;
        res.desc = desc;

        if ((desc.geometry_shader && (!enabled_features_.geometryShader || desc.view_count > 1)) ||
            (desc.raster.depth_bias_clamp != 0.0f && !enabled_features_.depthBiasClamp) ||
            (desc.raster.polygon_mode != PolygonMode::Fill && !enabled_features_.fillModeNonSolid)) {
            tc_log_error("VulkanRenderDevice: pipeline requests a disabled geometry/raster feature");
            return false;
        }

        // Reflect every graphics stage, including resources used only by geometry.
        std::vector<VkShaderResource::DescriptorBinding> merged_bindings;
        auto* vs = get_shader(desc.vertex_shader);
        auto* fs = get_shader(desc.fragment_shader);
        const auto* gs = get_shader(desc.geometry_shader);
        if (!vs || (desc.fragment_shader && !fs) || (desc.geometry_shader && !gs)) {
            tc_log_error("VulkanRenderDevice: invalid shader handle in graphics pipeline");
            return false;
        }
        merged_bindings.insert(merged_bindings.end(), vs->descriptor_bindings.begin(), vs->descriptor_bindings.end());
        if (fs) {
            merged_bindings.insert(
                merged_bindings.end(), fs->descriptor_bindings.begin(), fs->descriptor_bindings.end());
        }
        if (gs) {
            merged_bindings.insert(
                merged_bindings.end(), gs->descriptor_bindings.begin(), gs->descriptor_bindings.end());
        }
        for (const auto& binding : merged_bindings) {
            if (binding.descriptor_type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) {
                tc_log_error("VulkanRenderDevice: storage texture pipelines are unsupported");
                return false;
            }
        }
        res.descriptor_set_layout = get_or_create_descriptor_set_layout(merged_bindings);
        res.layout = get_or_create_pipeline_layout(res.descriptor_set_layout);

        if (merged_bindings.empty()) {
            tc_log(TC_LOG_WARN,
                   "VulkanRenderDevice: create_pipeline vs='%s' fs='%s' — "
                   "no descriptor bindings reflected from SPIR-V",
                   vs->debug_name.c_str(),
                   fs ? fs->debug_name.c_str() : "null");
        }

        // Get or create render pass from formats. `needs_depth` is driven
        // by the attachment presence (depth_format != Undefined), NOT by the
        // depth_test/depth_write flags — a pipeline that has depth_test off
        // still needs a render pass compatible with passes that carry a
        // depth attachment. Conversely a pass with no depth attachment must
        // produce a pipeline whose cached RP also has no depth slot, or
        // vkCmdDraw fails with "RenderPasses incompatible".
        // Pass the raw color_formats through — depth-only passes (ShadowPass,
        // DepthPass) carry an empty list, and the pipeline's cached render
        // pass must also have zero color attachments to stay compatible with
        // the framebuffer begin_render_pass binds. Previous behaviour of
        // force-pushing RGBA8_UNorm produced a 1-color RP that mismatched a
        // 0-color framebuffer → vkCreateFramebuffer attachmentCount error.
        std::vector<PixelFormat> color_fmts = desc.color_formats;
        // Drop any `Undefined` entries — caller may have zero-initialised
        // slots we should not attach.
        color_fmts.erase(std::remove(color_fmts.begin(), color_fmts.end(), PixelFormat::Undefined), color_fmts.end());
        bool needs_depth = desc.depth_format != PixelFormat::Undefined;
        {
            VulkanStatsTimer timer(g_pipeline_renderpass_us);
            const std::vector<LoadOp> color_loads(color_fmts.size(), LoadOp::Clear);
            const std::vector<StoreOp> color_stores(color_fmts.size(), StoreOp::Store);
            const uint32_t view_mask = desc.view_count > 1 ? ((1u << desc.view_count) - 1u) : 0u;
            res.render_pass = get_or_create_render_pass(color_fmts,
                                                        color_loads,
                                                        color_stores,
                                                        desc.depth_format,
                                                        needs_depth,
                                                        desc.sample_count,
                                                        LoadOp::Clear,
                                                        StoreOp::Store,
                                                        view_mask,
                                                        desc.color_resolve_mask);
        }
        out.color_count = color_fmts.size();
        out.stages[0] = *vs;
        if (fs)
            out.stages[1] = *fs;
        if (gs)
            out.stages[2] = *gs;
        return true;
    }

    // Only owned values and native dependencies pinned by the owner cross
    // this boundary. In particular no shader pool or layout map is consulted.
    void VulkanRenderDevice::compile_pipeline(VkDevice device, VkPipelineCache cache, PreparedPipeline& input) {
        auto& res = input.resource;
        const auto& desc = res.desc;
        // Shader stages
        std::vector<VkPipelineShaderStageCreateInfo> stages;
        auto add_stage = [&](const VkShaderResource* sh, VkShaderStageFlagBits vk_stage) {
            VkPipelineShaderStageCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            si.stage = vk_stage;
            si.module = sh->module;
            si.pName = sh->entry_point.c_str();
            stages.push_back(si);
        };
        add_stage(&input.stages[0], VK_SHADER_STAGE_VERTEX_BIT);
        if (desc.fragment_shader)
            add_stage(&input.stages[1], VK_SHADER_STAGE_FRAGMENT_BIT);
        if (desc.geometry_shader)
            add_stage(&input.stages[2], VK_SHADER_STAGE_GEOMETRY_BIT);
        const VkShaderResource* vertex_shader = &input.stages[0];

        // Vertex input
        std::vector<VkVertexInputBindingDescription> bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        uint32_t reflected_attr_index = 0;
        for (uint32_t i = 0; i < desc.vertex_layouts.size(); ++i) {
            const auto& vl = desc.vertex_layouts[i];
            VkVertexInputBindingDescription bd{};
            bd.binding = i;
            bd.stride = vl.stride;
            bd.inputRate = vl.per_instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
            bindings.push_back(bd);

            const uint32_t attribute_count = std::min(vl.attribute_count, TGFX2_VERTEX_ATTRIBUTE_MAX);
            for (uint32_t attr_index = 0; attr_index < attribute_count; ++attr_index) {
                const VertexAttributeDesc& attr = vl.attributes[attr_index];
                uint32_t location = attr.location;
                if (vl.use_shader_input_locations) {
                    if (!vertex_shader || !vertex_shader->vertex_input_locations_known) {
                        tc_log(TC_LOG_ERROR,
                               "[VulkanRenderDevice] shader-owned vertex input layout requested "
                               "but reflection is unavailable: shader='%s' binding=%u "
                               "attribute_index=%u",
                               vertex_shader ? vertex_shader->debug_name.c_str() : "null",
                               i,
                               attr_index);
                        continue;
                    }
                    if (reflected_attr_index >= vertex_shader->vertex_input_locations.size()) {
                        tc_log(TC_LOG_ERROR,
                               "[VulkanRenderDevice] shader-owned vertex input layout has more "
                               "attributes than the shader entry point declares: shader='%s' "
                               "binding=%u attribute_index=%u reflected_attribute_index=%u "
                               "shader_locations=[%s]",
                               vertex_shader->debug_name.c_str(),
                               i,
                               attr_index,
                               reflected_attr_index,
                               join_u32s(vertex_shader->vertex_input_locations).c_str());
                        continue;
                    }
                    location = vertex_shader->vertex_input_locations[reflected_attr_index];
                    ++reflected_attr_index;
                }
                if (!vertex_shader_uses_location(vertex_shader, location)) {
                    continue;
                }
                VkVertexInputAttributeDescription ad{};
                ad.location = location;
                ad.binding = i;
                ad.format = vk::to_vk_vertex_format(attr.format);
                ad.offset = attr.offset;
                attributes.push_back(ad);
            }
        }

        if (vertex_shader && vertex_shader->vertex_input_locations_known) {
            std::vector<uint32_t> provided_locations;
            provided_locations.reserve(attributes.size());
            for (const auto& attr : attributes) {
                provided_locations.push_back(attr.location);
            }
            std::sort(provided_locations.begin(), provided_locations.end());
            provided_locations.erase(std::unique(provided_locations.begin(), provided_locations.end()),
                                     provided_locations.end());

            std::vector<uint32_t> missing_locations;
            for (uint32_t location : vertex_shader->vertex_input_locations) {
                if (!vertex_attributes_have_location(attributes, location)) {
                    missing_locations.push_back(location);
                }
            }

            if (!missing_locations.empty()) {
                const std::string shader_name = vertex_shader->debug_name.empty()
                                                    ? std::string("<unnamed vertex shader>")
                                                    : vertex_shader->debug_name;
                tc_log(TC_LOG_ERROR,
                       "[VulkanRenderDevice] vertex input mismatch before pipeline creation: "
                       "shader='%s' shader_handle=%u entry='%s' requires_locations=[%s] "
                       "provided_locations=[%s] missing_locations=[%s] raw_vertex_layouts={%s} "
                       "effective_vk_attributes={%s}. This usually means the shader declares "
                       "an input the mesh/drawable layout does not provide, or the pass filtered "
                       "the layout more aggressively than the shader interface allows.",
                       shader_name.c_str(),
                       desc.vertex_shader.id,
                       vertex_shader->entry_point.c_str(),
                       join_u32s(vertex_shader->vertex_input_locations).c_str(),
                       join_u32s(provided_locations).c_str(),
                       join_u32s(missing_locations).c_str(),
                       describe_vertex_layouts(desc.vertex_layouts).c_str(),
                       describe_vk_vertex_attributes(attributes).c_str());
            }
        } else if (vertex_shader) {
            const std::string shader_name =
                vertex_shader->debug_name.empty() ? std::string("<unnamed vertex shader>") : vertex_shader->debug_name;
            tc_log(TC_LOG_WARN,
                   "[VulkanRenderDevice] vertex shader input reflection unavailable: "
                   "shader='%s' shader_handle=%u entry='%s'; Vulkan validation may be "
                   "the first place to report vertex input mismatches.",
                   shader_name.c_str(),
                   desc.vertex_shader.id,
                   vertex_shader->entry_point.c_str());
        }

        VkPipelineVertexInputStateCreateInfo vertex_input{};
        vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertex_input.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
        vertex_input.pVertexBindingDescriptions = bindings.data();
        vertex_input.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
        vertex_input.pVertexAttributeDescriptions = attributes.data();

        VkPipelineInputAssemblyStateCreateInfo input_assembly{};
        input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        input_assembly.topology = vk::to_vk_topology(desc.topology);

        // Dynamic viewport/scissor. No VkPipelineViewportDepthClipControl —
        // we target Vulkan-native NDC Z ∈ [0,1] everywhere; OpenGL reaches
        // the same convention via glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE).
        VkPipelineViewportStateCreateInfo viewport_state{};
        viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport_state.viewportCount = 1;
        viewport_state.scissorCount = 1;

        VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic_state{};
        dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic_state.dynamicStateCount = 2;
        dynamic_state.pDynamicStates = dynamic_states;

        // Rasterization
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = vk::to_vk_polygon_mode(desc.raster.polygon_mode);
        raster.cullMode = vk::to_vk_cull_mode(desc.raster.cull);
        raster.frontFace = vk::to_vk_front_face(desc.raster.front_face);
        raster.lineWidth = 1.0f;
        raster.depthBiasEnable = desc.raster.depth_bias_enabled ? VK_TRUE : VK_FALSE;
        raster.depthBiasConstantFactor = desc.raster.depth_bias_constant;
        raster.depthBiasSlopeFactor = desc.raster.depth_bias_slope;
        raster.depthBiasClamp = desc.raster.depth_bias_clamp;

        // Multisample
        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(desc.sample_count);

        // Depth/stencil
        VkPipelineDepthStencilStateCreateInfo depth_stencil{};
        depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depth_stencil.depthTestEnable = desc.depth_stencil.depth_test ? VK_TRUE : VK_FALSE;
        depth_stencil.depthWriteEnable = desc.depth_stencil.depth_write ? VK_TRUE : VK_FALSE;
        depth_stencil.depthCompareOp = vk::to_vk_compare(desc.depth_stencil.depth_compare);

        // Blend — one attachment per color output. Must match subpass's
        // colorAttachmentCount, else VUID-VkGraphicsPipelineCreateInfo-
        // renderPass-06041 fires and some drivers silently reject the draw
        // (shadow/depth-only passes were hit by this — 0 color attachments
        // in the subpass but attachmentCount=1 on the pipeline).
        std::vector<VkPipelineColorBlendAttachmentState> blend_atts(input.color_count);
        for (auto& ba : blend_atts) {
            ba.blendEnable = desc.blend.enabled ? VK_TRUE : VK_FALSE;
            ba.srcColorBlendFactor = vk::to_vk_blend_factor(desc.blend.src_color);
            ba.dstColorBlendFactor = vk::to_vk_blend_factor(desc.blend.dst_color);
            ba.colorBlendOp = vk::to_vk_blend_op(desc.blend.color_op);
            ba.srcAlphaBlendFactor = vk::to_vk_blend_factor(desc.blend.src_alpha);
            ba.dstAlphaBlendFactor = vk::to_vk_blend_factor(desc.blend.dst_alpha);
            ba.alphaBlendOp = vk::to_vk_blend_op(desc.blend.alpha_op);
            ba.colorWriteMask = (desc.color_mask.r ? VK_COLOR_COMPONENT_R_BIT : 0u) |
                                (desc.color_mask.g ? VK_COLOR_COMPONENT_G_BIT : 0u) |
                                (desc.color_mask.b ? VK_COLOR_COMPONENT_B_BIT : 0u) |
                                (desc.color_mask.a ? VK_COLOR_COMPONENT_A_BIT : 0u);
        }

        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = static_cast<uint32_t>(blend_atts.size());
        blend.pAttachments = blend_atts.empty() ? nullptr : blend_atts.data();

        // Create pipeline
        VkGraphicsPipelineCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pi.stageCount = static_cast<uint32_t>(stages.size());
        pi.pStages = stages.data();
        pi.pVertexInputState = &vertex_input;
        pi.pInputAssemblyState = &input_assembly;
        pi.pViewportState = &viewport_state;
        pi.pRasterizationState = &raster;
        pi.pMultisampleState = &multisample;
        pi.pDepthStencilState = &depth_stencil;
        pi.pColorBlendState = &blend;
        pi.pDynamicState = &dynamic_state;
        pi.layout = res.layout;
        pi.renderPass = res.render_pass;
        pi.subpass = 0;

        {
            VulkanStatsTimer timer(g_pipeline_create_us);
            VkResult result = vkCreateGraphicsPipelines(device, cache, 1, &pi, nullptr, &res.pipeline);
            if (result != VK_SUCCESS) {
                tc_log_error("VulkanRenderDevice: vkCreateGraphicsPipelines failed (%d)", int(result));
                throw std::runtime_error("Failed to create graphics pipeline");
            }
        }
        vulkan_stats_increment(g_pipeline_count);
    }

    // At most one bounded batch per device. The device owns the future, never
    // the caller. Even a dropped ticket cannot block the window on its destructor.
    struct VulkanRenderDevice::PipelineWork {
        VkDevice device;
        std::weak_ptr<PipelineTicket> ticket;
        std::atomic<bool> stop{false};
        std::vector<PreparedPipeline> inputs;
        std::vector<VkShaderModule> retired_modules;
        std::future<void> worker;

        ~PipelineWork() {
            if (worker.valid())
                worker.wait();
            for (auto& input : inputs)
                if (input.resource.pipeline)
                    vkDestroyPipeline(device, input.resource.pipeline, nullptr);
            for (auto module : retired_modules)
                vkDestroyShaderModule(device, module, nullptr);
        }
    };

    void VulkanRenderDevice::retire_shader_module(VkShaderModule module) {
        // Layouts and render passes already live for the lifetime of the device.
        if (pipeline_work_)
            pipeline_work_->retired_modules.push_back(module);
        else
            vkDestroyShaderModule(device_, module, nullptr);
    }

    void VulkanRenderDevice::discard_pipeline_work(bool shutdown) {
        using namespace std::chrono_literals;
        if (!pipeline_work_ || (!shutdown && !pipeline_work_->ticket.expired()))
            return;
        pipeline_work_->stop = true;
        if (!shutdown && pipeline_work_->worker.wait_for(0s) != std::future_status::ready)
            return;
        auto work = std::move(pipeline_work_);
        try {
            work->worker.get();
        } catch (const std::exception& e) {
            tc_log_error("VulkanRenderDevice: discarded pipeline batch failed: %s", e.what());
        }
    }

    std::shared_ptr<PipelineTicket> VulkanRenderDevice::start_pipelines(std::span<const PipelineDesc> batch) {
        discard_pipeline_work(false);
        if (pipeline_work_)
            return {};
        if (batch.empty() || batch.size() > batch_limit)
            throw std::invalid_argument("Invalid Vulkan pipeline batch size");
        auto work = std::make_shared<PipelineWork>();
        auto ticket = std::make_shared<PipelineTicket>();
        work->device = device_;
        work->ticket = ticket;
        for (const auto& desc : batch)
            if (!prepare_pipeline(desc, work->inputs.emplace_back()))
                throw std::runtime_error("Failed to prepare Vulkan graphics pipeline");
        work->worker = std::async(std::launch::async, [job = work.get(), cache = pipeline_cache_] {
            for (auto& input : job->inputs) {
                if (job->stop || job->ticket.expired())
                    break;
                compile_pipeline(job->device, cache, input);
            }
        });
        pipeline_work_ = std::move(work);
        return ticket;
    }

    bool VulkanRenderDevice::take_pipelines(const PipelineTicket& ticket, std::vector<PipelineHandle>& results) {
        using namespace std::chrono_literals;
        if (!pipeline_work_ || pipeline_work_->ticket.lock().get() != &ticket)
            throw std::logic_error("Unknown Vulkan pipeline preparation ticket");
        if (pipeline_work_->worker.wait_for(0s) != std::future_status::ready)
            return false;
        auto work = std::move(pipeline_work_);
        work->worker.get();
        results.reserve(work->inputs.size());
        for (auto& input : work->inputs) {
            results.push_back({pipelines_.add(std::move(input.resource))});
            input.resource.pipeline = VK_NULL_HANDLE;
        }
        return true;
    }

    // --- Resource set ---

    namespace {

        struct DynSlot {
            uint32_t binding = 0;
            uint32_t array_element = 0;
            uint32_t offset = 0;
        };

        static uint64_t descriptor_base_offset(const VulkanResolvedResourceBinding& binding, BufferHandle ring) {
            return ring && binding.buffer == ring &&
                           binding.expected_descriptor_type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
                       ? 0u : binding.offset;
        }

        static bool same_descriptor_bindings(std::span<const VulkanResolvedResourceBinding> a,
                                             std::span<const VulkanResolvedResourceBinding> b, BufferHandle ring) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                const auto& x = a[i];
                const auto& y = b[i];
                if (x.binding != y.binding || x.array_element != y.array_element ||
                    x.expected_descriptor_type != y.expected_descriptor_type || x.kind != y.kind ||
                    x.buffer != y.buffer || x.texture != y.texture || x.sampler != y.sampler ||
                    x.range != y.range || descriptor_base_offset(x, ring) != descriptor_base_offset(y, ring))
                    return false;
            }
            return true;
        }

        static uint64_t hash_resolved_resource_bindings(uintptr_t resource_layout_token,
                                                        std::span<const VulkanResolvedResourceBinding> bindings,
                                                        uint64_t domain, BufferHandle ring) {
            // FNV-1a over descriptor identity, including the buffer's base
            // offset. Bind-time dynamic offsets are supplied independently to
            // vkCmdBindDescriptorSets. Ring UBO slices share a zero base offset.
            uint64_t h = 0xcbf29ce484222325ull;
            auto mix = [&h](uint64_t v) {
                h ^= v;
                h *= 0x100000001b3ull;
            };
            mix(domain);
            for (const VulkanResolvedResourceBinding& b : bindings) {
                mix(b.binding);
                mix(b.array_element);
                mix(static_cast<uint64_t>(b.expected_descriptor_type));
                mix(static_cast<uint64_t>(b.kind));
                mix(b.buffer.id);
                mix(descriptor_base_offset(b, ring));
                mix(b.range);
                mix(b.texture.id);
                mix(b.sampler.id);
            }
            mix(resource_layout_token);
            return h;
        }

        static bool descriptor_kind_matches_layout(BackendDescriptorKind descriptor_kind,
                                                   VkDescriptorType layout_type) {
            switch (descriptor_kind) {
            case BackendDescriptorKind::UniformBuffer:
                return layout_type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                       layout_type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            case BackendDescriptorKind::StorageBuffer:
                return layout_type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            case BackendDescriptorKind::SampledTexture:
                return layout_type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
                       layout_type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            case BackendDescriptorKind::Sampler:
                return layout_type == VK_DESCRIPTOR_TYPE_SAMPLER;
            case BackendDescriptorKind::StorageTexture:
                return layout_type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            case BackendDescriptorKind::None:
            default:
                return false;
            }
        }

        static VkDescriptorType expected_descriptor_type_from_layout(BackendDescriptorKind descriptor_kind,
                                                                     VkDescriptorType layout_type) {
            if (!descriptor_kind_matches_layout(descriptor_kind, layout_type)) {
                return VK_DESCRIPTOR_TYPE_MAX_ENUM;
            }
            return layout_type;
        }

        static bool bound_value_kind_matches_descriptor_kind(BoundResourceKind value_kind,
                                                             BackendDescriptorKind descriptor_kind) {
            switch (descriptor_kind) {
            case BackendDescriptorKind::UniformBuffer:
                return value_kind == BoundResourceKind::UniformBuffer;
            case BackendDescriptorKind::StorageBuffer:
                return value_kind == BoundResourceKind::StorageBuffer;
            case BackendDescriptorKind::SampledTexture:
                return value_kind == BoundResourceKind::SampledTexture;
            case BackendDescriptorKind::Sampler:
                return value_kind == BoundResourceKind::Sampler;
            case BackendDescriptorKind::StorageTexture:
            case BackendDescriptorKind::None:
            default:
                return false;
            }
        }

        static const VkDescriptorSetLayoutBinding*
        find_layout_binding(const std::vector<VkDescriptorSetLayoutBinding>& layout_bindings, uint32_t binding) {
            for (const VkDescriptorSetLayoutBinding& lb : layout_bindings) {
                if (lb.binding == binding)
                    return &lb;
            }
            return nullptr;
        }

        static void sort_resolved_bindings(std::vector<VulkanResolvedResourceBinding>& bindings) {
            std::sort(bindings.begin(),
                      bindings.end(),
                      [](const VulkanResolvedResourceBinding& a, const VulkanResolvedResourceBinding& b) {
                          if (a.binding != b.binding)
                              return a.binding < b.binding;
                          return a.array_element < b.array_element;
                      });
        }

    } // namespace

    ResourceSetHandle
    VulkanRenderDevice::create_resolved_resource_set(VkDescriptorSetLayout layout,
                                                     const DescriptorLayout& descriptor_layout,
                                                     uintptr_t resource_layout_token,
                                                     std::span<const VulkanResolvedResourceBinding> resolved_bindings,
                                                     VkResourceSetResource res,
                                                     uint64_t cache_domain) {
        const tc::ProfilerScope profile_scope("Vulkan resource set");
        const auto& layout_bindings = descriptor_layout.bindings;
        bool has_ring = false;
        if (ring_ubo_handle_) {
            for (const VulkanResolvedResourceBinding& b : resolved_bindings) {
                if (b.buffer == ring_ubo_handle_) {
                    has_ring = true;
                    break;
                }
            }
        }

        auto find_resolved_binding = [&](uint32_t binding,
                                         uint32_t array_element) -> const VulkanResolvedResourceBinding* {
            for (const VulkanResolvedResourceBinding& b : resolved_bindings) {
                if (b.binding == binding && b.array_element == array_element) return &b;
            }
            return nullptr;
        };
        // Build draw-local offsets before cache lookup; never modify a wrapper
        // that may already have been recorded by an earlier draw.
        std::array<DynSlot, VkResourceSetResource::MAX_DYNAMIC_OFFSETS> dyn_slots{};
        uint32_t dyn_count = 0;
        for (const auto& lb : layout_bindings) {
            if (lb.descriptorType != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) continue;
            for (uint32_t element = 0; element < std::max(lb.descriptorCount, 1u); ++element) {
                if (dyn_count == dyn_slots.size()) {
                    tc_log_error("VulkanRenderDevice: dynamic descriptor count exceeds supported limit=%u",
                                 VkResourceSetResource::MAX_DYNAMIC_OFFSETS);
                    return {};
                }
                const auto* provided = find_resolved_binding(lb.binding, element);
                const uint64_t offset = provided && ring_ubo_handle_ && provided->buffer == ring_ubo_handle_
                                            ? provided->offset : 0u;
                if (offset > UINT32_MAX) {
                    tc_log_error("VulkanRenderDevice: dynamic UBO offset exceeds uint32 range");
                    return {};
                }
                dyn_slots[dyn_count++] = {lb.binding, element, static_cast<uint32_t>(offset)};
            }
        }
        std::sort(dyn_slots.begin(), dyn_slots.begin() + dyn_count, [](const DynSlot& a, const DynSlot& b) {
            return a.binding != b.binding ? a.binding < b.binding : a.array_element < b.array_element;
        });
        res.dynamic_offset_count = dyn_count;
        for (uint32_t i = 0; i < dyn_count; ++i) res.dynamic_offsets[i] = dyn_slots[i].offset;

        const uint64_t key = hash_resolved_resource_bindings(resource_layout_token, resolved_bindings, cache_domain,
                                                            ring_ubo_handle_);
        auto& cache = descriptor_cache_[current_pool_idx_];
        auto& ring_cache = ring_descriptor_cache_[current_pool_idx_];
        if (has_ring) {
            if (auto it = ring_cache.find(key); it != ring_cache.end()) {
                for (const auto& entry : it->second) {
                    if (entry.layout_token == resource_layout_token && entry.domain == cache_domain &&
                        same_descriptor_bindings(entry.bindings, resolved_bindings, ring_ubo_handle_)) {
                        res.descriptor_set = entry.descriptor_set;
                        res.descriptor_cache_owned = false;
                        vulkan_stats_increment(g_ring_descriptor_cache_hit_count);
                        return {resource_sets_.add(std::move(res))};
                    }
                }
            }
        }
        if (!has_ring) {
            if (auto it = cache.find(key); it != cache.end()) {
                return it->second;
            }
        }

        vulkan_stats_increment(g_resource_set_count);

        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;

        auto& pools = descriptor_pools_[current_pool_idx_];
        auto& pool_head = descriptor_pool_heads_[current_pool_idx_];
        for (;;) {
            const bool fresh_pool = pool_head == pools.size();
            if (fresh_pool)
                pools.push_back(create_descriptor_pool(layout_bindings));
            ai.descriptorPool = pools[pool_head];
            const VkResult alloc_result = vkAllocateDescriptorSets(device_, &ai, &res.descriptor_set);
            if (alloc_result == VK_SUCCESS)
                break;
            if (!fresh_pool && (alloc_result == VK_ERROR_OUT_OF_POOL_MEMORY ||
                                alloc_result == VK_ERROR_FRAGMENTED_POOL)) {
                ++pool_head;
                continue;
            }
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice: vkAllocateDescriptorSets failed result=%d slot=%u page=%zu cache_size=%zu bindings=%zu",
                   static_cast<int>(alloc_result),
                   current_pool_idx_,
                   pool_head,
                   cache.size(),
                   resolved_bindings.size());
            throw std::runtime_error("Failed to allocate descriptor set");
        }

        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> buf_infos;
        std::vector<VkDescriptorImageInfo> img_infos;
        size_t layout_descriptor_count = 0;
        for (const VkDescriptorSetLayoutBinding& lb : layout_bindings) {
            layout_descriptor_count += std::max(lb.descriptorCount, 1u);
        }
        buf_infos.reserve(layout_descriptor_count);
        img_infos.reserve(layout_descriptor_count);

        for (const VkDescriptorSetLayoutBinding& lb : layout_bindings) {
            const uint32_t descriptor_count = std::max(lb.descriptorCount, 1u);
            const bool depth_comparison = std::ranges::find(descriptor_layout.depth_comparison_bindings, lb.binding) !=
                                          descriptor_layout.depth_comparison_bindings.end();
            for (uint32_t element = 0; element < descriptor_count; ++element) {
                const VulkanResolvedResourceBinding* provided = find_resolved_binding(lb.binding, element);

                VkWriteDescriptorSet w{};
                w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet = res.descriptor_set;
                w.dstBinding = lb.binding;
                w.dstArrayElement = element;
                w.descriptorCount = 1;
                w.descriptorType = lb.descriptorType;

                switch (lb.descriptorType) {
                case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
                case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: {
                    BufferHandle buffer = ring_ubo_handle_;
                    uint64_t offset = 0;
                    uint64_t range = 16;
                    if (provided && provided->kind == BoundResourceKind::UniformBuffer) {
                        buffer = provided->buffer;
                        offset = provided->offset;
                        range = provided->range;
                    }
                    auto* buf = get_buffer(buffer);
                    if (!buf)
                        continue;
                    // Explicit bindings were range-checked and normalized
                    // before allocation/cache lookup. The default ring uses 16.
                    const bool dynamic_ubo = lb.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                    const bool is_ring = ring_ubo_handle_ && (buffer == ring_ubo_handle_);
                    buf_infos.push_back({buf->buffer, dynamic_ubo && is_ring ? 0u : offset, range});
                    w.pBufferInfo = &buf_infos.back();
                    break;
                }
                case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: {
                    if (!provided || provided->kind != BoundResourceKind::StorageBuffer) {
                        continue;
                    }
                    auto* buf = get_buffer(provided->buffer);
                    if (!buf)
                        continue;
                    buf_infos.push_back(
                        {buf->buffer, provided->offset, provided->range ? provided->range : VK_WHOLE_SIZE});
                    w.pBufferInfo = &buf_infos.back();
                    break;
                }
                case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
                case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: {
                    TextureHandle texture{};
                    SamplerHandle sampler{};
                    if (provided && provided->kind == BoundResourceKind::SampledTexture) {
                        texture = provided->texture;
                        sampler = provided->sampler;
                    }
                    if (!texture)
                        texture = ensure_default_sampled_texture(depth_comparison);
                    auto* tex = get_texture(texture);
                    if (!tex)
                        return {};
                    VkSampler samp_vk = VK_NULL_HANDLE;
                    if (sampler) {
                        auto* samp = get_sampler(sampler);
                        if (samp)
                            samp_vk = samp->sampler;
                    }
                    if (!samp_vk && lb.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
                        samp_vk = ensure_default_sampler(depth_comparison);
                        if (!samp_vk)
                            return {};
                    }
                    img_infos.push_back({samp_vk, tex->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                    w.pImageInfo = &img_infos.back();
                    break;
                }
                case VK_DESCRIPTOR_TYPE_SAMPLER: {
                    VkSampler samp_vk = ensure_default_sampler();
                    if (provided && provided->kind == BoundResourceKind::Sampler) {
                        auto* samp = get_sampler(provided->sampler);
                        if (samp)
                            samp_vk = samp->sampler;
                    }
                    img_infos.push_back({samp_vk, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
                    w.pImageInfo = &img_infos.back();
                    break;
                }
                default:
                    continue;
                }
                writes.push_back(w);
            }
        }

        if (!writes.empty()) {
            vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
            vulkan_stats_increment(g_descriptor_update_count);
        }
        if (has_ring) {
            VkRingDescriptorCacheEntry entry;
            entry.layout_token = resource_layout_token;
            entry.domain = cache_domain;
            entry.bindings.assign(resolved_bindings.begin(), resolved_bindings.end());
            for (auto& binding : entry.bindings) binding.offset = descriptor_base_offset(binding, ring_ubo_handle_);
            entry.descriptor_set = res.descriptor_set;
            ring_cache[key].push_back(std::move(entry));
        }

        const bool cache_owned = !has_ring;
        res.descriptor_cache_owned = cache_owned;
        ResourceSetHandle handle{resource_sets_.add(std::move(res))};
        if (cache_owned)
            cache[key] = handle;
        return handle;
    }

    ResourceSetHandle VulkanRenderDevice::create_bound_resource_set(const BoundResourceSetDesc& desc) {
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        if (desc.resource_layout_token != 0) {
            layout = reinterpret_cast<VkDescriptorSetLayout>(desc.resource_layout_token);
        }
        if (!layout) {
            tc_log(TC_LOG_ERROR, "VulkanRenderDevice: create_bound_resource_set called without resource_layout_token");
            return {};
        }

        const auto layout_it = descriptor_layouts_.find(layout);
        if (layout_it == descriptor_layouts_.end()) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice: create_bound_resource_set called with unknown resource_layout_token=%p",
                   static_cast<void*>(layout));
            return {};
        }
        const auto& layout_bindings = layout_it->second.bindings;

        std::vector<VulkanResolvedResourceBinding> resolved_bindings;
        resolved_bindings.reserve(bound_resource_binding_count(desc));

        bool bound_ok = true;
        for_each_bound_resource_binding(desc, [&](const BoundResourceBinding& b) {
            if (!bound_ok) {
                return;
            }
            const BackendBoundResourceSlot& slot = b.slot;
            if (slot.placement.kind != BackendPlacementKind::VulkanDescriptor) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice: resource '%s' has non-Vulkan placement kind=%u",
                       bound_resource_debug_name(b),
                       static_cast<unsigned>(slot.placement.kind));
                bound_ok = false;
                return;
            }
            if (slot.placement.vulkan.set != 0) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice: resource '%s' uses unsupported descriptor set=%u",
                       bound_resource_debug_name(b),
                       slot.placement.vulkan.set);
                bound_ok = false;
                return;
            }
            const uint32_t binding = slot.placement.vulkan.binding;
            const VkDescriptorSetLayoutBinding* lb = find_layout_binding(layout_bindings, binding);
            if (!lb) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice: resource '%s' references missing layout binding=%u",
                       bound_resource_debug_name(b),
                       binding);
                bound_ok = false;
                return;
            }
            if (b.value.array_element >= lb->descriptorCount) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice: resource '%s' array element=%u exceeds descriptor count=%u at binding=%u",
                       bound_resource_debug_name(b),
                       b.value.array_element,
                       lb->descriptorCount,
                       binding);
                bound_ok = false;
                return;
            }
            const VkDescriptorType expected =
                expected_descriptor_type_from_layout(slot.placement.vulkan.descriptor_kind, lb->descriptorType);
            if (expected == VK_DESCRIPTOR_TYPE_MAX_ENUM) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice: resource '%s' descriptor kind=%u does not match layout descriptor type=%u "
                       "at binding=%u",
                       bound_resource_debug_name(b),
                       static_cast<unsigned>(slot.placement.vulkan.descriptor_kind),
                       static_cast<unsigned>(lb->descriptorType),
                       binding);
                bound_ok = false;
                return;
            }
            if (!bound_value_kind_matches_descriptor_kind(b.value.kind, slot.placement.vulkan.descriptor_kind)) {
                tc_log(
                    TC_LOG_ERROR,
                    "VulkanRenderDevice: resource '%s' value kind=%u does not match descriptor kind=%u at binding=%u",
                    bound_resource_debug_name(b),
                    static_cast<unsigned>(b.value.kind),
                    static_cast<unsigned>(slot.placement.vulkan.descriptor_kind),
                    binding);
                bound_ok = false;
                return;
            }

            if (b.value.kind == BoundResourceKind::SampledTexture && b.value.texture) {
                const auto* texture = get_texture(b.value.texture);
                if (!texture || texture->pending_destroy ||
                    !has_flag(texture->desc.usage, TextureUsage::Sampled) || !texture->view) {
                    tc_log_error("VulkanRenderDevice: resource '%s' requires a valid sampled texture",
                                 bound_resource_debug_name(b));
                    bound_ok = false;
                    return;
                }
            }
            if ((b.value.kind == BoundResourceKind::SampledTexture || b.value.kind == BoundResourceKind::Sampler) &&
                b.value.sampler) {
                const auto* sampler = get_sampler(b.value.sampler);
                if (!sampler || sampler->pending_destroy) {
                    tc_log_error("VulkanRenderDevice: resource '%s' references an invalid sampler",
                                 bound_resource_debug_name(b));
                    bound_ok = false;
                    return;
                }
            }

            uint64_t range = b.value.range;
            if (b.value.kind == BoundResourceKind::StorageBuffer) {
                const auto* buffer = get_buffer(b.value.buffer);
                if (!buffer || buffer->pending_destroy) {
                    tc_log_error("VulkanRenderDevice: resource '%s' references an invalid storage buffer",
                                 bound_resource_debug_name(b));
                    bound_ok = false;
                    return;
                }
            } else if (b.value.kind == BoundResourceKind::UniformBuffer) {
                const auto* buffer = get_buffer(b.value.buffer);
                if (!buffer || buffer->pending_destroy || !has_flag(buffer->desc.usage, BufferUsage::Uniform) ||
                    b.value.offset >= buffer->desc.size || b.value.offset % ubo_alignment_ != 0) {
                    tc_log_error("VulkanRenderDevice: resource '%s' has invalid UBO handle/base offset=%llu",
                                 bound_resource_debug_name(b), static_cast<unsigned long long>(b.value.offset));
                    bound_ok = false;
                    return;
                }
                const uint64_t remaining = buffer->desc.size - b.value.offset;
                if (range == 0) range = std::min<uint64_t>(remaining, max_ubo_range_);
                if (range > remaining || range > max_ubo_range_) {
                    tc_log_error("VulkanRenderDevice: resource '%s' has invalid UBO range=%llu (remaining=%llu max=%u)",
                                 bound_resource_debug_name(b), static_cast<unsigned long long>(range),
                                 static_cast<unsigned long long>(remaining), max_ubo_range_);
                    bound_ok = false;
                    return;
                }
            }
            VulkanResolvedResourceBinding value;
            value.binding = binding;
            value.array_element = b.value.array_element;
            value.expected_descriptor_type = expected;
            value.kind = b.value.kind;
            value.buffer = b.value.buffer;
            value.texture = b.value.texture;
            value.sampler = b.value.sampler;
            value.offset = b.value.offset;
            value.range = range;
            resolved_bindings.push_back(value);
        });
        if (!bound_ok) {
            return {};
        }
        sort_resolved_bindings(resolved_bindings);

        return create_resolved_resource_set(
            layout, layout_it->second, desc.resource_layout_token, resolved_bindings, {}, 0x626f756e64000001ull);
    }

} // namespace tgfx

#endif // TGFX2_HAS_VULKAN
