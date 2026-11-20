#!/usr/bin/env python3
"""Generate the default Xenos shader pair for the native renderer.

The pixel shader is compiled from src/xbox360/shaders/x360.frag through xSDK's
GLSL pipeline.  The vertex shader is hand-assembled in the same way as the
xSDK's own triangle and texture samples: it fetches the clip-space position,
colour and UV and passes them through, with no push constants and no ALU.

xsc-compiled vertex shaders produced no geometry on Xenos (see
docs/TESTING.md), so this generator keeps vertex microcode under explicit
control.  Positions are transformed to clip space by the renderer before they
are uploaded.

Usage: gen_default_shaders.py --output HEADER --xsdk-root DIR [--glslang PATH]
       FRAG
"""

import argparse
import struct
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
parser.add_argument("--output", type=Path, required=True)
parser.add_argument("--xsdk-root", type=Path, required=True)
parser.add_argument("--glslang", help="glslang binary, by default the one on PATH")
parser.add_argument("frag", type=Path, help="the default pixel shader GLSL")
args = parser.parse_args()

XSDK = args.xsdk_root.resolve()
sys.path.insert(0, str(XSDK / "tools"))
sys.path.insert(0, str(XSDK / "xenos-toolchain"))

import build_shaders as bs  # noqa: E402
import gen_triangle_shaders as tri  # noqa: E402
import xdis.container as container_mod  # noqa: E402
from gen_triangle_shaders import ce, enc, xu  # noqa: E402

# Xenos vertex fetch formats (xenia:src/xenia/gpu/xenos.h), and the component
# selectors that turn a FLOAT3 into xyz1 and a FLOAT2 into xy01.
FORMAT_FLOAT2 = 37
FORMAT_FLOAT3 = 57
FORMAT_FLOAT4 = 38
DEST_XY01 = 0 | 1 << 3 | 4 << 6 | 5 << 9
DEST_XYZ1 = 0 | 1 << 3 | 2 << 6 | 5 << 9
# Two bits per instruction in a control flow's sequence: bit 2*i marks fetch i.
# Slots 3, 4 and 5 are all vfetch_full, so bits 0, 2 and 4 are set.
SEQUENCE_THREE_FETCHES = 0b010101
VERTEX_CACHE_THREE_FETCHES = 0b111
USAGE_POSITION = 0
USAGE_TEXCOORD = 5
USAGE_COLOR = 10

POSITION_REGISTER = 1
COLOR_REGISTER = 2
UV_REGISTER = 3
EXPORT_INTERPOLATOR_0 = 0
EXPORT_INTERPOLATOR_1 = 1


def fetch(dest, fmt, swizzle):
    """A vfetch template; xsdk_shader_set_vertex_layout patches format, stride and offset."""
    return enc.build_vfetch_full(
        src=tri.INDEX_REGISTER, src_swizzle=0, dest=dest, dest_swizzle=swizzle, must_be_one=1,
        const_index=tri.VERTEX_FETCH_CONSTANT // 3, const_index_sel=tri.VERTEX_FETCH_CONSTANT % 3,
        data_format=fmt, is_signed=False, is_normalized=False, stride=0, offset=0)


