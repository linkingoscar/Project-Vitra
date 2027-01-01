# Project Vitra licensing and source

Copyright (c) 2026 Project Vitra contributors

Project Vitra is free software under the GNU Affero General Public License,
version 3 only (AGPL-3.0-only), without any warranty, including merchantability
or fitness for a particular purpose. See LICENSE in the repository or
Vitra-AGPL.txt in a portable package. Third-party material retains its original
notices and terms. The permissions below do not extend to upstream brands.

Each Windows CI run offers Project-Vitra-source.zip alongside the binaries.
SOURCE.txt identifies the revision. The executable embeds this notice,
the source information and the licenses as RCDATA resources 102 through 108.
The source archive includes the build workflow and third-party manifests.

## E13 desktop integration

Atrium's launchpad and folder stack headers provide group edits, pagination,
drag thresholds and folder geometry. The Dock adapts GenieFlightStateMachine
reversal timing for a single DWM flight. MacDock contributes fit_box and
picker test cases, launcher ranking, initials, alias matching, subsequence
scoring and transpositions. Its calculator and unit conversions produce
display-only answers. Seelen UI's visiblePreviewTargets and tests informed
the clipped preview implementation. Lume's RepairDockTarget, version checks,
App Paths and shortcut rules are adapted for review-only candidates. Lume's
LampVertex and ClassicRow components are used in tests only.

The display identity implementation is original C++ informed by Seelen UI's
matching_paths, target_device_name and winrt_stable_id_for_target in
src/background/platform/monitor/windows/display_config.rs
(d8752dc30d600034c0e8d2e76b67d218daa458b2). Seelen's thumbnail lifetime,
MacDock's stale_restore_live and Atrium's layout test cases were behavioral
references. No additional upstream runtime or UI assets are distributed.

## E14 launcher and tray

The launcher uses Atrium Desktop's unmodified launchpad_category_rules.h
from 8fda9ca385d057d7ec5875beffcb4621e05ae43d (MIT). Its categories.h
adapts ClassifyLaunchpadPreset and MatchAumidToken from
native/core/shell/launchpad_categories.cpp for the available names and
package identifiers. Tests adapt cases from native/tests/launchpad_categories.cpp.
The tray calls ResolveTarget from the same revision's tray_target.h and
requires a unique runtime match before invocation. The license is in
third-party/atrium/LICENSE. Blob IDs are in third-party/modules.json.

## E13 integration tests

The independent test targets compile Atrium's launchpad_model.h,
launchpad_category_rules.h, folder_stack_layout.h, genie_mesh.h and tray_target.h,
and MacDock's calculator.rs unchanged at the MIT revisions below.
The Genie reversal case adapts
Atrium's native/tests/genie_mesh.cpp. The source paths and IDs are
recorded in third-party/modules.json. Tests compare against the reference
mesh without adding another animation engine to the shipping Dock.
The tray comparison keeps Vitra's stricter invocation checks. Neither
record nor executable matching alone can invoke a tray command.

## E12 Dock motion, coverage and glass

Vitra adapts the pinned MacDock motion, frame and surface routines for
pointer tracking and partial layered-window uploads. Lume's frame clock
also drives opacity and DWM effects. Atrium's easing, preview layout,
Genie timing and per-monitor window coverage inform the Dock host.
The MIT glass renderer and shader carry local edits for optional history
comparison, bounded mip generation, DPI scaling and adaptive edge lighting.
third-party/atrium.json records both the original and adapted blob IDs.

## E11 Dock integrations

The Dock adapts Atrium's display enumeration, Launchpad grid, Spotlight
ranking, folder stacks, loose icon packs, DWM previews and Genie row geometry
from the pinned Dock revision below. Seelen UI's resource model informs
local icon overrides. Tray preferences use the existing Seelen ordering policy.
The library stores no upstream app icons, packaged themes or other visual
assets. See third-party/atrium-dock.json and third-party/modules.json for
the exact source files, blob IDs and local destinations.

