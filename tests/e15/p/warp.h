#pragma once

#include "trace.h"
#include "capture_area.h"
#include "last_frame.h"
#include "../../dock_4k_scene.h"
#include <cstring>

namespace perf {
using namespace vitra;
using Pixels = synthetic4k::Image;
inline int widthOf(RECT r) { return r.right - r.left; }
inline int heightOf(RECT r) { return r.bottom - r.top; }
inline uint64_t pixels(RECT r) { return uint64_t(widthOf(r)) * heightOf(r); }

// Adapt dock.4k Source to variable extents. Same generated scene, producer
// texture, asynchronous Flush1 and event query. CI runs on Windows Server
// 2022+ with WARP. No capture, HWND, readback or file I/O in timed sections.
class Producer {
    const atrium::Gpu& gpu;
    winrt::com_ptr<ID3D11DeviceContext3> context;
    winrt::com_ptr<ID3D11Texture2D> still;
    winrt::com_ptr<ID3D11Query> complete;
    winrt::handle event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};

public:
    winrt::com_ptr<ID3D11Texture2D> frame;

    Producer(const Lens& lens, Tier t, const Pixels& desktop) :
        gpu(lens.gpu()), context(gpu.context.as<ID3D11DeviceContext3>())
    {
        if (!event) winrt::throw_last_error();
        Pixels scaled(size_t(t.width)*t.height);
        for (int y = 0; y < t.height; ++y)
            for (int x = 0; x < t.width; ++x)
                scaled[y*t.width+x] = desktop[(y*synthetic4k::height/t.height)*synthetic4k::width +
                                              x*synthetic4k::width/t.width];
        D3D11_TEXTURE2D_DESC desc{UINT(t.width), UINT(t.height), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                 {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
        const D3D11_SUBRESOURCE_DATA data{scaled.data(), UINT(t.width)*4, 0};
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, still.put()));
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, frame.put()));
        const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT};
        winrt::check_hresult(gpu.device->CreateQuery(&query, complete.put()));
    }

    void reset() const { context->CopyResource(frame.get(), still.get()); }
    void submit() const
    {
        context->End(complete.get());
        context->Flush1(D3D11_CONTEXT_TYPE_ALL, event.get());
    }
    void wait() const
    {
        check(WaitForSingleObject(event.get(), 5000) == WAIT_OBJECT_0, "WARP event timeout");
        const auto deadline = Clock::now() + std::chrono::seconds(5);
        for (;;) {
            const auto status = context->GetData(complete.get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            winrt::check_hresult(status);
            if (status == S_OK) return;
            check(Clock::now() < deadline, "WARP completion timeout");
            SwitchToThread();
        }
    }
    void scroll(RECT r, int shift, bool vertical = false) const
    {
        const int length = vertical ? heightOf(r) : widthOf(r);
        shift %= length;
        for (int offset : {0, length - shift}) {
            if (offset == length) break;
            const int start = offset ? 0 : shift, end = offset ? shift : length;
            D3D11_BOX box{UINT(r.left), UINT(r.top), 0, UINT(r.right), UINT(r.bottom), 1};
            if (vertical) {
                box.top += start;
                box.bottom = r.top + end;
            } else {
                box.left += start;
                box.right = r.left + end;
            }
            context->CopySubresourceRegion(frame.get(), 0, r.left + (vertical ? 0 : offset),
                r.top + (vertical ? offset : 0), 0, still.get(), 0, &box);
        }
    }

    Pixels read(ID3D11Texture2D* image) const
    {
        D3D11_TEXTURE2D_DESC d{};
        image->GetDesc(&d);
        d.BindFlags = d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        winrt::com_ptr<ID3D11Texture2D> stage;
        winrt::check_hresult(gpu.device->CreateTexture2D(&d, nullptr, stage.put()));
        context->CopyResource(stage.get(), image);
        Pixels data(size_t(d.Width)*d.Height);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        winrt::check_hresult(context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &mapped));
        for (UINT y = 0; y < d.Height; ++y)
            std::memcpy(data.data() + size_t(y)*d.Width,
                        static_cast<const BYTE*>(mapped.pData) + y*mapped.RowPitch, d.Width*4);
        context->Unmap(stage.get(), 0);
        return data;
    }
};
} // namespace perf
