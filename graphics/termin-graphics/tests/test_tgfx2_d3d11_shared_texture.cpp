#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "tgfx/tgfx2_interop.h"
#include "tgfx2/device_factory.hpp"
#include "tgfx2/i_render_device.hpp"

namespace {
    using Microsoft::WRL::ComPtr;
    using SharedTexture = std::unique_ptr<tgfx2_d3d11_shared_texture, decltype(&tgfx2_interop_destroy_d3d11_shared_texture)>;
    using Pixel = std::array<uint8_t, 4>;

    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    void require_ok(HRESULT result, const char* operation) {
        if (result != S_OK)
            throw std::runtime_error(std::string(operation) + " returned " + std::to_string(result));
    }

    struct InteropClaim {
        tgfx::IRenderDevice& device;
        explicit InteropClaim(tgfx::IRenderDevice& value) : device(value) {
            require(tgfx2_interop_claim_device(&device, this) != 0, "claim D3D11 producer");
        }
        ~InteropClaim() { tgfx2_interop_release_device(&device, this); }
    };

    struct OwnedTexture {
        tgfx::IRenderDevice& device;
        tgfx::TextureHandle handle;
        ~OwnedTexture() { device.destroy(handle); }
    };

    struct Consumer {
        ComPtr<ID3D11Device1> device;
        ComPtr<ID3D11DeviceContext> context;

        explicit Consumer(uint64_t adapter_luid) {
            ComPtr<IDXGIFactory4> factory;
            require_ok(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
            ComPtr<IDXGIAdapter> adapter;
            require_ok(factory->EnumAdapterByLuid(std::bit_cast<LUID>(adapter_luid), IID_PPV_ARGS(&adapter)),
                       "EnumAdapterByLuid");
            ComPtr<ID3D11Device> base;
            require_ok(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                         &base, nullptr, &context), "create consumer device on producer adapter");
            require_ok(base.As(&device), "query ID3D11Device1");
        }
    };

    SharedTexture create_target(uint32_t width, uint32_t height, tgfx2_d3d11_shared_texture_info& info) {
        tgfx2_d3d11_shared_texture* target = nullptr;
        require(tgfx2_interop_create_d3d11_shared_texture(width, height, &target, &info) == TGFX2_D3D11_SHARED_TEXTURE_OK,
                "create shared texture");
        require(target && info.nt_handle && info.width == width && info.height == height &&
                 info.dxgi_format == DXGI_FORMAT_B8G8R8A8_UNORM, "shared texture metadata");
        return SharedTexture(target, tgfx2_interop_destroy_d3d11_shared_texture);
    }

