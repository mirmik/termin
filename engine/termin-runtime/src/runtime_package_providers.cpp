#include "runtime_package_providers.hpp"
#include "runtime_package_geometry.hpp"
#include "runtime_package_manifest.hpp"

#include <array>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

#include <tcbase/tc_log.h>
#include <tcbase/trent/json.h>
#include <tgfx/tgfx_texture_handle.hpp>

namespace termin::runtime::detail {
    namespace {
        using Context = const tc_resource_load_context*;

        struct Record {
            std::string path;
            tc_handle handle;
        };

        // Maps are immutable once the first registry callback is published.
        struct Catalog {
            std::shared_ptr<RuntimePackageReader> reader;
            std::unordered_map<std::string, Record> meshes, materials, textures, programs;
            std::unordered_map<std::string, PackagePhases> phases;
            std::mutex mutex;
            std::condition_variable ready;
            std::deque<tc_resource_load_job*> queue;
            bool closing = false;

            void work() {
                for (;;) {
                    std::unique_lock lock(mutex);
                    ready.wait(lock, [&] { return closing || !queue.empty(); });
                    if (queue.empty())
                        return;
                    auto* job = queue.front();
                    queue.pop_front();
                    lock.unlock();
                    tc_resource_load_run(job);
                }
            }

            static const std::string& path(const std::unordered_map<std::string, Record>& records, Context ctx) {
                const auto it = records.find(ctx->uuid);
                if (it == records.end() || !tc_handle_eq(it->second.handle, ctx->handle))
                    throw std::runtime_error("unknown or stale resource declaration");
                return it->second.path;
            }

            nos::trent spec(const std::unordered_map<std::string, Record>& records, Context ctx) const {
                const auto& file = path(records, ctx);
                auto data = nos::json::parse(read_text_file(*reader, file));
                if (string_field(data, "uuid") != ctx->uuid)
                    throw std::runtime_error("uuid mismatch in " + file);
                return data;
            }
        };

        using Owner = std::shared_ptr<Catalog>;
        Catalog& catalog(void* user) {
            return **static_cast<Owner*>(user);
        }
        void release_user(void* user) {
            delete static_cast<Owner*>(user);
        }

        bool submit(tc_resource_load_job* job, void* user) {
            auto& data = catalog(user);
            try {
                std::lock_guard lock(data.mutex);
                if (data.closing)
                    return false;
                data.queue.push_back(job);
                data.ready.notify_one();
                return true;
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: scheduling failed: %s", ex.what());
                return false;
            }
        }

        bool mesh(Context ctx, tc_mesh_data_builder* out, void* user) {
            try {
                auto& data = catalog(user);
                prepare_package_mesh(*data.reader, data.path(data.meshes, ctx), ctx->uuid, out);
                return true;
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: mesh '%s': %s", ctx->uuid, ex.what());
                return false;
            }
        }

        struct Texture {
            tc_texture_draft* draft = nullptr;
            ~Texture() {
                if (draft)
                    tc_texture_discard(draft);
            }
            bool commit() {
                return tc_texture_commit(std::exchange(draft, nullptr));
            }
        };

        void* texture(Context ctx, void* user) {
            try {
                auto& data = catalog(user);
                auto result = std::make_unique<Texture>();
                result->draft = prepare_package_texture(
                    *data.reader, data.path(data.textures, ctx), ctx->uuid, ctx->handle, ctx->expected_version);
                return result.release();
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: texture '%s': %s", ctx->uuid, ex.what());
                return nullptr;
            }
        }

        void* program(Context ctx, void* user) {
            try {
                auto& data = catalog(user);
                return prepare_package_program(
                    *data.reader, *ctx, data.spec(data.programs, ctx), data.phases.at(ctx->uuid));
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: shader program '%s': %s", ctx->uuid, ex.what());
                return nullptr;
            }
        }

        void discard_program(void* value, void*) {
            tc_shader_program_edit_discard(static_cast<tc_shader_program_edit*>(value));
        }

        bool commit_program(Context ctx, void* value, void*) {
            if (tc_shader_program_edit_commit(static_cast<tc_shader_program_edit*>(value)))
                return true;
            tc_log_error("RuntimePackageLoader: cannot publish shader program '%s'", ctx->uuid);
            return false;
        }

        struct Material {
            std::string name;
            TcMaterialEdit draft;
            Material(Context ctx, const nos::trent& spec)
                : name(string_field(spec, "name", ctx->uuid)),
                  draft(ctx->handle, ctx->expected_version) {
                std::string error;
                if (!draft || name.empty())
                    throw std::runtime_error("invalid material declaration");
                if (!fill_package_material(spec, draft, name, error))
                    throw std::runtime_error(error);
            }
            bool commit() {
                return draft.commit();
            }
        };

        template <class T> void discard(void* value, void*) {
            delete static_cast<T*>(value);
        }

        template <class T> bool commit(Context ctx, void* value, void*) {
            if (!static_cast<T*>(value)->commit()) {
                tc_log_error("RuntimePackageLoader: cannot publish '%s'", ctx->uuid);
                return false; // coordinator discards the unaccepted wrapper
            }
            discard<T>(value, nullptr);
            return true;
        }

        using Spec = std::shared_ptr<const nos::trent>;
        void release_spec(void* value) {
            delete static_cast<Spec*>(value);
        }