## Atrium Desktop

E15 uses the unmodified native/core/shell/taskbar_visibility.h for nested
temporary reveals. Vitra scopes the state to a single Shell generation.

Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors. MIT.
See third-party/atrium/LICENSE or Atrium-LICENSE.txt.

- https://github.com/wynter-yaxley/atrium-desktop/tree/faf3d9ed193ee2be855d8cd949109300a7730557
- https://github.com/wynter-yaxley/atrium-desktop/tree/8fda9ca385d057d7ec5875beffcb4621e05ae43d

The glass renderer, shaders and Dock sources are listed in third-party/atrium.json
and third-party/atrium-dock.json. Vitra also uses the touch gesture and capture
bounds headers verbatim and adapts the hover calculation for an independent row.

## MacDock

The E15 recovery tests use the unmodified MIT file
src/windowing/taskbar/recovery.rs at the pinned revision below, including
its original tests. The Vitra fixture supplies an isolated temporary path.
The record stores the original Shell flags only.

Copyright (c) 2026 Jayson Christopher Lim. MIT.
See third-party/licenses/MacDock.txt or MacDock-LICENSE.txt.

https://github.com/Yuniuy/MacDock/tree/e625164cd55a1fbdbfad41d4c06e86997a1f9d3d

Vitra adapts window cycling, launcher hints, visibility, strip sizing and damage
bounds to value types. The C++ row uses motion and geometry calculations ported
from Rust. The module tests include adapted examples.

## Seelen UI

eythaann and Seelen UI contributors. GNU AGPL version 3.
See LICENSE or Vitra-AGPL.txt. The application declares AGPL-3.0-or-later.

https://github.com/eythaann/Seelen-UI/tree/63c14f89965861fda4fc0b813757e6740df0c0de

Vitra adapts rectangle math and interpolation into one checked pixel model.
Tray sorting and promotion use an in-memory snapshot with session-scoped IDs.
No tray hook, registry storage or privileged service is included.

## Lume Desktop

Copyright (C) 2026 Lume 作者. GNU AGPL version 3.
See third-party/licenses/Lumedesktop.txt or Lumedesktop-LICENSE.txt.

https://github.com/HloongDev/Lumedesktop/tree/1883ecf9f3d69cd0bcfb52edbc2312d6b21b1d6f

The spring, island shape and widget snap headers are unmodified. Vitra adapts
popup placement and edge detection to inputs supplied by the caller.

## ZenDesktop

Lanbo and m417z. GNU GPL version 3. These parts retain their GPL terms.
See third-party/licenses/ZenDesktop.txt or ZenDesktop-LICENSE.txt.

https://github.com/Liset999/ZenDesktop/tree/ab5a07f126528fb5423dc2df08e58ecdb0ecc96e

Vitra isolates widget placement, corner resizing, resource counter arithmetic
and refresh scheduling from the Windows host. No Windhawk module, audio engine
or third-party visual assets are included.

## E4 changes

The E4 adaptations above were made by Project Vitra contributors on 2026-12-31.
See third-party/modules.json for source paths, revisions, Git blob IDs and
the destination of every copy or adaptation. Several modules are compiled
only in regression tests pending integration into the application.

## E7 changes

On 2026-12-31 Project Vitra contributors integrated the unmodified Lume
FrameClock and adapted frame handling from dock_window.cpp to Vitra's UI
thread and timeout fallback. Atrium's unmodified TaskbarVolumeWheel handles
high-resolution wheel input for paging and list navigation. Vitra does not
change audio volume. The sources use the Lume and Atrium revisions above.

## E8 changes

