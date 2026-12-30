#pragma once

#include <stdint.h>

#define VG_ABI_VERSION 0x00010000u

typedef struct VgHost VgHost;

typedef struct VgCmd {
    uint32_t size;
    uint32_t op;
    uint64_t seq;
    uint64_t epoch;
    uint32_t flags;
    uint32_t preset;
    float transparency;
    float blur;
    float refraction;
    float highlight;
    float dispersion;
    float radius;
    float edge;
    float shadow;
    uint32_t tint_rgb;
    uint32_t reserved;
} VgCmd;

typedef struct VgEvent {
    uint32_t size;
    uint32_t kind;
    uint64_t seq;
    uint64_t epoch;
    int32_t hr;
    uint32_t state;
    uint32_t blockers;
    uint32_t reason;
} VgEvent;

#ifdef __cplusplus
extern "C" {
#endif

int32_t __cdecl vg_create(uint32_t abi, VgHost **out);
int32_t __cdecl vg_submit(VgHost *h, const VgCmd *cmd);
int32_t __cdecl vg_poll(VgHost *h, uint32_t timeout_ms, VgEvent *out);
int32_t __cdecl vg_stop(VgHost *h, uint32_t timeout_ms);
int32_t __cdecl vg_destroy(VgHost **h);

#ifdef __cplusplus
}
#endif
