#pragma once

#include <windows.h>
#include <objbase.h>
#include <utility>

namespace vitra {

// Keep one MTA usage reference across capture workers, including the last
// worker's exit and any calls pumped by CoUninitialize on the UI thread.
// This owns no capture item, device or session. Those still die on the worker.
class DesktopApartment {
    HRESULT sta = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CO_MTA_USAGE_COOKIE cookie{};

public:
    DesktopApartment() = default;
    DesktopApartment(const DesktopApartment&) = delete;
    DesktopApartment& operator=(const DesktopApartment&) = delete;
    ~DesktopApartment() { close(); }

    HRESULT start()
    {
        if (FAILED(sta)) return sta;
        if (cookie) return S_FALSE;
        CO_MTA_USAGE_COOKIE next{};
        const auto hr = CoIncrementMTAUsage(&next);
        if (SUCCEEDED(hr)) cookie = next;
        return hr;
    }

    HRESULT close()
    {
        if (SUCCEEDED(std::exchange(sta, E_UNEXPECTED))) CoUninitialize();
        return cookie ? CoDecrementMTAUsage(std::exchange(cookie, nullptr)) : S_OK;
    }
};
} // namespace vitra
