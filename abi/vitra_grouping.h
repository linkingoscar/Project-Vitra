#pragma once
#include <stdint.h>

/* Private, synchronous policy call. UTF-16 lengths exclude NUL. The only
   valid output is a one-based index into the supplied list, or zero.
   No addresses, PIDs or tokens may be retained by the callback. */
typedef struct VgGroupPath {
    const uint16_t* data;
    uint32_t length;
    uint32_t verified_parent;
} VgGroupPath;

typedef uint32_t (__cdecl *VgGroupingPolicy)(VgGroupPath child, const VgGroupPath* pins, uint32_t count);

#ifdef __cplusplus
extern "C" {
#endif
void __cdecl vg_register_grouping(VgGroupingPolicy policy);
#ifdef __cplusplus
}
#endif
