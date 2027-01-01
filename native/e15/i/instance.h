#pragma once

#include <windows.h>
#include <cstdint>

// Called after display preflight and before the startup journal. Returns 1
// for the owner or a verified satellite, 0 after requesting focus, -1 on error.
extern "C" int32_t __cdecl vg_claim_dock_instance(void);

namespace vitra::e15 {
// Borrowed until process exit. Null for satellites and non-Dock hosts.
HANDLE activationEvent() noexcept;

// Drain a wake even when interaction is forbidden. The UI must still check
// its current state before allowing focus. Never grants capture permission.
bool consumeActivation() noexcept;
} // namespace vitra::e15
