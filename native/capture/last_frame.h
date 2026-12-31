#pragma once

#include "render/gpu.h"
#include "vitra_damage.h"

#include <stdexcept>

namespace vitra {

struct CopyResult {
    uint64_t pixels{};
    bool redraw{};
};

// One session-local GPU snapshot. A borrowed frame is never retained.
class LastFrame {
public:
    CopyResult copy(const atrium::Gpu& gpu, ID3D11Texture2D* borrowed,
                    RECT storage = {}, const VgCopyPlan& plan = {})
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
        if (texture && (width != source.Width || height != source.Height || device.get() != owner.get())) {
            clear();
            throw std::runtime_error("capture device or extent changed");
        }
        if (!storage.left && !storage.top && !storage.right && !storage.bottom)
            storage = {0, 0, LONG(source.Width), LONG(source.Height)};
        if (storage.left < 0 || storage.top < 0 || IsRectEmpty(&storage) ||
            storage.right > LONG(source.Width) || storage.bottom > LONG(source.Height)) {
            clear();
            throw std::invalid_argument("invalid capture strip");
        }
        const auto w = storage.right - storage.left, h = storage.bottom - storage.top;
        const bool seed = !texture || !EqualRect(&storage, &bounds);
        if (!texture || w != bounds.right - bounds.left || h != bounds.bottom - bounds.top) {
            clear();
            // No sharing flags, CPU access or bindings inherited from the frame pool.
            const D3D11_TEXTURE2D_DESC desc{UINT(w), UINT(h), 1, 1, source.Format,
                                           {1, 0}, D3D11_USAGE_DEFAULT};
            winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, texture.put()));
            width = source.Width;
            height = source.Height;
            device = owner;
        }
        bounds = storage;
        bool incremental = !seed && plan.valid == 1 && plan.redraw <= 1 &&
                           plan.local.count <= VG_DAMAGE_LIMIT && (plan.local.count || !plan.redraw);
        uint64_t total{};
        for (uint32_t i = 0; incremental && i < plan.local.count; ++i) {
            const auto& a = plan.local.areas[i];
            incremental = a.x >= 0 && a.y >= 0 && a.width > 0 && a.height > 0 &&
                          a.x <= w - a.width && a.y <= h - a.height;
            if (incremental) total += uint64_t(a.width) * a.height;
        }
        const auto pixels = uint64_t(w) * h;
        const auto transfer = [&](LONG x, LONG y, LONG dx, LONG dy) {
            const UINT l = UINT(storage.left + x), t = UINT(storage.top + y);
            const D3D11_BOX box{l, t, 0, l + UINT(dx), t + UINT(dy), 1};
            gpu.context->CopySubresourceRegion(texture.get(), 0, UINT(x), UINT(y), 0, borrowed, 0, &box);
        };
        if (!incremental || total >= pixels) {
            transfer(0, 0, w, h);
            total = pixels;
        } else {
            for (uint32_t i = 0; i < plan.local.count; ++i) {
                const auto& a = plan.local.areas[i];
                transfer(a.x, a.y, a.width, a.height);
            }
        }
        const HRESULT hr = gpu.device->GetDeviceRemovedReason();
        if (FAILED(hr)) {
            clear();
            winrt::throw_hresult(hr);
        }
        return {total, !incremental || plan.redraw != 0};
    }

    ID3D11Texture2D* get() const { return texture.get(); }
    POINT origin() const { return {bounds.left, bounds.top}; }
    bool covers(RECT area) const {
        return texture && area.left >= bounds.left && area.top >= bounds.top &&
               area.right <= bounds.right && area.bottom <= bounds.bottom;
    }
    void clear() { texture = nullptr; device = nullptr; bounds = {}; width = height = 0; }

private:
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::com_ptr<ID3D11Device> device;
    RECT bounds{};
    UINT width{}, height{};
};

} // namespace vitra
