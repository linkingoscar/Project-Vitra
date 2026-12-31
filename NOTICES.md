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

## Atrium Desktop

Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors. MIT.
See third-party/atrium/LICENSE or Atrium-LICENSE.txt.

- https://github.com/wynter-yaxley/atrium-desktop/tree/faf3d9ed193ee2be855d8cd949109300a7730557
- https://github.com/wynter-yaxley/atrium-desktop/tree/8fda9ca385d057d7ec5875beffcb4621e05ae43d

The glass renderer, shaders and Dock sources are listed in third-party/atrium.json
and third-party/atrium-dock.json. Vitra also uses the touch gesture and capture
bounds headers verbatim and adapts the hover calculation for an independent row.

## MacDock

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