def vertex_container():
    # Slots: 3, 4, 5 fetch; 6 exports oPos; 7, 8 export the two interpolators.
    control_flow = [
        tri.execute(3, 3, sequence=SEQUENCE_THREE_FETCHES, vc_hi=VERTEX_CACHE_THREE_FETCHES),
        enc.build_cf_alloc(alloc_type=tri.ALLOC_POSITION),
        tri.execute(6, 1),
        enc.build_cf_alloc(alloc_type=tri.ALLOC_INTERPOLATORS),
        tri.execute(7, 2, end=True),
    ]
    dwords = tri.pack(control_flow, [
        fetch(POSITION_REGISTER, FORMAT_FLOAT3, DEST_XYZ1),
        fetch(COLOR_REGISTER, FORMAT_FLOAT4, tri.DEST_XYZW),
        fetch(UV_REGISTER, FORMAT_FLOAT2, DEST_XY01),
        tri.export(tri.EXPORT_POSITION, POSITION_REGISTER),
        tri.export(EXPORT_INTERPOLATOR_0, COLOR_REGISTER),
        tri.export(EXPORT_INTERPOLATOR_1, UV_REGISTER),
    ])
    container = ce.build_container(
        "vertex", struct.pack(f">{len(dwords)}I", *dwords), constants=[],
        program_control=tri.program_control(vs_num_reg=UV_REGISTER, vs_resource=1, vs_export_count=1),
        context_misc=0,
        interpolators=[ce.Interpolator(EXPORT_INTERPOLATOR_0, USAGE_COLOR, 0),
                       ce.Interpolator(EXPORT_INTERPOLATOR_1, USAGE_TEXCOORD, 0)],
        vertex_elements=[ce.VertexElement(3, USAGE_POSITION, 0),
                         ce.VertexElement(4, USAGE_COLOR, 0),
                         ce.VertexElement(5, USAGE_TEXCOORD, 0)],
        creator=tri.CREATOR)
    d = container_mod.Container(container)
    disassembly = xu.disassemble(d.ucode_dwords, d.shader_type)
    return container, disassembly


def shader_lines(name, container, literals=None):
    words = struct.unpack(f">{len(container) // 4}I", container)
    lines = [f"static const uint32_t {name}_container[] = {{"]
    for i in range(0, len(words), bs.WORDS_PER_LINE):
        lines.append("\t" + ", ".join(f"0x{word:08X}" for word in words[i:i + bs.WORDS_PER_LINE]) + ",")
    lines += ["};", ""]
    table = "NULL"
    if literals:
        table = f"{name}_literals"
        lines.append(f"static const XsdkShaderLiteral {table}[] = {{")
        for reg, values in literals:
            lines.append(f"\t{{ {reg}, {{ {', '.join(repr(float(v)) + 'f' for v in values)} }} }},")
        lines += ["};", ""]
    lines += [f"static const XsdkBuiltShader {name} = {{", f"\t{name}_container, sizeof {name}_container, "
              f"XSDK_SHADER_{'VERTEX' if name.endswith('vert') else 'PIXEL'}, {table}, {len(literals or [])},", "};", ""]
    return lines


def main():
    glslang = args.glslang or bs.shutil.which("glslang")
    if not glslang:
        sys.exit("gen_default_shaders.py: no glslang; pass --glslang")

    vertex, disassembly = vertex_container()
    # Fail the build if the hand-assembled microcode is malformed: every fetch must survive.
    fetch_lines = [line for line in disassembly.splitlines() if "vfetch_full" in line]
    if len(fetch_lines) != 3 or "serialize" in disassembly or "add_sat" in disassembly:
        sys.exit("gen_default_shaders.py: vertex disassembly is not three clean fetches:\n" + disassembly)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    guard = Path(args.output.name).stem.upper()
    lines = [f"// Generated by tools/xbox360/gen_default_shaders.py from {args.frag.name}; don't edit.",
             f"#ifndef {guard}", f"#define {guard}", "", "#include <stdint.h>", "",
             '#include "xsdk/gpu.h"', '#include "xsdk/shader.h"', "", bs.COMMON]
    lines += shader_lines("x360_vert", vertex)
    with __import__("tempfile").TemporaryDirectory(dir=args.output.parent) as directory:
        frag = bs.spirv_of(glslang, args.frag, Path(directory))
        container, manifest, resources = bs.compile_shader(frag, args.frag)
        lines += bs.shader_lines("x360_frag", args.frag, container, manifest, resources)
    lines.append("#endif")
    args.output.write_text("\n".join(lines) + "\n", newline="\n")


if __name__ == "__main__":
    main()
