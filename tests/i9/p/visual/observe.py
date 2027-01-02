"""Observe synthetic WARP frames outside the performance run, never a screen.

Each PNG is one ordered triptych (input | glass | final) in physical pixels.
No renderer or injected flags are consulted to decide which check tripped.
"""
import cmath
import csv
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib

DPI = (100, 125, 150, 200)
GROUPS = ("normal", "flat", "frozen", "moved")
FRAMES = range(8)
INJECT = range(3, 6)
LIMITS = dict(central_noise_dip=1, zero_bend_dip=1, min_bend_dip=4, max_bend_dip=11,
              anchor_px=1, delay_frames=0, min_signal=16)
COLUMNS = ("face", "dpi_pct", "group", "input", "submit", "pointer_x", "displayed",
           "center_dip", "edge_dip", "bend_dip", "anchor_dx_px", "anchor_dy_px",
           "expected", "observed", "png", "sha256")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def png(path, w, h, *planes):
    """Lossless RGB export. Every input plane is already composited over opaque pixels."""
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    header = struct.pack(">IIBBBBB", w*len(planes), h, 8, 2, 0, 0, 0)
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for image in planes:
            row = image[y*w*4:(y+1)*w*4]
            rgb = bytearray(w*3)
            rgb[::3], rgb[1::3], rgb[2::3] = row[2::4], row[1::4], row[::4]
            rows.extend(rgb)
    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows, 2)) + chunk(b"IEND", b""))
    path.write_bytes(data)
    return digest(data)


class View:
    def __init__(self, face, dpi):
        self.dock = face == "dock"
        self.scale = dpi/100
        self.w, self.h = self.px(600), self.px(216 if self.dock else 320)
        width = self.px(464 if self.dock else 440)
        self.left = (self.w - width + int(not self.dock))//2
        self.right = self.left + width
        if self.dock:
            self.bottom = self.h - self.px(20) - self.px(12)
            self.top = self.bottom - self.px(80)
        else:
            self.top = (self.h - self.px(250) + 1)//2
            self.bottom = self.top + self.px(250)
        self.rect = self.left, self.top, self.right, self.bottom

    def px(self, dip):
        return math.floor(dip*self.scale + .5)

    def read(self, stream):
        size = self.w*self.h*4
        data = stream.read(size)
        require(len(data) == size, "short BGRA image")
        return data

    def pixel(self, image, x, y):
        i = (y*self.w + x)*4
        return image[i:i+3]

    def number(self, image):
        y = self.bottom - self.px(3)
        levels = [self.pixel(image, self.left + self.px(214+12*b), y)[1] for b in range(5)]
        require(levels[0] < 90 and levels[4] > 170 and all(abs(c-128) > 32 for c in levels),
                f"unreadable frame cells {levels}")
        return sum((level > 128) << bit for bit, level in enumerate(levels[1:4]))

    def phase(self, image, y):
        # The first harmonic of three complete periods rejects a DC tint,
        # contrast changes and the second, crossing family of grid lines.
        x, period = self.left + self.px(80), self.px(32)
        start = 4*(y*self.w + x) + 1
        green = image[start:start + 12*period:4]
        z = sum(v * cmath.exp(-2j*math.pi*i/period) for i, v in enumerate(green))/len(green)
        require(abs(z) >= LIMITS["min_signal"], f"lost grid contrast {abs(z):.3f}")
        return z

    def displacement(self, source, image, y):
        return cmath.phase(self.phase(image, y)/self.phase(source, y))*32/(2*math.pi)

    def anchor(self, image):
        x = self.right - self.px(90)
        y = self.top - self.px(25) if self.dock else self.bottom - self.px(45)
        # Check both the cross and the V baseline on the final image.
        marks = [(n, 0, b"\x8b\x00\xff") for n in range(-5, 6)]
        marks += [(0, n, b"\x8b\x00\xff") for n in range(-5, 6)]
        marks += [(17 + sign*n, -n, b"\x8f\xfb\x00") for n in range(6) for sign in (-1, 1)]
        found = [(dx, dy) for dx in range(-5, 6) for dy in range(-5, 6)
                 if all(self.pixel(image, x+dx+i, y+dy+j) == color for i, j, color in marks)]
        require(len(found) == 1, f"missing or duplicate anchor {found}")
        return found[0]

    def product_ink(self, plate, image):
        # The calibration marks alone cannot prove that product ink ran.
        # Look for the Dock's first tile or the circular panel status lamp.
        x, y = self.left, self.top
        a, b = (47, 40) if self.dock else (30, 28)
        return {(i, j): self.pixel(image, i, j)
                for i in range(x+self.px(a-11), x+self.px(a+11))
                for j in range(y+self.px(b-11), y+self.px(b+11))
                if self.pixel(image, i, j) != self.pixel(plate, i, j)}

    def observe(self, sources, plate, image, frame):
        displayed = self.number(plate)
        require(self.number(image) == displayed, "marker covered or altered by composition")
        require(displayed < len(sources), "unseen source ID")
        source = sources[displayed]
        # Inspect the actual Lens result. For Dock this precedes the icon
        # window. The standalone panel already carries D2D controls, so use
        # uncovered regions after composition and check the separate plate.
        actual = plate if self.dock else image
        center_y, edge_y = (self.top+self.bottom)//2, self.top+self.px(4)
        if not self.dock:
            for y in (center_y, edge_y):
                begin = (y*self.w + self.left + self.px(80))*4
                end = begin + self.px(96)*4
                require(actual[begin:end] == plate[begin:end], "panel optical band changed")
        center = self.displacement(source, actual, center_y)
        edge = self.displacement(source, actual, edge_y)
        bend = edge - center
        require(abs(center) <= LIMITS["central_noise_dip"], f"unregistered center {center:.3f}")
        dx, dy = self.anchor(image)
        require(len(self.product_ink(plate, image)) >= 40, "missing product foreground")
        reasons = []
        if abs(bend) <= LIMITS["zero_bend_dip"]:
            reasons.append("flat")
        elif not LIMITS["min_bend_dip"] <= bend <= LIMITS["max_bend_dip"]:
            raise ValueError(f"ambiguous grid displacement {bend:.3f} DIP")
        if abs(displayed - frame) > LIMITS["delay_frames"]:
            reasons.append("frozen")
        if max(abs(dx), abs(dy)) > LIMITS["anchor_px"]:
            reasons.append("moved")
        return (displayed, round(center, 4), round(edge, 4), round(bend, 4),
                dx, dy, "+".join(reasons) or "normal")


