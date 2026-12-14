#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx2/i_render_device.hpp"
#include <map>
#include <mutex>
#include <stdexcept>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/resources/tc_texture_registry.h>

namespace tgfx {

    namespace {
        template<class Key>
        struct RetirementTable {
            struct Entry {
                const Key* next = nullptr;
                bool queued = false;
            };

            // Map nodes keep stable addresses across insertions. Callbacks
            // only link existing nodes, even for an uncached dependency.
            std::mutex mutex;
            std::map<Key, Entry> watched;
            const Key* head = nullptr;

            static void retire(uint32_t index, uint32_t generation, uint32_t version, void* context) {
                auto& table = *static_cast<RetirementTable*>(context);
                std::lock_guard lock(table.mutex);
                auto it = table.watched.find({index, generation, version});
                if (it == table.watched.end() || it->second.queued)
                    return;
                it->second.queued = true;
                it->second.next = table.head;
                table.head = &it->first;
            }

            // The read held by the caller excludes retirement of this exact
            // key. Other versions of the same slot can retire independently.
            void observe(Key key) {
                std::lock_guard lock(mutex);
                watched.try_emplace(key);
            }

            bool pop(Key& key) {
                std::lock_guard lock(mutex);
                if (!head)
                    return false;
                key = *head;
                auto it = watched.find(key);
                head = it->second.next;
                watched.erase(it);
                return true;
            }
        };

        using TextureRetirements = RetirementTable<TcTextureKey>;
        using ShaderRetirements = RetirementTable<TcShaderKey>;

    } // namespace

    struct TcDependencyRetirements::Impl {
        ShaderRetirements shaders;
        TextureRetirements textures;
    };

    TcDependencyRetirements::TcDependencyRetirements()
        : impl_(std::make_unique<Impl>()) {
        if (!tc_shader_registry_add_destroy_hook(ShaderRetirements::retire, &impl_->shaders))
            throw std::runtime_error("Cannot subscribe to shader retirement");
        if (!tc_texture_registry_add_destroy_hook(TextureRetirements::retire, &impl_->textures)) {
            tc_shader_registry_remove_destroy_hook(ShaderRetirements::retire, &impl_->shaders);
            throw std::runtime_error("Cannot subscribe to texture retirement");
        }
    }

    TcDependencyRetirements::~TcDependencyRetirements() {
        tc_shader_registry_remove_destroy_hook(ShaderRetirements::retire, &impl_->shaders);
        tc_texture_registry_remove_destroy_hook(TextureRetirements::retire, &impl_->textures);
    }

    void TcDependencyRetirements::observe(const tc_shader& shader) {
        impl_->shaders.observe({shader.pool_index, shader.pool_generation, shader.version});
    }

    void TcDependencyRetirements::observe(const tc_texture& texture) {
        impl_->textures.observe({texture.pool_index, texture.pool_generation, texture.version});
    }

    void TcDependencyRetirements::collect(IRenderDevice& device) {
        TcShaderKey key;
        while (impl_->shaders.pop(key))
            device.invalidate_tc_shader_cache(key);
        TcTextureKey image;
        while (impl_->textures.pop(image))
            device.invalidate_tc_texture_cache(image);
    }
} // namespace tgfx
