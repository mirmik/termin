#include <memory>
#include <mutex>
#include <string_view>
#include <nanobind/nanobind.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_load.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_shader_program_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

namespace termin {
    namespace nb = nanobind;
    namespace {
        struct Adapter {
            const char* kind;
            uint64_t (*install)(tc_resource_load_provider);
            decltype(&tc_material_request_load) request;
            decltype(&tc_material_enqueue_load) enqueue;
        };
        constexpr Adapter material{"material", tc_material_register_loader, tc_material_request_load, tc_material_enqueue_load};
        constexpr Adapter texture{"texture", tc_texture_register_loader, tc_texture_request_load, tc_texture_enqueue_load};
        constexpr Adapter program{"shader_program", tc_shader_program_register_loader,
                                  tc_shader_program_request_load, tc_shader_program_enqueue_load};

        struct Target {
            const Adapter* adapter;
            tc_handle handle;
        };

        Target target(nb::handle value) {
            if (nb::isinstance<TcMaterial>(value))
                return {&material, nb::cast<const TcMaterial&>(value).handle};
            if (nb::isinstance<TcTexture>(value)) {
                const auto& t = nb::cast<const TcTexture&>(value);
                if (!t.is_pinned()) return {&texture, t.handle};
            }
            if (nb::isinstance<TcShaderProgram>(value)) {
                const auto& p = nb::cast<const TcShaderProgram&>(value);
                if (!p.is_pinned()) return {&program, p.handle};
            }
            throw nb::type_error("a material, texture or shader program record is required");
        }

        struct Callback {
            const Adapter* adapter;
            nb::object function;
        };

        struct Provider {
            Callback prepare;
            nb::object submit;
        };

        struct Context : tc::load::Path {
            const Adapter* adapter;
            std::mutex mutex;
            const tc_resource_load_context* current;

            Context(const tc_resource_load_context& src, const Adapter* type)
                : Path(src), adapter(type), current(&src) {}
            void expire() {
                std::lock_guard lock(mutex);
                active = false;
                current = nullptr;
            }
        };

        struct Request : tc::load::Request {
            Request(nb::handle record, bool reload, bool deferred, const Context* parent)
                : tc::load::Request(reload, deferred, parent) {
                auto [adapter, h] = target(record);
                nb::gil_scoped_release release;
                result = deferred ? adapter->enqueue(h, &ticket)
                                  : adapter->request(h, reload ? TC_LOAD_RELOAD : TC_LOAD_ENSURE,
                                                     parent ? &parent->value : nullptr, &ticket);
            }
            tc_resource_load_ticket* pending() const { return ticket; }
        };

        // Python prepares values and strong handles. Only an admitted call may
        // invoke their single revision-checked publication. No registry lock
        // spans Python, including destruction of an abandoned continuation.
        void* invoke(const tc_resource_load_context* context, void* state) {
            nb::gil_scoped_acquire acquire;
            try {
                auto& callback = *static_cast<Callback*>(state);
                auto arg = std::make_shared<Context>(*context, callback.adapter);
                struct Scope {
                    Context& context;
                    ~Scope() { context.expire(); }
                } scope{*arg};
                auto value = callback.function(arg);
                if (value.is_none()) return nullptr;
                if (!PyCallable_Check(value.ptr()))
                    throw nb::type_error("resource preparation must return a commit function");
                return new nb::object(std::move(value));
            } catch (const std::exception& e) {
                // Keep the exception and innermost Python frames in the bounded log message.
                std::string_view detail(e.what());
                constexpr size_t budget = TC_LOG_MESSAGE_CAPACITY - 256; // prefix and resource UUID
                if (detail.size() > budget) {
                    const auto line = detail.find('\n', detail.size() - budget);
                    if (line != std::string_view::npos && line + 1 < detail.size())
                        detail.remove_prefix(line + 1);
                }
                tc_log_error("[resource_load] preparation of '%s' failed: %s", context->uuid, detail.data());
                return nullptr;
            }
        }

        void* prepare(const tc_resource_load_context* context, void* user) {
            return invoke(context, &static_cast<Provider*>(user)->prepare);
        }

