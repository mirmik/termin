#include <tcbase/tc_resource_load.hpp>
#include <memory>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <tgfx/tgfx_mesh3.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include "mesh_morphs.hpp"

namespace nb = nanobind;
using namespace termin;

namespace {
    using Context = tc::load::Path;
    using Job = tc::load::Job;
    struct Request : tc::load::Request {
        Request(const TcMesh& mesh, bool reload, bool deferred, const Context* parent)
            : tc::load::Request(reload, deferred, parent) {
            result = deferred ? tc_mesh_enqueue_load(mesh.handle, &ticket)
                              : tc_mesh_request_load(mesh.handle, reload ? TC_LOAD_RELOAD : TC_LOAD_ENSURE,
                                                     parent ? &parent->value : nullptr, &ticket);
        }
    };

    struct Provider {
        nb::callable prepare;
        nb::object submit;
    };

    bool prepare(const tc_resource_load_context* context, tc_mesh_data_builder* out, void* user) {
        nb::gil_scoped_acquire acquire;
        try {
            auto arg = std::make_shared<Context>(*context);
            struct Scope {
                Context& context;
                ~Scope() { context.active = false; }
            } scope{*arg};
            nb::object result = static_cast<Provider*>(user)->prepare(arg);
            if (result.is_none())
                return false;
            if (nb::isinstance<Mesh3>(result)) {
                auto draft = TcMeshDraft::from_mesh3(nb::cast<const Mesh3&>(result));
                *out = std::exchange(draft.data, {});
            } else {
                auto& draft = nb::cast<TcMeshDraft&>(result);
                *out = std::exchange(draft.data, {});
            }
            return out->vertices != nullptr;
        } catch (const std::exception& e) {
            tc_log_error("[mesh] preparation failed for '%s': %s", context->uuid, e.what());
            return false;
        }
    }

    bool submit(tc_resource_load_job* job, void* user) {
        nb::gil_scoped_acquire acquire;
        std::shared_ptr<Job> owned;
        try {
            owned = std::make_shared<Job>(job);
            static_cast<Provider*>(user)->submit(owned);
            return true;
        } catch (const std::exception& e) {
            tc_log_error("[mesh] executor rejected job: %s", e.what());
            if (!owned)
                return false;
            owned->cancel();
            return true;
        }
    }

    void release(void* user) {
        nb::gil_scoped_acquire acquire;
        delete static_cast<Provider*>(user);
    }
}

namespace tmesh_bindings {
    void bind_mesh_load(nb::module_& m) {
        auto base = nb::module_::import_("termin.base._base_native");
        m.attr("MeshLoadStatus") = base.attr("ResourceLoadStatus");
        m.attr("MeshLoadJob") = base.attr("ResourceLoadJob");
        nb::class_<Context>(m, "MeshLoadContext")
            .def_ro("uuid", &Context::uuid)
            .def_prop_ro("expected_version", [](const Context& c) { return c.value.expected_version; })
            .def("matches", [](const Context& c, const TcMesh& mesh) {
                return c.active && tc_handle_eq(c.value.handle, mesh.handle);
            });
        nb::class_<Request>(m, "MeshLoadRequest")
            .def(nb::init<const TcMesh&, bool, bool, const Context*>(), nb::arg("mesh"),
                 nb::arg("reload") = false, nb::arg("deferred") = false, nb::arg("parent").none() = nb::none())
            .def_prop_ro("status", [](const Request& r) { return r.status(); })
            .def("wait", [](const Request& r) { return r.wait(); }, nb::call_guard<nb::gil_scoped_release>());
        nb::class_<TcMeshDraft>(m, "TcMeshDraft")
            .def_static("from_interleaved",
                [](nb::ndarray<nb::c_contig, nb::device::cpu> vertices, size_t count,
                   nb::ndarray<uint32_t, nb::c_contig, nb::device::cpu> indices,
                   const tc_vertex_layout& layout, const std::vector<tc_submesh>& sections,
                   const MorphDeltas& morph_positions, const MorphDeltas& morph_normals,
                   const MorphWeights& morph_weights) {
                    if (!layout.stride || count > vertices.nbytes() / layout.stride)
                        throw nb::value_error("mesh draft has insufficient vertex data");
                    TcMeshCreateInfo info;
                    info.data = {vertices.data(), count, indices.data(), indices.size(), &layout};
                    set_morph_inputs(info.data, morph_positions, morph_normals, morph_weights);
                    info.submeshes = sections.data();
                    info.submesh_count = sections.size();
                    return TcMeshDraft::from_interleaved(info);
                }, nb::arg("vertices"), nb::arg("vertex_count"), nb::arg("indices"), nb::arg("layout"),
                nb::arg("submeshes"), nb::arg("morph_positions") = nb::none(),
                nb::arg("morph_normals") = nb::none(), nb::arg("morph_weights") = nb::none());
        m.def("tc_mesh_register_loader", [](nb::callable callback, nb::object executor) {
            auto provider = std::make_unique<Provider>(Provider{std::move(callback), std::move(executor)});
            uint64_t token = tc_mesh_register_loader(
                {prepare, provider->submit.is_none() ? nullptr : submit, release, provider.get()});
            if (!token)
                throw std::runtime_error("could not register mesh provider");
            provider.release();
            return token;
        }, nb::arg("prepare"), nb::arg("submit").none() = nb::none());
        m.def("tc_mesh_unregister_loader", &tc_resource_load_unregister);
    }
}
