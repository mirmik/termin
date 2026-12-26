#pragma once

#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <tgfx/tgfx_mesh_handle.hpp>

namespace tmesh_bindings {
    namespace nb = nanobind;
    using MorphDeltas = std::optional<nb::ndarray<const float, nb::shape<-1, -1, 3>, nb::c_contig, nb::device::cpu>>;
    using MorphWeights = std::optional<nb::ndarray<const float, nb::shape<-1>, nb::c_contig, nb::device::cpu>>;

    inline void set_morph_inputs(termin::TcMeshInterleavedDataView& data,
                                 const MorphDeltas& positions,
                                 const MorphDeltas& normals,
                                 const MorphWeights& weights) {
        static_assert(sizeof(tc_vec3f) == 3 * sizeof(float));
        if (!positions && !normals && !weights)
            return;
        const size_t count = positions ? positions->shape(0) : normals ? normals->shape(0) : weights->shape(0);
        auto valid = [&](const MorphDeltas& deltas) {
            return !deltas || (deltas->shape(0) == count && deltas->shape(1) == data.vertex_count);
        };
        if (!count || (!positions && !normals) || !valid(positions) || !valid(normals) ||
            (weights && weights->shape(0) != count)) {
            tc_log_error("[TcMesh] inconsistent morph arrays for %zu vertices", data.vertex_count);
            throw nb::value_error("expected morph deltas [targets, vertex_count, 3] and weights [targets]");
        }
        data.morph_target_count = count;
        data.morph_positions = positions ? reinterpret_cast<const tc_vec3f*>(positions->data()) : nullptr;
        data.morph_normals = normals ? reinterpret_cast<const tc_vec3f*>(normals->data()) : nullptr;
        data.morph_weights = weights ? weights->data() : nullptr;
    }
}