    void verify_frames(tgfx::IRenderDevice& producer, Consumer& consumer, tgfx2_d3d11_shared_texture* target,
                       const tgfx2_d3d11_shared_texture_info& info, bool check_two_frames) {
        ComPtr<ID3D11Texture2D> imported;
        require_ok(consumer.device->OpenSharedResource1(info.nt_handle, IID_PPV_ARGS(&imported)), "open producer NT handle");
        ComPtr<IDXGIKeyedMutex> mutex;
        require_ok(imported.As(&mutex), "query consumer keyed mutex");

        D3D11_TEXTURE2D_DESC storage{};
        imported->GetDesc(&storage);
        require(storage.Width == info.width && storage.Height == info.height && storage.Format == info.dxgi_format,
                "imported texture metadata");
        storage.Usage = D3D11_USAGE_STAGING;
        storage.BindFlags = 0;
        storage.MiscFlags = 0;
        storage.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        require_ok(consumer.device->CreateTexture2D(&storage, nullptr, &staging), "create consumer readback texture");

        tgfx::TextureDesc desc{};
        desc.width = info.width;
        desc.height = info.height;
        desc.format = tgfx::PixelFormat::RGBA8_UNorm;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        OwnedTexture source{producer, producer.create_texture(desc)};
        require(static_cast<bool>(source.handle), "create linear producer frame");
        require(tgfx2_interop_publish_d3d11_shared_texture(target, 0, 0) == TGFX2_D3D11_SHARED_TEXTURE_INVALID_ARGUMENT,
                "zero source must fail before acquiring the mutex");
        require(tgfx2_interop_publish_d3d11_shared_texture(target, UINT32_MAX, 0) == TGFX2_D3D11_SHARED_TEXTURE_INVALID_ARGUMENT,
                "unknown source must fail before acquiring the mutex");
        auto wrong_size = desc;
        ++wrong_size.width;
        OwnedTexture wrong_source{producer, producer.create_texture(wrong_size)};
        require(static_cast<bool>(wrong_source.handle), "create mismatched producer frame");
        require(tgfx2_interop_publish_d3d11_shared_texture(target, wrong_source.handle.id, 0) ==
                    TGFX2_D3D11_SHARED_TEXTURE_INVALID_ARGUMENT, "mismatched source size must fail");

        const auto verify_pixel = [&](tgfx::TextureHandle frame, const Pixel& expected) {
            require(tgfx2_interop_publish_d3d11_shared_texture(target, frame.id, 1000) == TGFX2_D3D11_SHARED_TEXTURE_OK,
                    "publish producer frame");
            require(tgfx2_interop_publish_d3d11_shared_texture(target, frame.id, 0) == TGFX2_D3D11_SHARED_TEXTURE_TIMEOUT,
                    "producer must wait for the consumer to return key 0");
            require_ok(mutex->AcquireSync(1, 1000), "acquire consumer key 1");
            consumer.context->CopyResource(staging.Get(), imported.Get());
            require_ok(mutex->ReleaseSync(0), "release consumer key 0");
            D3D11_MAPPED_SUBRESOURCE mapped{};
            require_ok(consumer.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "read consumer BGRA bytes");
            Pixel pixel{};
            std::copy_n(static_cast<const uint8_t*>(mapped.pData), pixel.size(), pixel.begin());
            consumer.context->Unmap(staging.Get(), 0);
            for (size_t channel = 0; channel < pixel.size(); ++channel) {
                if (std::abs(static_cast<int>(pixel[channel]) - expected[channel]) > (channel == 3 ? 0 : 1)) {
                    std::fprintf(stderr, "shared pixel channel %zu: actual=%u expected=%u\n",
                                 channel, static_cast<unsigned>(pixel[channel]), static_cast<unsigned>(expected[channel]));
                    throw std::runtime_error("shared frame must carry sRGB BGRA bytes and preserve alpha");
                }
            }
        };

        std::vector<uint8_t> bytes(static_cast<size_t>(info.width) * info.height * 4);
        const Pixel linear{32, 64, 128, 51};
        for (size_t offset = 0; offset < bytes.size(); offset += linear.size())
            std::copy(linear.begin(), linear.end(), bytes.begin() + offset);
        producer.upload_texture(source.handle, bytes);
        verify_pixel(source.handle, {188, 137, 99, 51});

        if (check_two_frames) {
            // Same handle, new frame. Sample an already encoded input to
            // make sure the producer does not apply the transfer twice.
            desc.format = tgfx::PixelFormat::RGBA8_sRGB;
            OwnedTexture encoded{producer, producer.create_texture(desc)};
            require(static_cast<bool>(encoded.handle), "create sRGB producer frame");
            const Pixel srgb{224, 128, 12, 129};
            for (size_t offset = 0; offset < bytes.size(); offset += srgb.size())
                std::copy(srgb.begin(), srgb.end(), bytes.begin() + offset);
            producer.upload_texture(encoded.handle, bytes);
            verify_pixel(encoded.handle, {12, 128, 224, 129});
        }
    }
} // namespace

int main() {
    std::unique_ptr<tgfx::IRenderDevice> producer;
    try {
        producer = tgfx::create_device(tgfx::BackendType::D3D11);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "D3D11 device unavailable: %s\n", error.what());
        return 77;
    }

    try {
        tgfx2_d3d11_shared_texture_info info{};
        tgfx2_d3d11_shared_texture* missing = nullptr;
        require(tgfx2_interop_create_d3d11_shared_texture(4, 3, &missing, &info) == TGFX2_D3D11_SHARED_TEXTURE_DEVICE_UNAVAILABLE &&
                !missing && !info.nt_handle, "create with no active device must clear outputs");
        require(producer != nullptr, "D3D11 producer is unavailable");
        SharedTexture resized(nullptr, tgfx2_interop_destroy_d3d11_shared_texture);
        {
            InteropClaim claim(*producer);
            auto target = create_target(4, 3, info);
            Consumer consumer(info.adapter_luid);
            verify_frames(*producer, consumer, target.get(), info, true);

            tgfx2_d3d11_shared_texture_info new_info{};
            resized = create_target(7, 5, new_info);
            require(new_info.nt_handle != info.nt_handle, "new target must have its own NT handle");
            target.reset();
            DWORD flags = 0;
            require(!GetHandleInformation(info.nt_handle, &flags) && GetLastError() == ERROR_INVALID_HANDLE,
                    "destroy must close the original NT handle");
            verify_frames(*producer, consumer, resized.get(), new_info, false);
        }
        producer.reset();
        require(tgfx2_interop_publish_d3d11_shared_texture(resized.get(), 1, 0) == TGFX2_D3D11_SHARED_TEXTURE_DEVICE_UNAVAILABLE,
                "publish must fail after the producer device is released");
        resized.reset();
        std::printf("D3D11 shared texture import, two keyed frames, color, resize, errors, and lifetime passed\n");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "D3D11 shared texture test failed: %s\n", error.what());
        return 1;
    }
}
