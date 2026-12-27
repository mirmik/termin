#include "tcbase/profiler_scope.hpp"
#include "termin/render/material_pipeline.hpp"

#include "tcbase/tc_log.hpp"
#include "termin/render/material_pipeline_shader_assembler.hpp"
#include "termin/render/material_ubo_apply.hpp"
#include "termin/render/shader_contract.hpp"
#include "termin/render/shader_resource_apply.hpp"
#include "termin/render/tgfx2_bridge.hpp"
#include "tgfx2/render_context.hpp"
#include "tgfx2/tc_shader_bridge.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>

namespace termin {
    namespace {

        bool should_log_material_shader_override_error(const MaterialShaderOverrideRequest& request,
                                                       const char* reason) {
            static std::unordered_set<std::string> logged_keys;
            std::string key = request.debug_context ? request.debug_context : "MaterialShaderOverride";
            key += '|';
            key += request.original_shader.uuid();
            key += '|';
            key += std::to_string(static_cast<unsigned>(request.vertex_transform_kind));
            key += '|';
            if (request.pass_contract.has_value()) {
                key += request.pass_contract->debug_name;
            }
            key += '|';
            key += std::to_string(static_cast<unsigned>(request.shader_variant_op));
            key += '|';
            key += reason ? reason : "";
            return logged_keys.insert(key).second;
        }

        const char* material_shader_override_context(const MaterialShaderOverrideRequest& request) {
            return request.debug_context ? request.debug_context : "MaterialShaderOverride";
        }

        uint64_t fnv1a_append(const char* text, uint64_t hash) {
            if (!text) {
                return hash;
            }
            const size_t length = std::strlen(text);
            for (size_t index = 0; index < length; ++index) {
                const unsigned char byte = static_cast<unsigned char>(text[index]);
                hash ^= static_cast<uint64_t>(byte);
                hash *= 0x100000001b3ULL;
            }
            return hash;
        }

        uint64_t fnv1a_append_u32(uint32_t value, uint64_t hash) {
            char buffer[16];
            std::snprintf(buffer, sizeof(buffer), "%u", value);
            return fnv1a_append(buffer, hash);
        }

