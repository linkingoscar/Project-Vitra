"""Insert observation scopes into the test-only renderer, never the source file."""
from pathlib import Path
import sys


def instrument(source, *, widgets=False):
    def replace(anchor, new):
        nonlocal source
        if source.count(anchor) != 1:
            raise ValueError(f"Review I9.1 instrumentation anchor: {anchor}")
        source = source.replace(anchor, new)

    if widgets:
        paint = "if (!view.paint(pixels, face, GetFocus() == hwnd, colors)) return false;"
        replace(paint, "{ i91::Span paint(i91::Stage::Draw); " + paint + " }")
        replace("return UpdateLayeredWindow(",
                "i91::Span upload(i91::Stage::Upload);\n        return UpdateLayeredWindow(")
        return '#include "probe.h"\n' + source

    for method, stage in (("UpdateBackdrop", "Backdrop"), ("PrepareBackdrop", "Prepare"),
                          ("RenderGlassShapes", "Draw")):
        signature = f"void GlassRenderer::{method}("
        start = source.index(signature)
        anchor = source[start:source.index("\n{", start) + 2]
        replace(anchor, anchor + f"\n    i91::Span measure(i91::Stage::{stage});")

    mip = "gpu_.context->GenerateMips(roiSrv_.get());"
    replace(mip, "i91::mips(roi_.get());\n    i91::Span measureMips(i91::Stage::Mips);\n    " + mip)
    for surface, name in (("roi_", "roi"), ("edgeSource_", "edge")):
        anchor = "CopySubresourceRegion(" + surface + ".get(),"
        start = source.index(anchor)
        statement = source[source.rindex("\n", 0, start) + 1:source.index(";", start) + 1]
        replace(statement, statement + f"\n        i91::transfer(box, i91::Region::{name});")

    return '#include "probe.h"\n' + source


if __name__ == "__main__":
    path, output = map(Path, sys.argv[1:])
    names = {"glass_renderer.cpp": "marked_renderer.cpp", "widgets.cpp": "marked_widgets.cpp"}
    if output.resolve() == path.resolve() or output.name != names.get(path.name):
        raise ValueError("Only generate the marked test unit")
    output.write_text(instrument(path.read_text(encoding="utf-8"), widgets=path.name == "widgets.cpp"),
                      encoding="utf-8")
