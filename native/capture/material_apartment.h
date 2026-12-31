// SPDX-License-Identifier: AGPL-3.0-only
// Adapted 2026-12-31 from Lume Desktop, Copyright (C) 2026 Lume 作者
// 1883ecf9f3d69cd0bcfb52edbc2312d6b21b1d6f
// native-rebuild/platform/windows/material/material_engine.cpp, MaterialApartment.
#pragma once

#include <winrt/base.h>
#include <mutex>

namespace vitra {
// Capture sessions can be stopped and restarted in a long-lived host. Release
// the projected factory references while the last worker's MTA is still alive.
class MaterialApartment {
    inline static std::mutex mutex;
    inline static unsigned users{};

public:
    MaterialApartment()
    {
        std::lock_guard lock(mutex);
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        ++users;
    }
    ~MaterialApartment()
    {
        std::lock_guard lock(mutex);
        if (--users == 0) winrt::clear_factory_cache();
        winrt::uninit_apartment();
    }
    MaterialApartment(const MaterialApartment&) = delete;
    MaterialApartment& operator=(const MaterialApartment&) = delete;
};
} // namespace vitra