        void append_semantics_to_hash(const std::vector<MaterialPipelineSemantic>& semantics, uint64_t& hash) {
            for (const MaterialPipelineSemantic& semantic : semantics) {
                hash = fnv1a_append(semantic.name.c_str(), hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(static_cast<uint32_t>(semantic.type), hash);
                hash = fnv1a_append(";", hash);
            }
        }

        void append_resources_to_hash(const std::vector<MaterialPipelineResourceDecl>& resources, uint64_t& hash) {
            for (const MaterialPipelineResourceDecl& resource : resources) {
                hash = fnv1a_append(resource.requirement.name.c_str(), hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(resource.requirement.kind, hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(resource.requirement.scope, hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(resource.requirement.stage_mask, hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(resource.requirement.size, hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(static_cast<uint32_t>(resource.owner), hash);
                hash = fnv1a_append(";", hash);
            }
        }

        void append_vertex_transform_to_hash(const VertexTransformContract& vertex_transform, uint64_t& hash) {
            hash = fnv1a_append_u32(static_cast<uint32_t>(vertex_transform.kind), hash);
            hash = fnv1a_append(":", hash);
            hash = fnv1a_append(vertex_transform.debug_name.c_str(), hash);
            hash = fnv1a_append(":", hash);
            hash = fnv1a_append(vertex_transform.vertex_entry.c_str(), hash);
            hash = fnv1a_append(":inputs:", hash);
            append_semantics_to_hash(vertex_transform.vertex_inputs.mesh_attributes, hash);
            hash = fnv1a_append(":produces:", hash);
            append_semantics_to_hash(vertex_transform.produced_fragment_input.semantics, hash);
            hash = fnv1a_append(":resources:", hash);
            append_resources_to_hash(vertex_transform.resources, hash);
            hash = fnv1a_append(":instances:", hash);
            for (const InstanceStreamDecl& stream : vertex_transform.instance_streams) {
                hash = fnv1a_append(stream.name.c_str(), hash);
                hash = fnv1a_append(":", hash);
                hash = fnv1a_append_u32(stream.stride, hash);
                hash = fnv1a_append(";", hash);
            }
            hash = fnv1a_append(":source_module:", hash);
            hash = fnv1a_append(vertex_transform.source_module.module_name.c_str(), hash);
            hash = fnv1a_append(":source_identity:", hash);
            hash = fnv1a_append(vertex_transform.source_module.source_identity.c_str(), hash);
            hash = fnv1a_append(":entry_input:", hash);
            hash = fnv1a_append(vertex_transform.entry_input_declaration.c_str(), hash);
            hash = fnv1a_append(":adapter_input:", hash);
            hash = fnv1a_append(vertex_transform.adapter_input_expression.c_str(), hash);
            hash = fnv1a_append(":world_semantics:", hash);
            append_semantics_to_hash(vertex_transform.produced_world_semantics.semantics, hash);
        }

        void append_vertex_output_adapter_to_hash(const std::optional<VertexOutputAdapter>& adapter, uint64_t& hash) {
            if (!adapter.has_value()) {
                hash = fnv1a_append("none", hash);
                return;
            }
            hash = fnv1a_append(adapter->debug_name.c_str(), hash);
            hash = fnv1a_append(":module:", hash);
            hash = fnv1a_append(adapter->source_module.module_name.c_str(), hash);
            hash = fnv1a_append(":identity:", hash);
            hash = fnv1a_append(adapter->source_module.source_identity.c_str(), hash);
            hash = fnv1a_append(":output_type:", hash);
            hash = fnv1a_append(adapter->output_type_name.c_str(), hash);
            hash = fnv1a_append(":output_function:", hash);
            hash = fnv1a_append(adapter->output_function.c_str(), hash);
            hash = fnv1a_append(":entry_extra:", hash);
            hash = fnv1a_append(adapter->entry_extra_parameters.c_str(), hash);
            hash = fnv1a_append(":output_extra:", hash);
            hash = fnv1a_append(adapter->output_extra_arguments.c_str(), hash);
            hash = fnv1a_append(":consumes:", hash);
            append_semantics_to_hash(adapter->consumed_world_semantics.semantics, hash);
            hash = fnv1a_append(":produces:", hash);
            append_semantics_to_hash(adapter->produced_output_semantics.semantics, hash);
            hash = fnv1a_append(":resources:", hash);
            append_resources_to_hash(adapter->resources, hash);
        }

        void append_surface_composition_to_hash(TcShader original_shader,
                                                const MaterialPipelinePassContract& pass_contract,
                                                uint64_t& hash) {
            MaterialFragmentComposition fragment_composition = pass_contract.fragment_composition;
            if (fragment_composition == MaterialFragmentComposition::SurfaceConsumerOrFinalColor) {
                fragment_composition = original_shader.has_surface_producer()
                                           ? MaterialFragmentComposition::SurfaceConsumer
                                           : MaterialFragmentComposition::FinalColor;
            }
            hash = fnv1a_append_u32(static_cast<uint32_t>(fragment_composition), hash);
            if (fragment_composition != MaterialFragmentComposition::SurfaceConsumer) {
                return;
            }

            const auto read = original_shader.read();
            const tc_shader* shader = read.get();
            tc_shader_surface_producer_view producer{};
            if (tc_shader_get_surface_producer_view(shader, &producer)) {
                hash = fnv1a_append(":producer_contract:", hash);
                hash = fnv1a_append(producer.contract_id, hash);
                hash = fnv1a_append_u32(producer.contract_version, hash);
                hash = fnv1a_append(":producer_type:", hash);
                hash = fnv1a_append(producer.surface_type_name, hash);
                hash = fnv1a_append(":producer_entry:", hash);
                hash = fnv1a_append(producer.evaluator_entry, hash);
                hash = fnv1a_append(":producer_identity:", hash);
                hash = fnv1a_append(producer.source_identity, hash);
                if (material_pipeline_deforms_world(shader)) {
                    hash = fnv1a_append(":world_deformation:v1:", hash);
                    hash = fnv1a_append(shader->source_hash, hash);
                }
                hash = fnv1a_append(":producer_inputs:", hash);
                for (uint32_t i = 0; i < producer.fragment_input_count; ++i) {
                    hash = fnv1a_append(producer.fragment_inputs[i].semantic, hash);
                    hash = fnv1a_append_u32(producer.fragment_inputs[i].type, hash);
                }
            } else {
                hash = fnv1a_append(":missing_producer:", hash);
            }

            if (!pass_contract.surface_consumer.has_value()) {
                hash = fnv1a_append(":missing_consumer:", hash);
                return;
            }
            const MaterialSurfaceConsumerContract& consumer = *pass_contract.surface_consumer;
            hash = fnv1a_append(":consumer_contract:", hash);
            hash = fnv1a_append(consumer.accepted_surface.id.c_str(), hash);
            hash = fnv1a_append_u32(consumer.accepted_surface.version, hash);
            hash = fnv1a_append(":consumer_entry:", hash);
            hash = fnv1a_append(consumer.fragment_entry.c_str(), hash);
            hash = fnv1a_append(":consumer_identity:", hash);
            hash = fnv1a_append(consumer.source_identity.c_str(), hash);
            hash = fnv1a_append(":consumer_inputs:", hash);
            append_semantics_to_hash(consumer.required_fragment_input.semantics, hash);
            hash = fnv1a_append(":consumer_resources:", hash);
            append_resources_to_hash(consumer.resources, hash);

            const tc_surface_contract_desc* surface = tc_surface_contract_registry_find({
                consumer.accepted_surface.id.c_str(),
                consumer.accepted_surface.version,
            });
            hash = fnv1a_append(":interface_identity:", hash);
            hash = fnv1a_append(surface ? surface->source_identity : "<unregistered>", hash);
        }

        bool material_shader_override_supported(VertexTransformKind kind) {
            switch (kind) {
            case VertexTransformKind::StaticMesh:
            case VertexTransformKind::SkinnedMesh:
            case VertexTransformKind::Foliage:
            case VertexTransformKind::FoliageShadow:
                return true;
            }
            return false;
        }

        tc_shader_variant_op default_shader_variant_op_for_transform(VertexTransformKind kind) {
            switch (kind) {
            case VertexTransformKind::SkinnedMesh:
                return TC_SHADER_VARIANT_SKINNING;
            case VertexTransformKind::Foliage:
                return TC_SHADER_VARIANT_FOLIAGE;
            case VertexTransformKind::FoliageShadow:
                return TC_SHADER_VARIANT_FOLIAGE_SHADOW;
            case VertexTransformKind::StaticMesh:
                return TC_SHADER_VARIANT_NONE;
            }
            return TC_SHADER_VARIANT_NONE;
        }

        const char* shader_override_suffix(VertexTransformKind kind) {
            switch (kind) {
            case VertexTransformKind::SkinnedMesh:
                return "_Skinned";
            case VertexTransformKind::Foliage:
                return "_Foliage";
            case VertexTransformKind::FoliageShadow:
                return "_FoliageShadow";
            case VertexTransformKind::StaticMesh:
                return "_MaterialPipeline";
            default:
                return "_MaterialPipeline";
            }
        }

        std::string shader_override_name_for_request(TcShader original_shader,
                                                     const MaterialShaderOverrideRequest& request,
                                                     const VertexTransformContract& vertex_transform,
                                                     const MaterialPipelinePassContract& pass) {
            std::string name = original_shader.name();
            if (name.empty()) {
                name = original_shader.uuid();
            }
            name += shader_override_suffix(request.vertex_transform_kind);
            if (!vertex_transform.debug_name.empty()) {
                name += "_";
                name += vertex_transform.debug_name;
            }
            if (!pass.debug_name.empty()) {
                name += "_";
                name += pass.debug_name;
            }
            return name;
        }

        void log_material_pipeline_assembly_diagnostics(const MaterialShaderOverrideRequest& request,
                                                        const MaterialPipelineShaderAssemblyResult& assembly) {
            const char* context = material_shader_override_context(request);
            for (const MaterialPipelineDiagnostic& diagnostic : assembly.diagnostics) {
                tc::Log::error("[%s] shader contract assembly failed: %s: %s",
                               context,
                               material_pipeline_diagnostic_code_name(diagnostic.code),
                               diagnostic.message.c_str());
            }
        }

        bool contract_has_vertex_input(const tc_shader_contract_view& contract, const char* semantic) {
            if (!semantic || semantic[0] == '\0') {
                return false;
            }
            for (uint32_t i = 0; i < contract.vertex_input_count; ++i) {
                if (std::strncmp(contract.vertex_inputs[i].semantic, semantic, TC_SHADER_RESOURCE_NAME_MAX) == 0) {
                    return true;
                }
            }
            return false;
        }

        bool shader_requires_material_pipeline_contract(const tc_shader* shader) {
            if (!shader || !shader->is_variant) {
                return false;
            }
            return shader->variant_op == TC_SHADER_VARIANT_NONE || shader->variant_op == TC_SHADER_VARIANT_SKINNING ||
                   shader->variant_op == TC_SHADER_VARIANT_FOLIAGE ||
                   shader->variant_op == TC_SHADER_VARIANT_FOLIAGE_SHADOW;
        }

        bool surface_uses_only_world_geometry(const TcShader& shader, const MaterialSurfaceConsumerContract& consumer) {
            const auto version = shader.read();
            tc_shader_surface_producer_view surface{};
            if (!version || material_pipeline_deforms_world(version.get()) ||
                !tc_shader_get_surface_producer_view(version.get(), &surface) || !surface.fragment_input_count)
                return false;
            auto geometry = [](const char* name) {
                return std::strcmp(name, "world_pos") == 0 || std::strcmp(name, "normal_world") == 0;
            };
            for (uint32_t i = 0; i < surface.resource_count; ++i)
                if (surface.resources[i].kind == TC_SHADER_RESOURCE_TEXTURE)
                    return false;
            for (uint32_t i = 0; i < surface.fragment_input_count; ++i)
                if (!geometry(surface.fragment_inputs[i].semantic))
                    return false;
            for (const auto& input : consumer.required_fragment_input.semantics)
                if (!geometry(input.name.c_str()) && input.name != "lightmap_uv" && input.name != "color")
                    return false;
            return true;
        }

        const std::optional<VertexTransformContract>&
        vertex_transform_for_request(const MaterialPipelinePassContract& pass_contract, VertexTransformKind kind) {
            switch (kind) {
            case VertexTransformKind::SkinnedMesh:
                return pass_contract.skinned_vertex_transform;
            case VertexTransformKind::Foliage:
            case VertexTransformKind::FoliageShadow:
                return pass_contract.foliage_vertex_transform;
            case VertexTransformKind::StaticMesh:
                return pass_contract.static_vertex_transform;
            }
            return pass_contract.static_vertex_transform;
        }

    } // namespace

    std::string material_pipeline_shader_intent_fingerprint(TcShader original_shader,
                                                            tc_shader_variant_op variant_op,
                                                            const VertexTransformContract& vertex_transform,
                                                            const MaterialPipelinePassContract& pass_contract) {
        original_shader = original_shader.pinned();
        uint64_t hash = 0xcbf29ce484222325ULL;
        hash = fnv1a_append(original_shader.uuid(), hash);
        hash = fnv1a_append("::material_override::", hash);
        hash = fnv1a_append_u32(static_cast<uint32_t>(variant_op), hash);
        hash = fnv1a_append("::vertex::", hash);
        append_vertex_transform_to_hash(vertex_transform, hash);
        hash = fnv1a_append("::pass::", hash);
        hash = fnv1a_append(pass_contract.debug_name.c_str(), hash);
        hash = fnv1a_append(":fragment_composition:", hash);
        append_surface_composition_to_hash(original_shader, pass_contract, hash);
        hash = fnv1a_append(":fragment_source:", hash);
        hash = fnv1a_append(pass_contract.fragment_source_override.c_str(), hash);
        hash = fnv1a_append(":fragment_entry:", hash);
        hash = fnv1a_append(pass_contract.fragment_entry_override.c_str(), hash);
        hash = fnv1a_append(":required_inputs:", hash);
        append_semantics_to_hash(pass_contract.required_material_fragment_input.semantics, hash);
        hash = fnv1a_append(":resources:", hash);
        append_resources_to_hash(pass_contract.resources, hash);
        hash = fnv1a_append(":vertex_output_adapter:", hash);
        append_vertex_output_adapter_to_hash(pass_contract.vertex_output_adapter, hash);

        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "shv_%016llx", static_cast<unsigned long long>(hash));
        return buffer;
    }

    bool material_shader_preserves_authored_vertex_stage(const TcShader& shader,
                                                         const MaterialPipelinePassContract& pass) {
        const auto version = shader.read();
        return pass.allows_authored_vertex_stage && version && tc_shader_is_executable(version.get()) &&
               pass.fragment_source_override.empty() && version->vertex_source && version->vertex_source[0] != '\0' &&
               (pass.fragment_composition == MaterialFragmentComposition::FinalColor ||
                (pass.fragment_composition == MaterialFragmentComposition::SurfaceConsumerOrFinalColor &&
                 !tc_shader_has_surface_producer(version.get())));
    }

    TcShader assemble_material_shader_override(const MaterialShaderOverrideRequest& request) {
        const tc::ProfilerScope profile_scope("Shader variant plan");
        const char* context = material_shader_override_context(request);
        TcShader original_shader = request.original_shader.pinned();
        if (!original_shader.is_valid()) {
            return TcShader();
        }
        const tc_shader_variant_op shader_variant_op =
            request.shader_variant_op != TC_SHADER_VARIANT_NONE
                ? request.shader_variant_op
                : default_shader_variant_op_for_transform(request.vertex_transform_kind);
        if (shader_variant_op != TC_SHADER_VARIANT_NONE && original_shader.variant_op() == shader_variant_op) {
            return original_shader;
        }

        if (!material_shader_override_supported(request.vertex_transform_kind)) {
            if (should_log_material_shader_override_error(request, "unsupported_transform_kind")) {
                tc::Log::error("[%s] cannot create material shader override for '%s': unsupported transform kind %u",
                               context,
                               original_shader.name(),
                               static_cast<unsigned>(request.vertex_transform_kind));
            }
            return TcShader();
        }

        if (!request.pass_contract.has_value()) {
            if (should_log_material_shader_override_error(request, "missing_pass_contract")) {
                tc::Log::error("[%s] cannot create material shader override for '%s': pass contract is required",
                               context,
                               original_shader.name());
            }
            return TcShader();
        }

        MaterialPipelinePassContract pass_contract = *request.pass_contract;
        if (pass_contract.fragment_composition == MaterialFragmentComposition::SurfaceConsumerOrFinalColor) {
            pass_contract.fragment_composition = original_shader.has_surface_producer()
                                                     ? MaterialFragmentComposition::SurfaceConsumer
                                                     : MaterialFragmentComposition::FinalColor;
        }

        // A static authored vertex stage already is the transform contract for
        // the material. Reassembling it through the pass's generic Material
        // provider discards that authored mesh interface and can introduce inputs
        // the shader never requested (notably tangent for position-only debug
        // materials). Deformation transforms and pass-owned fragment overrides
        // still require assembly, as do fragment-only material shaders.
        const bool authored_static_material_shader =
            request.vertex_transform_kind == VertexTransformKind::StaticMesh &&
            !request.vertex_transform_contract.has_value() && shader_variant_op == TC_SHADER_VARIANT_NONE &&
            material_shader_preserves_authored_vertex_stage(original_shader, pass_contract);
        if (authored_static_material_shader) {
            return original_shader;
        }

        std::optional<VertexTransformContract> vertex_transform_contract_opt =
            request.vertex_transform_contract.has_value()
                ? request.vertex_transform_contract
                : vertex_transform_for_request(pass_contract, request.vertex_transform_kind);
        if (!vertex_transform_contract_opt.has_value()) {
            if (should_log_material_shader_override_error(request, "missing_vertex_transform_contract")) {
                tc::Log::error("[%s] cannot create material shader override for '%s': pass '%s' has no %s vertex "
                               "transform contract",
                               context,
                               original_shader.name(),
                               pass_contract.debug_name.c_str(),
                               vertex_transform_kind_name(request.vertex_transform_kind));
            }
            return TcShader();
        }
        VertexTransformContract vertex_transform_contract = std::move(*vertex_transform_contract_opt);
        if (!vertex_transform_contract.untextured_input_expression.empty() &&
            pass_contract.fragment_composition == MaterialFragmentComposition::SurfaceConsumer &&
            pass_contract.surface_consumer &&
            surface_uses_only_world_geometry(original_shader, *pass_contract.surface_consumer)) {
            material_pipeline_use_untextured_inputs(vertex_transform_contract);
        }
        if (request.vertex_color &&
            (request.vertex_transform_kind == VertexTransformKind::StaticMesh ||
             request.vertex_transform_kind == VertexTransformKind::SkinnedMesh) &&
            pass_contract.fragment_composition == MaterialFragmentComposition::SurfaceConsumer &&
            pass_contract.surface_consumer && pass_contract.surface_consumer->supports_vertex_color &&
            pass_contract.vertex_output_adapter) {
            material_pipeline_add_vertex_color(vertex_transform_contract, *pass_contract.vertex_output_adapter);
            auto& consumer = *pass_contract.surface_consumer;
            consumer.required_fragment_input.semantics.push_back({"color", MaterialPipelineValueType::Float4});
            consumer.consumer_source.insert(0, "#define TERMIN_VERTEX_COLOR 1\n");
            consumer.source_identity += ":color-v1";
        }

        const std::string variant_uuid = material_pipeline_shader_intent_fingerprint(
            original_shader, shader_variant_op, vertex_transform_contract, pass_contract);

        // Material overrides are canonical shader assets, not frame-local task
        // scratch.  Render-task planning asks for the same derived shader on every
        // frame; allowing the last task owner to release it would destroy its
        // device shaders and give the next frame fresh backend handles.  Those
        // handles are part of PipelineCache identity, so the otherwise bounded
        // cache would grow by one pipeline per variant per frame.
        //
        // The intent fingerprint includes the complete pass/transform contract.
        // The registry therefore provides the natural lookup boundary.  Source
        // shader edits are handled by the existing variant staleness metadata and
        // rebuild the canonical entry in place below.
        const tc_shader_handle cached_handle = tc_shader_find(variant_uuid.c_str());
        if (!tc_shader_handle_is_invalid(cached_handle)) {
            const auto cached = TcShaderRead::read(cached_handle);
            const bool matches_request =
                cached && cached->is_variant && cached->variant_op == static_cast<uint8_t>(shader_variant_op) &&
                tc_shader_handle_eq(cached->original_handle, original_shader.handle) && tc_shader_has_contract(cached.get());
            if (matches_request && cached->original_version == original_shader.version()) {
                return TcShader::snapshot(cached.get());
            }
            if (cached && cached->fragment_source &&
                (!cached->is_variant || cached->variant_op != static_cast<uint8_t>(shader_variant_op))) {
                tc::Log::error("[%s] material shader override fingerprint collision for '%s' (%s)",
                               context,
                               original_shader.name(),
                               variant_uuid.c_str());
                return TcShader();
            }
        }

        MaterialPipelineShaderAssemblyRequest assembly_request{};
        assembly_request.material = material_pipeline_material_contract_from_shader(
            original_shader, pass_contract.required_material_fragment_input);
        assembly_request.vertex_transform = vertex_transform_contract;
        assembly_request.pass = pass_contract;
        assembly_request.shader_name =
            shader_override_name_for_request(original_shader, request, vertex_transform_contract, pass_contract);
        assembly_request.shader_uuid = variant_uuid;
        assembly_request.variant_op = shader_variant_op;
        assembly_request.language = original_shader.language();
        assembly_request.artifact_policy = original_shader.artifact_policy();

        MaterialPipelineShaderAssemblyResult assembly = material_pipeline_assemble_shader(assembly_request);
        if (!assembly.ok()) {
            if (should_log_material_shader_override_error(request, "shader_contract_assembler_failed")) {
                log_material_pipeline_assembly_diagnostics(request, assembly);
            }
            return TcShader();
        }

        return assembly.shader;
    }

    MaterialShaderVariantBatch::MaterialShaderVariantBatch(const MaterialPipelinePassContract& contract)
        : contract_(contract) {}

    TcShader MaterialShaderVariantBatch::resolve(TcShader original,
                                                 VertexTransformKind kind,
                                                 const char* debug_context,
                                                 bool vertex_color) {
        original = original.pinned();
        const uint32_t source_version = original.version();
        for (const Entry& entry : entries_) {
            if (tc_shader_handle_eq(entry.original, original.handle) && entry.source_version == source_version &&
                entry.kind == kind && entry.vertex_color == vertex_color) {
                return entry.shader;
            }
        }
        MaterialShaderOverrideRequest request{};
        request.original_shader = original;
        request.vertex_transform_kind = kind;
        request.pass_contract = contract_;
        request.debug_context = debug_context;
        request.vertex_color = vertex_color;
        TcShader shader = assemble_material_shader_override(request);
        if (shader.is_valid()) {
            entries_.push_back({original.handle, source_version, kind, vertex_color, shader});
        }
        return shader;
    }

    MaterialMeshVertexInput material_mesh_vertex_input_for_shader(const tc_shader* shader,
                                                                  MaterialMeshVertexInput static_input) {
        if (!shader) {
            return static_input;
        }

        tc_shader_contract_view contract{};
        if (!tc_shader_get_contract_view(shader, &contract)) {
            return static_input;
        }

        const bool has_position = contract_has_vertex_input(contract, "position");
        const bool has_normal = contract_has_vertex_input(contract, "normal");
        const bool has_uv = contract_has_vertex_input(contract, "uv");
        const bool has_tangent = contract_has_vertex_input(contract, "tangent");
        const bool has_joints = contract_has_vertex_input(contract, "joints");
        const bool has_weights = contract_has_vertex_input(contract, "weights");
        bool has_authored_attributes = false;
        for (uint32_t i = 0; i < contract.vertex_input_count; ++i) {
            const char* semantic = contract.vertex_inputs[i].semantic;
            if (std::strcmp(semantic, "position") != 0 && std::strcmp(semantic, "normal") != 0 &&
                std::strcmp(semantic, "uv") != 0 && std::strcmp(semantic, "tangent") != 0 &&
                std::strcmp(semantic, "joints") != 0 && std::strcmp(semantic, "weights") != 0) {
                has_authored_attributes = true;
                break;
            }
        }

        if (!has_position) {
            return static_input;
        }

        if (has_joints && has_weights) {
            if (contract_has_vertex_input(contract, "color")) {
                return MaterialMeshVertexInput::SkinnedColoredMaterial;
            }
            if (has_uv || has_tangent) {
                return MaterialMeshVertexInput::SkinnedFullMaterial;
            }
            if (has_normal) {
                return MaterialMeshVertexInput::SkinnedPositionNormalJointsWeights;
            }
            return MaterialMeshVertexInput::SkinnedPositionJointsWeights;
        }

        // Standard surface assembly always appends lightmap coordinates
        // before colour. Slang compacts locations, regardless of how the
        // source mesh interleaves those attributes. Authored stages retain
        // their own layout, including any extra semantics.
        if (has_normal && has_uv == has_tangent) {
            const bool lightmap = contract_has_vertex_input(contract, "lightmap_uv");
            const bool color = contract_has_vertex_input(contract, "color");
            const uint32_t count = (has_uv ? 4u : 2u) + uint32_t(lightmap) + uint32_t(color);
            if (contract.vertex_input_count == count && (shader->is_variant || (has_uv && lightmap && !color))) {
                if (lightmap && color)
                    return has_uv ? MaterialMeshVertexInput::LightmappedColoredMaterial
                                  : MaterialMeshVertexInput::PositionNormalLightmapColor;
                if (lightmap)
                    return has_uv ? MaterialMeshVertexInput::LightmappedMaterial
                                  : MaterialMeshVertexInput::PositionNormalLightmap;
                if (color)
                    return has_uv ? MaterialMeshVertexInput::ColoredMaterial
                                  : MaterialMeshVertexInput::PositionNormalColor;
            }
        }

        // Picking batches append the original uint ID after the source mesh
        // attributes. A full layout can alias compact shader location 1 to the
        // mesh normal instead. Filter both semantics and let shader reflection
        // supply their actual locations, as with compact skinned views.
        if (contract.vertex_input_count == 2 && contract_has_vertex_input(contract, "pick_id")) {
            return MaterialMeshVertexInput::PositionPickId;
        }
        // Slang assigns compact input locations. A mesh's location 1 is
        // normally the normal, even when the shader's second input is UV.
        if (contract.vertex_input_count == 2 && has_uv && tc_shader_get_language(shader) == TC_SHADER_LANGUAGE_SLANG) {
            return MaterialMeshVertexInput::PositionUv;
        }

        // Compact predefined views are valid only for the standard material
        // semantics they enumerate. Authored inputs such as vertex color must
        // preserve the mesh's complete layout; otherwise the planner accepts the
        // draw and the backend rejects the missing attribute later.
        if (has_authored_attributes) {
            return MaterialMeshVertexInput::FullMaterial;
        }

        if (has_uv || has_tangent) {
            return MaterialMeshVertexInput::FullMaterial;
        }
        if (has_normal) {
            return MaterialMeshVertexInput::PositionNormal;
        }
        return MaterialMeshVertexInput::Position;
    }

    template<class Emit>
    static bool with_material_input(MaterialMeshVertexInput input, Emit emit) {
        switch (input) {
        case MaterialMeshVertexInput::FullMaterial:
            return emit({});
        case MaterialMeshVertexInput::LightmappedMaterial:
            return emit({"position", "normal", "uv", "tangent", "lightmap_uv"}, true);
        case MaterialMeshVertexInput::ColoredMaterial:
            return emit({"position", "normal", "uv", "tangent", "color"}, true);
        case MaterialMeshVertexInput::LightmappedColoredMaterial:
            return emit({"position", "normal", "uv", "tangent", "lightmap_uv", "color"}, true);
        case MaterialMeshVertexInput::PositionNormalColor:
            return emit({"position", "normal", "color"}, true);
        case MaterialMeshVertexInput::PositionNormalLightmap:
            return emit({"position", "normal", "lightmap_uv"}, true);
        case MaterialMeshVertexInput::PositionNormalLightmapColor:
            return emit({"position", "normal", "lightmap_uv", "color"}, true);
        case MaterialMeshVertexInput::Position:
            return emit({"position"});
        case MaterialMeshVertexInput::PositionPickId:
            return emit({"position", "pick_id"}, true);
        case MaterialMeshVertexInput::PositionUv:
            return emit({"position", "uv"}, true);
        case MaterialMeshVertexInput::PositionNormal:
            return emit({"position", "normal"});
        case MaterialMeshVertexInput::SkinnedColoredMaterial:
            return emit({"position", "normal", "uv", "tangent", "joints", "weights", "color"}, true);
        case MaterialMeshVertexInput::SkinnedFullMaterial:
            return emit({"position", "normal", "uv", "tangent", "joints", "weights"}, true);
        case MaterialMeshVertexInput::SkinnedPositionJointsWeights:
            return emit({"position", "joints", "weights"}, true);
        case MaterialMeshVertexInput::SkinnedPositionNormalJointsWeights:
            return emit({"position", "normal", "joints", "weights"}, true);
        }
        return false;
    }

    bool material_mesh_vertex_layout(const tgfx::VertexLayoutDesc& layout, MaterialMeshVertexInput input,
                                     tgfx::VertexLayoutDesc& out) {
        return with_material_input(input, [&](std::initializer_list<std::string_view> semantics, bool reflect = false) {
            if (semantics.size())
                return tgfx::try_filter_vertex_layout_to_semantics(layout, semantics, out, reflect);
            out = layout;
            return true;
        });
    }

    bool draw_material_pipeline_mesh(tgfx::RenderContext2& ctx, const tc_mesh* mesh, MaterialMeshVertexInput input) {
        return with_material_input(input, [&](std::initializer_list<std::string_view> semantics, bool reflect = false) {
            return semantics.size() ? ::termin::draw_tc_mesh(ctx, mesh, semantics, reflect)
                                    : ::termin::draw_tc_mesh(ctx, mesh);
        });
    }

    bool draw_material_pipeline_submesh(tgfx::RenderContext2& ctx,
                                        const tc_mesh* mesh,
                                        size_t submesh_index,
                                        MaterialMeshVertexInput input) {
        return with_material_input(input, [&](std::initializer_list<std::string_view> semantics, bool reflect = false) {
            return semantics.size() ? ::termin::draw_tc_submesh(ctx, mesh, submesh_index, semantics, reflect)
                                    : ::termin::draw_tc_submesh(ctx, mesh, submesh_index);
        });
    }

    bool ensure_material_pipeline_shader(tgfx::RenderContext2& ctx,
                                         tgfx::IRenderDevice& device,
                                         tc_shader_handle shader_handle,
                                         const char* debug_context,
                                         MaterialPipelineShaderBinding& out) {
        const auto shader = TcShaderRead::read(shader_handle);
        if (!shader) {
            out = {};
            tc::Log::error("[MaterialPipeline] %s shader handle is stale (index=%u gen=%u)",
                           debug_context ? debug_context : "material",
                           shader_handle.index,
                           shader_handle.generation);
            return false;
        }
        return ensure_material_pipeline_shader(ctx, device, shader.get(), debug_context, out);
    }

    bool ensure_material_pipeline_shader(tgfx::RenderContext2& ctx,
                                         tgfx::IRenderDevice& device,
                                         const tc_shader* shader,
                                         const char* debug_context,
                                         MaterialPipelineShaderBinding& out) {
        const tc::ProfilerScope profile_scope("Ensure material shader");
        // The input can borrow out.source. Keep it alive through resolution.
        Tgfx2ShaderView view;
        if (!shader || !tc_shader_resolve_tgfx2(shader, &device, &view)) {
            tc::Log::error("[MaterialPipeline] %s tc_shader_resolve_tgfx2 failed for '%s'",
                           debug_context ? debug_context : "material",
                           shader ? (shader->name ? shader->name : shader->uuid) : "<null>");
            out = {};
            return false;
        }
        shader = view.resolved_shader.get();
        const bool requires_contract = shader_requires_material_pipeline_contract(shader);
        if (!validate_shader_contract(
                shader,
                ShaderContractValidationOptions{
                    debug_context ? debug_context : "MaterialPipeline", requires_contract, true})) {
            out = {};
            return false;
        }

        ctx.bind_shader(view.vertex_shader, view.fragment_shader);
        ctx.use_shader_resource_layout(view.resolved_shader);

        out.source = std::move(view.source);
        out.resolved_shader = std::move(view.resolved_shader);
        out.shader = shader;
        out.vertex = view.vertex_shader;
        out.fragment = view.fragment_shader;
        return true;
    }

    bool prepare_material_pipeline_resources(tgfx::RenderContext2& ctx,
                                             tgfx::IRenderDevice& device,
                                             const tc_shader* shader,
                                             const tc_material_phase* phase,
                                             const MaterialPipelineResourceView& resources,
                                             const tc_render_item_textures* captured) {
        const tc::ProfilerScope profile_scope("Prepare material resources");
        if (!shader) {
            return false;
        }

        if (resources.per_frame) {
            bind_engine_frame_uniform_data(ctx, resources.per_frame, resources.per_frame_size, shader);
        }

        if (resources.uniforms) {
            for (uint32_t i = 0; i < resources.uniform_count; ++i) {
                const MaterialPipelineUniformUpload& uniform = resources.uniforms[i];
                if (!uniform.binding || !uniform.data || uniform.size == 0) {
                    continue;
                }
                ctx.bind_uniform_data(uniform.binding, uniform.data, uniform.size);
            }
        }

        if (resources.textures) {
            for (uint32_t i = 0; i < resources.texture_count; ++i) {
                const MaterialPipelineTextureUpload& texture = resources.textures[i];
                if (!texture.binding || !texture.texture) {
                    continue;
                }
                ctx.bind_texture_array_element(
                    texture.binding, texture.array_element, texture.texture, texture.sampler);
            }
        }

        if (resources.shadow_block && resources.shadow_block_size > 0) {
            bind_shadow_block_for_shader(ctx, shader, resources.shadow_block, resources.shadow_block_size);
        }

        if (resources.lighting_ubo) {
            bind_lighting_ubo_for_shader(ctx, shader, resources.lighting_ubo);
        }

        if (phase && !apply_material_phase_ubo(phase, shader, device, ctx, resources.material_texture_sources, captured))
            return false;

        if (resources.shadow_sampler) {
            bind_shadow_maps_for_shader(ctx,
                                        shader,
                                        {resources.shadow_maps, resources.shadow_map_count},
                                        resources.shadow_sampler,
                                        resources.shadow_map_count);
        }

        return true;
    }

    bool prepare_material_pipeline_resources(tgfx::RenderContext2& ctx,
                                             tgfx::IRenderDevice& device,
                                             const tc_shader* shader,
                                             const tc_material_phase* phase,
                                             const MaterialPipelineResourceContext& resources,
                                             const tc_render_item_textures* captured) {
        if (!shader) {
            return false;
        }

        MaterialPipelineResourceView view{};
        view.per_frame = resources.per_frame;
        view.per_frame_size = resources.per_frame_size;
        view.shadow_block = resources.shadow_block;
        view.shadow_block_size = resources.shadow_block_size;
        view.lighting_ubo = resources.lighting_ubo;
        view.shadow_maps = resources.shadow_maps.data();
        const size_t shadow_count = resources.max_shadow_maps == 0
                                        ? resources.shadow_maps.size()
                                        : std::min(resources.shadow_maps.size(), resources.max_shadow_maps);
        view.shadow_map_count = static_cast<uint32_t>(std::min<size_t>(shadow_count, UINT32_MAX));
        view.shadow_sampler = resources.shadow_sampler;

        if (!prepare_material_pipeline_resources(ctx, device, shader, phase, view, captured))
            return false;

        for (const MaterialPipelineUniformData& uniform : resources.uniforms) {
            if (!uniform.name || !uniform.data || uniform.size == 0) {
                continue;
            }
            ctx.bind_uniform_data(uniform.name, uniform.data, uniform.size);
        }

        return true;
    }

} // namespace termin
