#pragma once

#include <stdint.h>

#define VG_ABI_VERSION 0x00030000u

/* Commands, SYNC flags, presets, events, states, blockers, reasons, return codes. */
/* ALLOW | RESUME asks the host to check consent. Only the host may consume
   an unexpired, monitor-bound session grant for the exact resume event. */
#define VG_SYNC 1u
#define VG_PREVIEW 2u
#define VG_APPLY 3u
#define VG_RETRY 4u
#define VG_INHIBIT 5u

#define VG_ALLOW 1u
#define VG_PAUSE 2u
#define VG_DEMO 4u
#define VG_HIDE 8u
#define VG_REDUCED 16u
#define VG_RESUME 32u

#define VG_CLEAR 0u
#define VG_FROST 1u

#define VG_STATE 1u
#define VG_APPLIED 2u
#define VG_REJECTED 3u
#define VG_QUIESCED 4u
#define VG_FAULT 5u
#define VG_INTENT 6u
#define VG_CLOSED 7u
#define VG_DOCK_CHANGED 8u
#define VG_DOCK_EDIT 9u
/* Coalesced wakeup. Read the latest generation via vg_dock_activity. */
#define VG_DOCK_ACTIVITY 10u
#define VG_MATERIAL 11u
#define VG_EDIT_PREVIEW 1u
#define VG_EDIT_APPLY 2u
#define VG_EDIT_CANCEL 3u
#define VG_EDIT_UNDO 4u
#define VG_EDIT_VISIBILITY 5u

/* Presentation settings travel with the corresponding edit or render command.
   The optional extension keeps the size and offsets of VgCmd unchanged. */
typedef struct VgDockStyle {
    uint32_t alignment, icon_dip, spacing, margin, intensity, visibility;
    uint32_t theme; /* 0 light, 1 dark, 2 follow system */
    uint32_t edge; /* 0 bottom, 1 top, 2 left, 3 right */
    uint32_t window_behavior; /* 0 cycle, 1 list, 2 hover previews */
} VgDockStyle;
#define VG_DOCK_STYLE_DEFAULT {0u, 44u, 18u, 12u, 100u, 0u, 0u, 0u, 0u}

/* 1..8 builtins, 16..55 explicit local bindings, >=256 session-only windows.
   Pin records are copied separately, never embedded in frame snapshots. */
#define VG_DOCK_VERSION 0x00030000u
#define VG_DOCK_ROLLBACK 1u
#define VG_DOCK_UNDO 0x400u
#define VG_DOCK_REPAIR 0x500u /* + approved slot, 16..55 */
typedef struct VgDockPin {
    uint64_t app;
    uint16_t label[64], source[1024], target[1024], args[2048], workdir[1024], model[132];
} VgDockPin;
typedef struct VgDockWindow {
    uint64_t app, token;
    uint32_t active, reserved;
    uint16_t label[64];
} VgDockWindow;
typedef struct VgDockInventory {
    uint32_t size, version, count, reserved;
    uint64_t revision;
    VgDockWindow windows[128];
} VgDockInventory;
typedef struct VgDockItem {
    uint64_t app;
    uint32_t flags, count; /* flags bit 0 pinned, bit 1 foreground */
    uint16_t label[64];
    /* Suggested next window at this revision. Zero disables cycling.
       Native input must revalidate this session token before activation. */
    uint64_t cycle_token;
} VgDockItem;
typedef struct VgDockScene {
    uint32_t size, version, count, reserved;
    uint64_t revision;
    VgDockItem items[40];
} VgDockScene;

#define VG_SOLID 0u
#define VG_STARTING 1u
#define VG_LIVE 2u
#define VG_STOPPING 3u
#define VG_HIDDEN 4u

#define VG_MANUAL 1u
#define VG_FULLSCREEN 2u
#define VG_LOCKED 4u
#define VG_SLEEP 8u
#define VG_DISPLAY 16u
#define VG_PRESENTATION 32u

