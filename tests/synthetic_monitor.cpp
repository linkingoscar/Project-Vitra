// Link-time replacement for monitor.cpp. This test host contains no WGC implementation.
#include "monitor.h"
#include "backdrop.h"
#include "desktop_prompt.h"

namespace vitra {

// Script two grants and then a denial. No OS consent prompts are automated.
bool confirmCapture(HWND input)
{
    static UINT_PTR count{};
    ++count;
    SetPropW(input, L"TestConsentRequests", reinterpret_cast<HANDLE>(count));
    return count <= 2;
}

struct MonitorCapture::State {
    winrt::handle ready;
    winrt::com_ptr<ID3D11Texture2D> texture;
    bool delivered{}, lose{}, closed{};
};

MonitorCapture::MonitorCapture(const atrium::Gpu& gpu, HMONITOR, int width, int height, HANDLE)
    : state(std::make_unique<State>())
{
    static int sessions = 0; // The second consent exercises an asynchronous Closed event.
    state->lose = ++sessions == 2;
    auto pixels = makeBackdrop(width, height, 1);
    const D3D11_TEXTURE2D_DESC desc{UINT(width), UINT(height), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(width) * 4, 0};
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, state->texture.put()));
    state->ready.attach(CreateWaitableTimerW(nullptr, FALSE, nullptr));
    winrt::check_bool(state->ready.get());
    LARGE_INTEGER due{};
    due.QuadPart = -1;
    winrt::check_bool(SetWaitableTimer(event(), &due, 0, nullptr, nullptr, FALSE));
}

MonitorCapture::~MonitorCapture() = default;
HANDLE MonitorCapture::event() const noexcept { return state->ready.get(); }
bool MonitorCapture::lost() const noexcept { return state->closed; }

bool MonitorCapture::take(const std::function<void(ID3D11Texture2D*)>& consume)
{
    if (state->delivered) {
        state->closed = true;
        throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
    }
    consume(state->texture.get());
    state->texture = nullptr;
    state->delivered = true;
    if (state->lose) {
        LARGE_INTEGER due{};
        due.QuadPart = -10000000; // One second from the first borrow.
        winrt::check_bool(SetWaitableTimer(event(), &due, 0, nullptr, nullptr, FALSE));
    }
    return true;
}

} // namespace vitra