def check_face(stream, records, folder, face, dpi, writer, summary):
    view = View(face, dpi)
    solid = view.read(stream)
    # The fallback has no source; require the solid fill and foreground.
    colors = {view.pixel(solid, x, y) for y in range(view.top, view.bottom, 3)
              for x in range(view.left, view.right, 3)}
    require(len(colors) > 8, "missing solid state or contents")
    solid_path = folder/f"{face}-{dpi}-solid.png"
    summary["solid"][solid_path.name] = png(solid_path, view.w, view.h, solid)
    sources, originals = [], []
    for group in GROUPS:
        observed, bends = [], []
        for i in FRAMES:
            row = next(records)
            pointer = view.left + view.px(60 + 37*i)
            require((row["face"], row["group"], int(row["frame"]), int(row["submit"]),
                     int(row["pointer"])) == (face, group, i, i+1, pointer), "out-of-order submission")
            require(tuple(int(row[k]) for k in ("w", "h", "left", "top", "right", "bottom")) ==
                    (view.w, view.h, *view.rect), "unexpected product geometry")
            raw, plate, final = (view.read(stream) for _ in range(3))
            path = folder/f"{face}-{dpi}-{group}-{i:02}.png"
            checksum = png(path, view.w, view.h, raw, plate, final)
            require(view.number(raw) == i, "wrong input ID")
            require(view.pixel(final, pointer, view.px(7)) == b"\x49\x25\x16", "pointer stalled")
            if group == "normal":
                sources.append(raw)
                originals.append((digest(plate), view.product_ink(plate, final)))
            else:
                require(raw == sources[i], "input mismatch across groups")

            values = view.observe(sources, plate, final, i)
            reason = values[-1]
            observed.append(reason)
            bends.append(values[3])
            expected = group if i in INJECT else "normal"
            writer.writerow((face, dpi, group, i, i+1, pointer, *values[:-1],
                             expected, reason, path.name, checksum))
            require(reason == expected, f"{path.name}: expected {expected}, measured {values}")
            if expected in ("normal", "moved"):
                require(digest(plate) == originals[i][0], "unexpected change to backdrop")
            if expected == "moved":
                reference = originals[i][1]
                moved = sum(view.pixel(final, x+3, y) == value for (x, y), value in reference.items())
                require(values[4:6] == (3, 0) and moved >= 20, "foreground did not move with anchor")

        first = next((i for i, reason in enumerate(observed) if reason != "normal"), None)
        recovery = next((i for i in FRAMES if first is not None and i > first and
                         observed[i] == "normal"), None)
        summary["groups"].append(dict(face=face, dpi=dpi, group=group, rect=view.rect,
                                      first_fault=first, first_recovery=recovery, observed=observed))
        print(f"{face} {dpi}% {group} n=8 bend_dip={min(bends):.2f}..{max(bends):.2f} "
              f"first={first} recovery={recovery}", flush=True)


def main(exe, output, revision, config):
    exe, folder = Path(exe).resolve(), Path(output)
    folder.mkdir(parents=True, exist_ok=True)
    manifest = folder/"summary.json"
    manifest.unlink(missing_ok=True)
    summary = dict(revision=revision or "local", config=config, test_sha256=digest(exe.read_bytes()),
                   observer_sha256=digest(Path(__file__).read_bytes()), limits=LIMITS,
                   trajectory="oblique-grid-v1", frames=list(FRAMES), injection=list(INJECT),
                   planes=["synthetic input", "glass without foreground", "offscreen composite"],
                   evidence="WARP Lens.drawDesktop, synthetic only. Submission IDs do not measure DWM.",
                   solid={}, groups=[])
    table = folder/"frames.csv"
    with table.open("w", encoding="utf-8", newline="") as csv_out:
        writer = csv.writer(csv_out)
        writer.writerow(COLUMNS)
        for dpi in DPI:
            with TemporaryDirectory() as scratch:
                subprocess.run([exe, str(dpi)], cwd=scratch, check=True, timeout=30)
                with (Path(scratch)/"visual.bin").open("rb") as stream, \
                     (Path(scratch)/"visual.csv").open(encoding="ascii", newline="") as meta:
                    records = csv.DictReader(meta)
                    for face in ("dock", "panel"):
                        check_face(stream, records, folder, face, dpi, writer, summary)
                    require(not stream.read(1) and not next(records, None), "unexpected extra frame")
    summary["frames_sha256"] = digest(table.read_bytes())
    manifest.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print("03P visual: 32 groups, 256 ordered triptychs, 8 solid frames, zero misclassifications")


if __name__ == "__main__":
    main(*sys.argv[1:])
