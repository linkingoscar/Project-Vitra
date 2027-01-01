#pragma once

#include "shell_tools/directory.h"
#include <stdexcept>
#include <utility>

namespace dock_fixture {
inline vitra::dock::stack::Batch waitBatch(vitra::dock::stack::Reader& reader, uint64_t request)
{
    const auto deadline = GetTickCount64() + 5000;
    do {
        if (auto batch = reader.take(request)) return std::move(*batch);
        Sleep(1);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("directory worker timeout");
}
} // namespace dock_fixture
