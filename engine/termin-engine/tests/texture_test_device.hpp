#pragma once

#include <tgfx2/i_render_device.hpp>
#include <memory>
#include <span>
#include <vector>

namespace {

    class TextureTestDevice : public tgfx::IRenderDevice {
    public:
        tgfx::BackendType backend_type() const override {
            return tgfx::BackendType::Null;
        }
        tgfx::BackendCapabilities capabilities() const override {
            return {};
        }
        void wait_idle() override {}

        tgfx::BufferHandle create_buffer(const tgfx::BufferDesc&) override {
            return {};
        }
        tgfx::TextureHandle create_texture(const tgfx::TextureDesc& desc) override {
            created_descriptions.push_back(desc);
            return tgfx::TextureHandle{next_texture_id_++};
        }
        tgfx::SamplerHandle create_sampler(const tgfx::SamplerDesc&) override {
            return {};
        }
        tgfx::ShaderHandle create_shader(const tgfx::ShaderDesc&) override {
            return {};
        }
        tgfx::PipelineHandle create_pipeline(const tgfx::PipelineDesc&) override {
            return {};
        }
        tgfx::ResourceSetHandle create_bound_resource_set(const tgfx::BoundResourceSetDesc&) override {
            return {};
        }

        void destroy(tgfx::BufferHandle) override {}
        void destroy(tgfx::TextureHandle texture) override {
            destroyed_textures.push_back(texture);
        }
        void destroy(tgfx::SamplerHandle) override {}
        void destroy(tgfx::ShaderHandle) override {}
        void destroy(tgfx::PipelineHandle) override {}
        void destroy(tgfx::ResourceSetHandle) override {}

        void upload_buffer(tgfx::BufferHandle, std::span<const uint8_t>, uint64_t = 0) override {}
        void upload_texture(tgfx::TextureHandle, std::span<const uint8_t>, uint32_t = 0) override {}
        void upload_texture_region(tgfx::TextureHandle,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   std::span<const uint8_t>,
                                   uint32_t = 0) override {}
        void read_buffer(tgfx::BufferHandle, std::span<uint8_t>, uint64_t = 0) override {}
        tgfx::TextureDesc texture_desc(tgfx::TextureHandle) const override {
            return {};
        }
        std::unique_ptr<tgfx::ICommandList> create_command_list(tgfx::QueueType = tgfx::QueueType::Graphics) override {
            return {};
        }
        void submit(tgfx::ICommandList&) override {}
        void present() override {}

        std::vector<tgfx::TextureDesc> created_descriptions;
        std::vector<tgfx::TextureHandle> destroyed_textures;

    private:
        uint32_t next_texture_id_ = 1;
    };

} // namespace
