#pragma once

#include "render/gpu.h"

#include <stdexcept>

namespace vitra {

// Render-thread only. A capture session owns one full-monitor GPU snapshot.
// The WGC resource is borrowed only until CopyResource has been submitted.
class LastFrame {
public:
    void copy(const atrium::Gpu& gpu, ID3D11Texture2D* borrowed)
    {
        D3D11_TEXTURE2D_DESC source{};
        winrt::com_ptr<ID3D11Device> owner;
        if (borrowed) {
            borrowed->GetDesc(&source);
            borrowed->GetDevice(owner.put());
        }
        if (!borrowed || borrowed == texture.get() || owner.get() != gpu.device.get() ||
            source.Format != DXGI_FORMAT_B8G8R8A8_UNORM || source.SampleDesc.Count != 1 ||
            source.SampleDesc.Quality || source.MipLevels != 1 || source.ArraySize != 1) {
            clear();
            throw std::invalid_argument("incompatible desktop frame");
        }
        if (texture) {
            D3D11_TEXTURE2D_DESC cached{};
            texture->GetDesc(&cached);
            winrt::com_ptr<ID3D11Device> device;
            texture->GetDevice(device.put());
            if (cached.Width != source.Width || cached.Height != source.Height || device.get() != owner.get()) {
                clear();
                throw std::runtime_error("capture device or extent changed");
            }
        } else {
            // No sharing flags, CPU access or bindings inherited from the frame pool.
            const D3D11_TEXTURE2D_DESC desc{source.Width, source.Height, 1, 1, source.Format,
                                           {1, 0}, D3D11_USAGE_DEFAULT};
            winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, texture.put()));
        }
        gpu.context->CopyResource(texture.get(), borrowed);
        const HRESULT hr = gpu.device->GetDeviceRemovedReason();
        if (FAILED(hr)) {
            clear();
            winrt::throw_hresult(hr);
        }
    }

    ID3D11Texture2D* get() const { return texture.get(); }
    void clear() { texture = nullptr; }

private:
    winrt::com_ptr<ID3D11Texture2D> texture;
};

} // namespace vitra