        // A texture may already be queued as a root, even on this same executor.
        // Suspend the parent instead of waiting for another worker or reading it twice.
        void* resume_material(Context ctx, void* state) {
            try {
                const auto& spec = *static_cast<Spec*>(state);
                auto ready = [&](const std::string& uuid, tc_handle handle, auto request) {
                    if (tc_handle_is_invalid(handle))
                        throw std::runtime_error("missing dependency '" + uuid + "'");
                    tc_resource_load_ticket* ticket = nullptr;
                    auto status = request(handle, TC_LOAD_ENSURE, ctx, &ticket);
                    if (status == TC_LOAD_LOADED)
                        return true;
                    if (status == TC_LOAD_CANCELLED) {
                        tc_resource_load_cancel_preparation(ctx);
                        return false;
                    }
                    if (status == TC_LOAD_PENDING) {
                        std::unique_ptr<tc_resource_load_ticket, decltype(&tc_resource_load_release)> pending(
                            ticket, tc_resource_load_release);
                        auto next = std::make_unique<Spec>(spec);
                        if (tc_resource_load_defer(ctx, ticket, resume_material, release_spec, next.get())) {
                            next.release();
                            return false;
                        }
                    }
                    throw std::runtime_error("cannot load dependency '" + uuid + "'");
                };
                const auto program_uuid = string_field(*spec, "shader_program");
                if (!program_uuid.empty() &&
                    !ready(program_uuid, tc_shader_program_find(program_uuid.c_str()), tc_shader_program_request_load))
                    return nullptr;
                const auto* slots = dict_get(*spec, "textures");
                if (slots && slots->is_dict()) {
                    for (const auto& [_, ref] : slots->as_dict()) {
                        if (!ref.is_string() && string_field(ref, "kind") != "asset")
                            continue;
                        const auto uuid = ref.is_string() ? ref.as_string() : string_field(ref, "uuid");
                        if (!ready(uuid, tc_texture_find(uuid.c_str()), tc_texture_request_load))
                            return nullptr;
                    }
                }
                return new Material(ctx, *spec);
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: material '%s': %s", ctx->uuid, ex.what());
                return nullptr;
            }
        }

        void* material(Context ctx, void* user) {
            try {
                auto& data = catalog(user);
                Spec spec = std::make_shared<nos::trent>(data.spec(data.materials, ctx));
                return resume_material(ctx, &spec);
            } catch (const std::exception& ex) {
                tc_log_error("RuntimePackageLoader: material '%s': %s", ctx->uuid, ex.what());
                return nullptr;
            }
        }
    } // namespace

    struct PackageProviders::Impl {
        Owner data = std::make_shared<Catalog>();
        std::array<uint64_t, 4> tokens{};
        std::vector<std::jthread> workers;

        ~Impl() {
            for (auto token : tokens)
                if (token)
                    tc_resource_load_unregister(token);
            {
                std::lock_guard lock(data->mutex);
                data->closing = true;
            }
            data->ready.notify_all();
            // The pool drains cancelled jobs before dropping the catalog.
            workers.clear();
        }

        template <class Fn, class Callbacks> void attach(size_t index, Fn fn, Callbacks callbacks) {
            auto owner = std::make_unique<Owner>(data);
            callbacks.user = owner.get();
            tokens[index] = fn(callbacks);
            if (!tokens[index])
                throw std::runtime_error("cannot register package resource loader");
            owner.release();
        }
    };

    PackageProviders::PackageProviders(std::shared_ptr<RuntimePackageReader> reader)
        : impl_(std::make_unique<Impl>()) {
        impl_->data->reader = std::move(reader);
    }

    PackageProviders::~PackageProviders() = default;

    void
    PackageProviders::add(const std::string& type, const std::string& uuid, const std::string& path, tc_handle handle) {
        auto& data = *impl_->data;
        auto& records = type == "mesh"             ? data.meshes
                        : type == "texture"        ? data.textures
                        : type == "shader_program" ? data.programs
                                                   : data.materials;
        if (!records.emplace(uuid, Record{path, handle}).second)
            throw std::runtime_error("duplicate package " + type + " '" + uuid + "'");
    }

    void PackageProviders::add_phase(const std::string& owner,
                                     const std::string& uuid,
                                     const std::string& path,
                                     tc_shader_handle handle) {
        if (!impl_->data->phases[owner].emplace(uuid, PackagePhase{path, handle}).second)
            throw std::runtime_error("duplicate package shader phase '" + uuid + "'");
    }

    bool PackageProviders::has_phases(const std::string& owner) const {
        return impl_->data->phases.contains(owner);
    }

    void PackageProviders::start() {
        auto& data = *impl_->data;
        if (data.programs.size() != data.phases.size())
            throw std::runtime_error("package shader phase has no program");
        if (data.meshes.empty() && data.materials.empty() && data.textures.empty() && data.programs.empty())
            return;
        // Bound simultaneous image and mesh decodes regardless of CPU count.
        for (int i = 0; i < 4; ++i)
            impl_->workers.emplace_back([&data] { data.work(); });
        if (!data.meshes.empty())
            impl_->attach(0, tc_mesh_register_loader, tc_mesh_load_provider{mesh, submit, release_user, nullptr});
        if (!data.textures.empty())
            impl_->attach(
                1,
                tc_texture_register_loader,
                tc_resource_load_provider{texture, discard<Texture>, release_user, nullptr, commit<Texture>, submit});
        if (!data.programs.empty())
            impl_->attach(
                3,
                tc_shader_program_register_loader,
                tc_resource_load_provider{program, discard_program, release_user, nullptr, commit_program, submit});
        if (!data.materials.empty())
            impl_->attach(2,
                          tc_material_register_loader,
                          tc_resource_load_provider{
                              material, discard<Material>, release_user, nullptr, commit<Material>, submit});
    }
} // namespace termin::runtime::detail