#define VG_WANT_CLEAR 1u
#define VG_WANT_FROST 2u
#define VG_DENIED 3u
#define VG_DEVICE 4u
#define VG_EXCLUSION 5u
#define VG_REVOKED 6u
#define VG_STALE 7u
#define VG_SHUTDOWN 8u

#define VG_OK 0
#define VG_TIMEOUT 1
#define VG_INVALID (-1)
#define VG_VERSION (-2)
#define VG_EXPIRED (-3)
#define VG_BUSY (-4)
#define VG_CLOSING (-5)
#define VG_FAILED (-6)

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

uint32_t __cdecl vg_confirm_recovery(uint32_t dock);
uint64_t __cdecl vg_display_key(void);
/* Preflight before any Dock store. A negative result refuses a satellite.
   Profile scope returns -1 for quarantine, 0 for unmanaged hosts, 1 for
   a checked Dock. The key is a storage key, never a capture permission. */
int32_t __cdecl vg_prepare_displays(void);
/* After successful preflight, before any journal or store. 1 owns startup,
   0 requested focus of this session's existing Dock, -1 refused startup. */
int32_t __cdecl vg_claim_dock_instance(void);
int32_t __cdecl vg_profile_scope(uint64_t* key);
int32_t __cdecl vg_create(uint32_t abi, VgHost **out);
int32_t __cdecl vg_create_dock(uint32_t abi, const VgDockScene *initial, VgHost **out);
int32_t __cdecl vg_create_dock_with_pins(uint32_t abi, const VgDockScene *initial,
                                        const VgDockPin *pins, uint32_t count, VgHost **out);
int32_t __cdecl vg_dock_pin(VgHost *h, uint64_t app, VgDockPin *out);
int32_t __cdecl vg_dock_forget_pin(VgHost *h, uint64_t app);
/* Only an approved, subsequently removed binding can be restored. On a
   committed pin change replace the undo slot (0 clears it). */
int32_t __cdecl vg_dock_archive_pin(VgHost *h, uint64_t app);
int32_t __cdecl vg_dock_restore_pin(VgHost *h, uint64_t app, VgDockPin *out);
/* A repair changes only a previously approved binding. Read a staged proposal
   or its undo once and publish it only after durable replacement. */
int32_t __cdecl vg_dock_read_repair(VgHost *h, uint64_t app, uint32_t undo, VgDockPin *out);
int32_t __cdecl vg_dock_finish_repair(VgHost *h, uint64_t app, uint32_t commit);
int32_t __cdecl vg_dock_read(VgHost *h, VgDockInventory *out);
int32_t __cdecl vg_dock_set(VgHost *h, const VgDockScene *scene);
int32_t __cdecl vg_submit(VgHost *h, const VgCmd *cmd);
/* Opt-in. A VG_MATERIAL event carries an edit ticket in seq. Read the
   copied values before the next poll. Only terminal actions need a result. */
int32_t __cdecl vg_material_defaults(VgHost *h, const VgCmd *clear, const VgCmd *frost);
int32_t __cdecl vg_material_read(VgHost *h, uint64_t ticket, VgCmd *out);
int32_t __cdecl vg_material_finish(VgHost *h, uint64_t ticket, uint32_t success);
int32_t __cdecl vg_settings_read(VgHost *h, uint64_t ticket, VgCmd *out, VgDockStyle *style);
int32_t __cdecl vg_settings_submit(VgHost *h, const VgCmd *cmd, const VgDockStyle *style);
int32_t __cdecl vg_dock_style(VgHost *h, const VgDockStyle *saved);
int32_t __cdecl vg_poll(VgHost *h, uint32_t timeout_ms, VgEvent *out);
int32_t __cdecl vg_stop(VgHost *h, uint32_t timeout_ms);
int32_t __cdecl vg_destroy(VgHost **h);

#ifdef __cplusplus
}
#endif