        template <class T> void release(void* ptr) {
            nb::gil_scoped_acquire acquire;
            delete static_cast<T*>(ptr);
        }

        void defer(Context& context, const Request& request, nb::callable fn) {
            auto state = std::make_unique<Callback>(Callback{context.adapter, std::move(fn)});
            std::lock_guard lock(context.mutex);
            if (!tc_resource_load_defer(context.current, request.pending(), invoke, release<Callback>, state.get())) {
                if (context.current && tc_resource_load_poll(context.current->ticket) == TC_LOAD_CANCELLED)
                    return; // Detached after the Python caller observed PENDING.
                throw nb::value_error("cannot suspend resource request on this dependency");
            }
            state.release();
        }

        void discard(void* ptr, void*) { release<nb::object>(ptr); }

        bool commit(const tc_resource_load_context* context, void* candidate, void*) {
            nb::gil_scoped_acquire acquire;
            auto* publish = static_cast<nb::object*>(candidate);
            try {
                if (!nb::cast<bool>((*publish)())) return false;
                delete publish;
                return true;
            } catch (const std::exception& e) {
                tc_log_error("[resource_load] commit of '%s' failed: %s", context->uuid, e.what());
                return false;
            }
        }

        bool submit(tc_resource_load_job* job, void* user) {
            nb::gil_scoped_acquire acquire;
            std::shared_ptr<tc::load::Job> owned;
            try {
                owned = std::make_shared<tc::load::Job>(job);
                static_cast<Provider*>(user)->submit(owned);
                return true;
            } catch (const std::exception& e) {
                tc_log_error("[resource_load] submission failed: %s", e.what());
                if (!owned) return false;
                owned->cancel();
                return true;
            }
        }
    }

    void bind_resource_load(nb::module_& m) {
        nb::module_::import_("termin.base._base_native");
        nb::class_<Context>(m, "ResourceLoadContext")
            .def_prop_ro("uuid", [](const Context& c) { return c.uuid; })
            .def_prop_ro("expected_version", [](const Context& c) { return c.value.expected_version; })
            .def_prop_ro("reload", [](const Context& c) { return c.value.mode == TC_LOAD_RELOAD; })
            .def("cancel", [](Context& c) {
                std::lock_guard lock(c.mutex);
                if (!c.current)
                    throw nb::value_error("expired resource load context");
                tc_resource_load_cancel_preparation(c.current);
            })
            .def_prop_ro("cancelled", [](Context& c) {
                std::lock_guard lock(c.mutex);
                return !c.current || tc_resource_load_poll(c.current->ticket) == TC_LOAD_CANCELLED;
            })
            .def("matches", [](const Context& c, nb::handle record) {
                auto [type, h] = target(record);
                return c.active && type == c.adapter && tc_handle_eq(c.value.handle, h);
            });
        nb::class_<Request>(m, "ResourceLoadRequest")
            .def(nb::init<nb::handle, bool, bool, const Context*>(), nb::arg("record"), nb::arg("reload") = false,
                 nb::arg("deferred") = false, nb::arg("parent").none() = nb::none())
            .def_prop_ro("status", [](const Request& r) { return r.status(); })
            .def("wait", [](const Request& r) { return r.wait(); }, nb::call_guard<nb::gil_scoped_release>());
        m.def("_defer_resource", defer);
        m.def("_register_loader", [](const std::string& kind, nb::callable callback, nb::object executor) {
            for (const auto* type : {&material, &texture, &program}) {
                if (kind != type->kind) continue;
                auto user = std::make_unique<Provider>(Provider{{type, std::move(callback)}, std::move(executor)});
                auto token = type->install({prepare, discard, release<Provider>, user.get(), commit,
                                            user->submit.is_none() ? nullptr : submit});
                if (!token) throw std::runtime_error("cannot register " + kind + " loader");
                user.release();
                return token;
            }
            throw nb::value_error("unknown resource kind");
        });
        m.def("_unregister_loader", tc_resource_load_unregister);
    }
}