On 2026-12-31 Project Vitra contributors adapted Lume's material_page.cpp
and material_settings.cpp for the Win32 editor in native/host/material_editor.cpp.
The editor uses integer slider steps and keeps previews separate from the
applied profile. The MaterialApartment guard in native/capture adapts
Lume Desktop's native-rebuild/platform/windows/material/material_engine.cpp
for capture worker initialization and factory cache cleanup.
Vitra adapted MacDock's src/config/storage.rs for the
bounded JSON reader, writer lock and backup in crates/vitra-app/src/materials.rs.
Vitra stages changes until the renderer acknowledges them. The revisions
above and third-party/modules.json identify the original sources.

## E9 changes

The settings center adapts Lume Desktop's Dock page, navigation, rows and
canvas from native-rebuild/apps/settings-shell. Vitra uses its own Win32
controls and the drawing helpers shared with its Dock. MacDock's
src/config/codec.rs, src/dock/layout.rs and src/dock/preferences.rs inform
the profile migration, geometry and deferred icon resizing during preview.
The paths and pinned blobs are listed in third-party/modules.json.

## E10 changes

Project Vitra contributors adapted the Windows color preference and mixing
logic from Lume Desktop, popup roles from Atrium Desktop and luminance and
palette selection from Seelen UI in native/dock/theme.h. The settings shell,
menus and Dock share that palette. The UI also uses Lume's DockSummonEdge
at the work-area boundary. MacDock's temporary-file handling informs
crates/vitra-app/src/dock.rs. The synthetic benchmark uses ZenDesktop CPU
sampling. See third-party/modules.json for the corresponding source files,
Git revisions and licenses. The benchmark is excluded from the portable apps.

## Rust dependencies

These license texts accompany the versions locked in Cargo.lock.
The MIT option is used where available. The Unicode license also
applies to unicode-ident.

itoa 1.0.19, proc-macro2 1.0.113, quote 1.0.47, serde 1.0.228, serde_core 1.0.228, serde_derive 1.0.228, serde_json 1.0.154, serde_path_to_error 0.1.20, syn 2.0.119, unicode-ident 1.0.27, zmij 1.0.23

```text
Permission is hereby granted, free of charge, to any
person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the
Software without restriction, including without
limitation the rights to use, copy, modify, merge,
publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software
is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice
shall be included in all copies or substantial portions
of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF
ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT
SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

memchr 2.8.4

```text
The MIT License (MIT)

Copyright (c) 2015 Andrew Gallant

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

unicode-ident 1.0.27

```text
UNICODE LICENSE V3

COPYRIGHT AND PERMISSION NOTICE

Copyright © 1991-2023 Unicode, Inc.

NOTICE TO USER: Carefully read the following legal agreement. BY
DOWNLOADING, INSTALLING, COPYING OR OTHERWISE USING DATA FILES, AND/OR
SOFTWARE, YOU UNEQUIVOCALLY ACCEPT, AND AGREE TO BE BOUND BY, ALL OF THE
TERMS AND CONDITIONS OF THIS AGREEMENT. IF YOU DO NOT AGREE, DO NOT
DOWNLOAD, INSTALL, COPY, DISTRIBUTE OR USE THE DATA FILES OR SOFTWARE.

Permission is hereby granted, free of charge, to any person obtaining a
copy of data files and any associated documentation (the "Data Files") or
software and any associated documentation (the "Software") to deal in the
Data Files or Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, and/or sell
copies of the Data Files or Software, and to permit persons to whom the
Data Files or Software are furnished to do so, provided that either (a)
this copyright and permission notice appear with all copies of the Data
Files or Software, or (b) this copyright and permission notice appear in
associated Documentation.

THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF
THIRD PARTY RIGHTS.

IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS INCLUDED IN THIS NOTICE
BE LIABLE FOR ANY CLAIM, OR ANY SPECIAL INDIRECT OR CONSEQUENTIAL DAMAGES,
OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THE DATA
FILES OR SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall
not be used in advertising or otherwise to promote the sale, use or other
dealings in these Data Files or Software without prior written
authorization of the copyright holder.
```
