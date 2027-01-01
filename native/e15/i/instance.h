#pragma once

#include <windows.h>
#include <cstdint>

// Called after display preflight and before the startup journal. Returns 1
// for the owner or a verified satellite, 0 after requesting focus, -1 on error.
extern "C" int32_t __cdecl vg_claim_dock_instance(void);

namespace vitra::e15 {
// Coalesce requests until the next existing 200 ms UI state check. The
// receiver still rechecks all interaction gates, including presentation.
enum class Wake { Absent, Idle, Expired, Fresh };
Wake consumeActivation() noexcept;
} // namespace vitra::e15
