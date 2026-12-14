#include <atomic>
#include <memory>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <tgfx/tgfx_mesh3.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

namespace nb = nanobind;
using namespace termin;

namespace {
    // Python may retain the argument. Copy the dependency path, never a
    // borrowed ticket, stack pointer or pointer into the movable pool.
    struct Context {
        std::string uuid;
        std::unique_ptr<Context> parent;
        tc_resource_load_context value;
        std::atomic<bool> active{true};

        explicit Context(const tc_resource_load_context& src)
            : uuid(src.uuid), parent(src.parent ? std::make_unique<Context>(*src.parent) : nullptr),
              value{src.store, src.handle, uuid.c_str(), src.expected_version, parent ? &parent->value : nullptr, nullptr} {}
    };

    struct Request {
        tc_resource_load_ticket* ticket = nullptr;
        tc_resource_load_result result;
        bool dependency;
        Request(const TcMesh& mesh, bool reload, bool deferred, const Context* parent) {
            dependency = parent != nullptr;
            if (parent && !parent->active.load())
                throw nb::value_error("expired mesh load context");
            if (deferred && (parent || reload))
                throw nb::value_error("only an independent ensure can be queued");
            result = deferred ? tc_mesh_enqueue_load(mesh.handle, &ticket)
                              : tc_mesh_request_load(mesh.handle, reload ? TC_LOAD_RELOAD : TC_LOAD_ENSURE,
                                                     parent ? &parent->value : nullptr, &ticket);
        }
        Request(const Request&) = delete;
        ~Request() { tc_resource_load_release(ticket); }
        tc_resource_load_result status() const { return ticket ? tc_resource_load_poll(ticket) : result; }
        tc_resource_load_result wait() const {
            if (dependency && status() == TC_LOAD_PENDING)
                throw std::logic_error("a mesh provider cannot wait for a pending dependency");
            return ticket ? tc_resource_load_wait(ticket) : result;
        }
    };

    struct Job {
        std::atomic<tc_resource_load_job*> job;
        explicit Job(tc_resource_load_job* ptr) : job(ptr) {}
        ~Job() { cancel(); }
        void cancel() {
            if (auto* ptr = job.exchange(nullptr))
                tc_resource_load_cancel(ptr);
        }
        void run() {
            if (auto* ptr = job.exchange(nullptr))
                tc_resource_load_run(ptr);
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
        nb::enum_<tc_resource_load_result>(m, "MeshLoadStatus")
            .value("LOADED", TC_LOAD_LOADED)
            .value("PENDING", TC_LOAD_PENDING)
            .value("FAILED", TC_LOAD_FAILED)
            .value("REENTRANT", TC_LOAD_REENTRANT)
            .value("NO_PROVIDER", TC_LOAD_NO_PROVIDER)
            .value("CANCELLED", TC_LOAD_CANCELLED);
        nb::class_<Context>(m, "MeshLoadContext")
            .def_ro("uuid", &Context::uuid)
            .def_prop_ro("expected_version", [](const Context& c) { return c.value.expected_version; })
            .def("matches", [](const Context& c, const TcMesh& mesh) {
                return c.active && tc_handle_eq(c.value.handle, mesh.handle);
            });
        nb::class_<Request>(m, "MeshLoadRequest")
            .def(nb::init<const TcMesh&, bool, bool, const Context*>(), nb::arg("mesh"),
                 nb::arg("reload") = false, nb::arg("deferred") = false, nb::arg("parent").none() = nb::none())
            .def_prop_ro("status", &Request::status)
            .def("wait", &Request::wait, nb::call_guard<nb::gil_scoped_release>());
        nb::class_<Job>(m, "MeshLoadJob")
            .def("__call__", &Job::run, nb::call_guard<nb::gil_scoped_release>())
            .def("cancel", &Job::cancel);
        nb::class_<TcMeshDraft>(m, "TcMeshDraft")
            .def_static("from_interleaved",
                [](nb::ndarray<nb::c_contig, nb::device::cpu> vertices, size_t count,
                   nb::ndarray<uint32_t, nb::c_contig, nb::device::cpu> indices,
                   const tc_vertex_layout& layout, const std::vector<tc_submesh>& sections) {
                    if (!layout.stride || count > vertices.nbytes() / layout.stride)
                        throw nb::value_error("mesh draft has insufficient vertex data");
                    TcMeshCreateInfo info;
                    info.data = {vertices.data(), count, indices.data(), indices.size(), &layout};
                    info.submeshes = sections.data();
                    info.submesh_count = sections.size();
                    return TcMeshDraft::from_interleaved(info);
                });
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
