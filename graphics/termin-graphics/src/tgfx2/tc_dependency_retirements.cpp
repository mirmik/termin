#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx2/i_render_device.hpp"
#include <mutex>
#include <stdexcept>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/resources/tc_texture_registry.h>
#include <unordered_map>

namespace tgfx {

    namespace {
        struct RetirementTable {
            struct Entry {
                uint32_t generation = 0;
                const uint32_t* next = nullptr;
                bool queued = false;
                bool retired = false;
            };

            // unordered_map nodes keep their addresses across rehash. Callbacks
            // only link existing nodes, even for an uncached dependency.
            std::mutex mutex;
            std::unordered_map<uint32_t, Entry> watched;
            const uint32_t* head = nullptr;

            static void retire(uint32_t index, void* context) {
                auto& table = *static_cast<RetirementTable*>(context);
                std::lock_guard lock(table.mutex);
                auto it = table.watched.find(index);
                if (it == table.watched.end())
                    return;
                Entry& entry = it->second;
                entry.retired = true;
                if (!entry.queued) {
                    entry.queued = true;
                    entry.next = table.head;
                    table.head = &it->first;
                }
            }

            // A slot can be reused before submit, including across registry restarts.
            // Consume an older notification now so it cannot evict this generation.
            bool observe(uint32_t index, uint32_t generation) {
                std::lock_guard lock(mutex);
                auto [it, added] = watched.try_emplace(index, Entry{generation});
                Entry& entry = it->second;
                if (added || (!entry.retired && entry.generation == generation))
                    return false;
                entry.generation = generation;
                entry.retired = false;
                return true;
            }

            bool pop(uint32_t& index) {
                std::lock_guard lock(mutex);
                while (head) {
                    index = *head;
                    auto it = watched.find(index);
                    auto& entry = it->second;
                    head = entry.next;
                    if (entry.retired) {
                        watched.erase(it);
                        return true;
                    }
                    entry.next = nullptr;
                    entry.queued = false;
                }
                return false;
            }
        };

    } // namespace

    struct TcDependencyRetirements::Impl {
        RetirementTable shaders;
        RetirementTable textures;
    };

    TcDependencyRetirements::TcDependencyRetirements()
        : impl_(std::make_unique<Impl>()) {
        if (!tc_shader_registry_add_destroy_hook(RetirementTable::retire, &impl_->shaders))
            throw std::runtime_error("Cannot subscribe to shader retirement");
        if (!tc_texture_registry_add_destroy_hook(RetirementTable::retire, &impl_->textures)) {
            tc_shader_registry_remove_destroy_hook(RetirementTable::retire, &impl_->shaders);
            throw std::runtime_error("Cannot subscribe to texture retirement");
        }
    }

    TcDependencyRetirements::~TcDependencyRetirements() {
        tc_shader_registry_remove_destroy_hook(RetirementTable::retire, &impl_->shaders);
        tc_texture_registry_remove_destroy_hook(RetirementTable::retire, &impl_->textures);
    }

    void TcDependencyRetirements::observe(IRenderDevice& device, const tc_shader& shader) {
        if (impl_->shaders.observe(shader.pool_index, shader.pool_generation))
            device.invalidate_tc_shader_cache(shader.pool_index);
    }

    void TcDependencyRetirements::observe(IRenderDevice& device, const tc_texture& texture) {
        if (impl_->textures.observe(texture.header.pool_index, texture.pool_generation))
            device.invalidate_tc_texture_cache(texture.header.pool_index);
    }

    void TcDependencyRetirements::collect(IRenderDevice& device) {
        uint32_t index;
        while (impl_->shaders.pop(index))
            device.invalidate_tc_shader_cache(index);
        while (impl_->textures.pop(index))
            device.invalidate_tc_texture_cache(index);
    }
} // namespace tgfx
