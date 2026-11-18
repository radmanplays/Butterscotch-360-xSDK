#!/usr/bin/env python3
"""Build a GameMaker-shader sidecar for the Xbox 360 port from a data.win.

GameMaker stores a shader as GLSL ES 1.00 source in its SHDR chunk (`attribute`,
`varying`, `texture2D`, `gl_FragColor`, and the built-in `gm_Matrices` / `MATRIX_*`
preamble). The Xenos has no runtime GLSL front end, so this tool translates each
shader to Vulkan GLSL, compiles it to SPIR-V with glslang, lowers the SPIR-V to a
Xenos container with xSDK's xsc (`libxsc.so`), and writes the containers plus the
constant/sampler/attribute map the renderer needs into one sidecar file,
`data.x360shaders`, placed next to `data.win` in the title directory.

Nothing derived from the game is written into the source tree: the sidecar holds
copyrighted shader-derived microcode and must not be committed. The tool only reads
the user's own data.win.

Usage:
    gm_shaders.py --xsdk-root /path/to/xsdk data.win [--out data.x360shaders]
    gm_shaders.py --selftest --xsdk-root /path/to/xsdk [--out data.x360shaders]

Requires glslang (glslangValidator/glslang on PATH or --glslang) and a built
`<xsdk-root>/build/host/libxsc.so` with the `xenos-toolchain` Python package.
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

# ===[ Sidecar format ]===
# Little-endian. See x360_gm_shaders.h for the reader's view of the same layout.
SIDECAR_MAGIC = b"B360SHDR"
SIDECAR_VERSION = 1

# Uniform types and roles, mirrored in x360_gm_shaders.h.
U_FLOAT, U_INT, U_BOOL = 0, 1, 2
ROLE_CUSTOM, ROLE_MATRICES, ROLE_FOG, ROLE_ALPHA_TEST_ENABLED, ROLE_ALPHA_REF = range(5)
ROLE_BY_NAME = {
    "gm_Matrices": ROLE_MATRICES,
    "gm_FogColour": ROLE_FOG,
    "gm_AlphaTestEnabled": ROLE_ALPHA_TEST_ENABLED,
    "gm_AlphaRefValue": ROLE_ALPHA_REF,
}

# The engine's fixed vertex format (src/xbox360/x360_renderer.c): position at 0,
# colour at 12, texture coordinate at 28, one stream, stride 36.
ENGINE_STRIDE = 36
SEMANTIC_OFFSET = {"POSITION": 0, "COLOR": 12, "TEXCOORD": 28}
# xSDK vertex formats, include/xsdk/shader.h.
VFORMAT = {"float": 0, "vec2": 1, "vec3": 2, "vec4": 3}
# xSDK usages.
USAGE = {"POSITION": 0, "COLOR": 10, "TEXCOORD": 5}

MATRIX_DEFINES = """#define MATRIX_VIEW 0
#define MATRIX_PROJECTION 1
#define MATRIX_WORLD 2
#define MATRIX_WORLD_VIEW 3
#define MATRIX_WORLD_VIEW_PROJECTION 4
#define MATRIX_MAX 5
"""

SAMPLER_TYPES = {"sampler2D", "sampler3D", "samplerCube", "sampler2DShadow"}

# The most registers a translated push block may take. The xsc register budget is 64
# floats a stage; leaving room for the shader's own temporaries.
MAX_PUSH_REGISTERS = 48

_DECL_RE = re.compile(
    r"^\s*(attribute|varying|uniform)\s+(?:(?:lowp|mediump|highp)\s+)?"
    r"(?P<type>[A-Za-z_][A-Za-z0-9_]*)\s+(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*"
    r"(?:\[\s*(?P<arr>[A-Za-z_0-9]+)\s*\])?\s*;\s*$"
)


class ShaderError(Exception):
    pass


def _strip_comments(line: str, in_block: list[bool]) -> str:
    """Remove // and /* */ comments so declaration matching sees real code."""
    out = []
    i = 0
    while i < len(line):
        if in_block[0]:
            j = line.find("*/", i)
            if j < 0:
                return ""
            in_block[0] = False
            i = j + 2
            continue
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            in_block[0] = True
            i += 2
            continue
        out.append(line[i])
        i += 1
    return "".join(out)


def _align(n: int, a: int) -> int:
    return (n + a - 1) // a * a


def _std430(typ: str, elements: int):
    """(size, stride, alignment, rows, columns) for one std430 block member.

    A Vulkan push_constant block without an explicit layout is std430, which is what
    xsc lays out: a scalar array packs tightly, so `float x[4]` is one register. This
    matches GameMaker's own uniform locations, so a flat array the game passes maps
    onto consecutive floats in the constant buffer.
    """
    m = re.match(r"mat([234])$", typ)
    if m:
        cols = int(m.group(1))
        size, align, rows, columns = cols * 16, 16, cols, cols
    elif typ in ("vec4", "ivec4", "bvec4"):
        size, align, rows, columns = 16, 16, 1, 4
    elif typ in ("vec3", "ivec3", "bvec3"):
        size, align, rows, columns = 12, 16, 1, 3
    elif typ in ("vec2", "ivec2", "bvec2"):
        size, align, rows, columns = 8, 8, 1, 2
    elif typ in ("float", "int", "bool"):
        size, align, rows, columns = 4, 4, 1, 1
    else:
        raise ShaderError("unsupported uniform type '%s'" % typ)
    stride = _align(size, align) if elements > 1 else size
    return stride * elements, stride, align, rows, columns


def _uniform_type(typ: str) -> int:
    if typ.startswith("int") or typ == "int":
        return U_INT
    if typ.startswith("bool") or typ == "bool":
        return U_BOOL
    return U_FLOAT


def _block_type(typ: str) -> str:
    """The type a uniform is declared with inside the constant block.

    The pinned xsc cannot load an integer or boolean constant ("integer Load must be a
    foldable local"), so those are declared float and converted back at each use.
    """
    if typ == "bool" or typ == "int":
        return "float"
    if typ.startswith("ivec") or typ.startswith("bvec"):
        return "vec" + typ[4:]
    return typ


def _block_use(name: str, typ: str) -> str:
    """The expression that replaces a use of a constant-block member in the body."""
    ref = "gm_u." + name
    if typ == "bool":
        return "(%s != 0.0)" % ref
    if typ == "int":
        return "int(%s)" % ref
    if typ.startswith("ivec") or typ.startswith("bvec"):
        return "%s(%s)" % (typ, ref)
    return ref


def _semantic_for(name: str) -> str | None:
    low = name.lower()
    if "position" in low:
        return "POSITION"
    if "colou" in low or "color" in low:
        return "COLOR"
    if "texcoord" in low or "texturecoord" in low or "uv" in low:
        return "TEXCOORD"
    return None


class Translated:
    def __init__(self):
        self.vertex = ""
        self.fragment = ""
        self.attributes = []   # (name, usage, format, offset)
        self.uniforms = []     # (name, stage, type, role, rows, cols, elements, byte_offset)
        self.samplers = []     # (name, binding)
        self.vs_block_bytes = 0
        self.fs_block_bytes = 0


def translate(name: str, vertex_src: str, fragment_src: str) -> Translated:
    """Translate a GameMaker shader pair to Vulkan GLSL for xsc."""
    if not vertex_src or not fragment_src:
        raise ShaderError("shader '%s' is missing a stage" % name)

    def scan(src: str):
        attrs, varyings, uniforms = [], [], []
        in_block = [False]
        for raw in src.splitlines():
            line = _strip_comments(raw, in_block).strip()
            m = _DECL_RE.match(line)
            if not m:
                continue
            kind, typ, uname, arr = m.group(1), m.group("type"), m.group("name"), m.group("arr")
            elements = 1
            if arr:
                if arr.isdigit():
                    elements = int(arr)
                elif uname == "gm_Matrices":
                    elements = 5
                else:
                    raise ShaderError("shader '%s': array size '%s' is not a literal" % (name, arr))
            if uname == "gm_Matrices":
                elements = 5
            entry = (typ, uname, elements)
            (attrs if kind == "attribute" else varyings if kind == "varying" else uniforms).append(entry)
        return attrs, varyings, uniforms

    vs_attrs, vs_vary, vs_unif = scan(vertex_src)
    fs_attrs, fs_vary, fs_unif = scan(fragment_src)
    if fs_attrs:
        raise ShaderError("shader '%s': fragment stage declares vertex attributes" % name)

    # Varying locations: the union, vertex order first, so both stages agree.
    vary_loc: dict[str, int] = {}
    for _, vname, _ in vs_vary + fs_vary:
        if vname not in vary_loc:
            vary_loc[vname] = len(vary_loc)
    if len(vary_loc) > 16:
        raise ShaderError("shader '%s': more than 16 varyings" % name)

    # Vertex attribute locations by semantic, matching the engine's vertex format.
    attr_loc: dict[str, int] = {}
    used_sem = set()
    result = Translated()
    for i, (typ, aname, elements) in enumerate(vs_attrs):
        if elements > 1:
            raise ShaderError("shader '%s': vertex attribute '%s' is an array" % (name, aname))
        sem = _semantic_for(aname)
        if sem is None or sem in used_sem:
            raise ShaderError(
                "shader '%s': vertex attribute '%s' has no engine semantic (only position, "
                "colour and texture coordinate are supplied)" % (name, aname))
        used_sem.add(sem)
        loc = {"POSITION": 0, "COLOR": 1, "TEXCOORD": 2}[sem]
        attr_loc[aname] = loc
        if typ not in VFORMAT:
            raise ShaderError("shader '%s': vertex attribute '%s' has unsupported type '%s'" % (name, aname, typ))
        result.attributes.append((aname, USAGE[sem], VFORMAT[typ], SEMANTIC_OFFSET[sem]))
    if vs_attrs and not used_sem >= {"POSITION", "COLOR"}:
        # A shader may drop the colour or texcoord, but the engine always feeds position.
        pass

    def split(unifs):
        block, samplers = [], []
        for typ, uname, elements in unifs:
            (samplers if typ in SAMPLER_TYPES else block).append((typ, uname, elements))
        return block, samplers

    vs_block, vs_samplers = split(vs_unif)
    fs_block, fs_samplers = split(fs_unif)

    # gm_Matrices is a GameMaker built-in: if the shader uses it without declaring it,
    # add it. It is always a mat4[5].
    if re.search(r"\bgm_Matrices\b", vertex_src) and not any(n == "gm_Matrices" for _, n, _ in vs_block):
        vs_block.insert(0, ("mat4", "gm_Matrices", 5))

    sampler_bindings: dict[str, int] = {}
    for _, sname, _ in vs_samplers + fs_samplers:
        if sname not in sampler_bindings:
            sampler_bindings[sname] = len(sampler_bindings)

    def layout(block):
        off = 0
        members = []
        for typ, uname, elements in block:
            size, stride, align, rows, cols = _std430(typ, elements)
            off = _align(off, align)
            # Each member is recorded as the float index its first component lands on, and the
            # distance in floats between array elements, so the renderer writes the constant
            # buffer directly without knowing the block's structure.
            members.append((uname, _block_type(typ), _uniform_type(typ), off, stride, rows, cols, elements))
            off += size
        return members, _align(off, 16)

    vs_members, vs_bytes = layout(vs_block)
    fs_members, fs_bytes = layout(fs_block)
    if vs_bytes // 16 > MAX_PUSH_REGISTERS or fs_bytes // 16 > MAX_PUSH_REGISTERS:
        raise ShaderError("shader '%s': push block is %d registers, over the %d allowed"
                          % (name, max(vs_bytes, fs_bytes) // 16, MAX_PUSH_REGISTERS))

    # Every non-sampler uniform becomes a member of the constant block, so a use in the body is
    # rewritten to the block member (with int/bool uses converted back from the float they are
    # stored as).
    block_subst = {}
    for typ, uname, _elements in vs_block + fs_block:
        block_subst[uname] = _block_use(uname, typ)
    sampler_names = set(sampler_bindings)

    def rewrite(src: str, stage: str):
        out = []
        in_block = [False]
        for raw in src.splitlines():
            if re.match(r"^\s*#version\b", raw):
                continue
            code = _strip_comments(raw, in_block)
            m = _DECL_RE.match(code.strip())
            if m:
                kind, typ, uname = m.group(1), m.group("type"), m.group("name")
                if kind == "attribute":
                    out.append("layout(location = %d) in %s %s;" % (attr_loc[uname], typ, uname))
                elif kind == "varying":
                    qual = "out" if stage == "vs" else "in"
                    out.append("layout(location = %d) %s %s %s;" % (vary_loc[uname], qual, typ, uname))
                else:  # uniform
                    if uname in sampler_names:
                        out.append("layout(binding = %d) uniform %s %s;"
                                   % (sampler_bindings[uname], typ, uname))
                    # non-sampler uniforms move to the push block
                continue
            body = raw
            for uname, repl in block_subst.items():
                body = re.sub(r"(?<![A-Za-z0-9_.])" + re.escape(uname) + r"\b", repl, body)
            body = re.sub(r"\bgl_FragColor\b", "gm_FragColor", body)
            body = re.sub(r"\btexture2DProj\b", "textureProj", body)
            body = re.sub(r"\btexture2DLod\b", "textureLod", body)
            body = re.sub(r"\btexture2DGradEXT\b", "textureGrad", body)
            body = re.sub(r"\btexture2D\b", "texture", body)
            body = re.sub(r"\btextureCube\b", "texture", body)
            out.append(body)
        return out

    def preamble(members, uses_frag_color):
        head = ["#version 450"]
        if "#define MATRIX_VIEW" not in vertex_src and "#define MATRIX_VIEW" not in fragment_src:
            head.append(MATRIX_DEFINES.rstrip("\n"))
        if members:
            head.append("layout(push_constant) uniform GMUniforms {")
            for uname, typ, _, _, _, _, _, elems in members:
                decl = typ + (" %s[%d]" % (uname, elems) if elems > 1 else " %s" % uname)
                head.append("    " + decl + ";")
            head.append("} gm_u;")
        if uses_frag_color:
            head.append("layout(location = 0) out vec4 gm_FragColor;")
        return head

    fs_uses_fc = bool(re.search(r"\bgl_FragColor\b", fragment_src))
    result.vertex = "\n".join(preamble(vs_members, False) + rewrite(vertex_src, "vs")) + "\n"
    result.fragment = "\n".join(preamble(fs_members, fs_uses_fc) + rewrite(fragment_src, "fs")) + "\n"

    for uname, _typ, utype, off, stride, rows, cols, elems in vs_members:
        result.uniforms.append((uname, 0, utype, ROLE_BY_NAME.get(uname, ROLE_CUSTOM),
                                rows, cols, elems, off // 4, stride // 4))
    for uname, _typ, utype, off, stride, rows, cols, elems in fs_members:
        result.uniforms.append((uname, 1, utype, ROLE_BY_NAME.get(uname, ROLE_CUSTOM),
                                rows, cols, elems, off // 4, stride // 4))
    result.samplers = sorted(sampler_bindings.items(), key=lambda kv: kv[1])
    result.vs_block_bytes = vs_bytes
    result.fs_block_bytes = fs_bytes
    return result


# ===[ data.win SHDR reader ]===

class DataWin:
    def __init__(self, path: str):
        with open(path, "rb") as f:
            self.buf = f.read()
        if self.buf[:4] != b"FORM":
            raise ShaderError("'%s' is not a GameMaker WAD (no FORM magic)" % path)
        self.chunks: dict[bytes, tuple[int, int]] = {}
        pos = 8
        while pos + 8 <= len(self.buf):
            cname = self.buf[pos:pos + 4]
            length = struct.unpack_from("<I", self.buf, pos + 4)[0]
            data = pos + 8
            if data + length > len(self.buf):
                break
            self.chunks.setdefault(cname, (data, length))
            pos = data + length

    def u32(self, off: int) -> int:
        return struct.unpack_from("<I", self.buf, off)[0]

    def string(self, off: int):
        if off == 0:
            return None
        end = self.buf.index(b"\x00", off)
        return self.buf[off:end].decode("utf-8", "replace")

    def strref(self, off: int):
        return self.string(self.u32(off))

    def shaders(self):
        if b"SHDR" not in self.chunks:
            return []
        base, _ = self.chunks[b"SHDR"]
        count = self.u32(base)
        out = []
        for i in range(count):
            ptr = self.u32(base + 4 + 4 * i)
            if ptr == 0:
                continue
            name = self.strref(ptr)
            q = ptr + 8
            es_v = self.strref(q); q += 4
            es_f = self.strref(q); q += 4
            out.append({"index": i, "name": name, "vertex": es_v, "fragment": es_f})
        return out


# ===[ Compilation ]===

def _load_xsc(xsdk_root: str):
    toolchain = os.path.join(xsdk_root, "xenos-toolchain")
    if not os.path.isdir(toolchain):
        raise ShaderError("'%s' does not look like an xSDK checkout (no xenos-toolchain)" % xsdk_root)
    sys.path.insert(0, toolchain)
    try:
        from xsc import native  # type: ignore
    except Exception as e:  # noqa: BLE001
        raise ShaderError("cannot import xsc.native from '%s': %s" % (toolchain, e)) from e
    if not os.path.exists(native.LIBRARY):
        raise ShaderError("libxsc.so not found at '%s' (build xSDK's host tools first)" % native.LIBRARY)
    return native


def _compile_stage(native, glslang: str, source: str, stage: str, workdir: str):
    path = os.path.join(workdir, "shader." + stage)
    with open(path, "w") as f:
        f.write(source)
    spv = os.path.join(workdir, stage + ".spv")
    proc = subprocess.run([glslang, "-V", path, "-o", spv], capture_output=True, text=True)
    if proc.returncode != 0:
        raise ShaderError("glslang failed for the %s stage:\n%s%s" % (stage, proc.stdout, proc.stderr))
    with open(spv, "rb") as f:
        spirv = f.read()
    try:
        container, manifest, resources = native.compile_spirv(spirv, 64, 64, optimize=True)
    except native.CompileError as e:
        raise ShaderError("xsc refused the %s stage (%s): %s"
                          % (stage, native.STATUS_NAMES[e.status], e)) from e

    push_reg = 0
    push_regs = 0
    samplers = {}
    for kind, set_, binding, reg, regs in resources:
        if kind == "push":
            push_reg, push_regs = reg, regs
        elif kind == "sampler":
            samplers[(set_, binding)] = reg

    literals = []
    for entry in manifest:
        if isinstance(entry, (tuple, list)) and len(entry) == 2 and isinstance(entry[0], int):
            values = entry[1]
            if isinstance(values, (tuple, list)) and len(values) == 4:
                literals.append((entry[0], tuple(float(v) for v in values)))
            else:
                raise ShaderError("unhandled xsc need for the %s stage: %r" % (stage, entry))
        else:
            raise ShaderError("unhandled xsc need for the %s stage: %r" % (stage, entry))
    return container, push_reg, push_regs, samplers, literals


def build_sidecar(shaders, glslang: str, native, out_path: str, verbose: bool = True):
    """Compile every shader and write the sidecar. Returns the number written."""
    entries = []
    skipped = []
    for sh in shaders:
        name = sh["name"] or ("shader_%d" % sh["index"])
        try:
            tr = translate(name, sh["vertex"], sh["fragment"])
            with tempfile.TemporaryDirectory() as wd:
                vs = _compile_stage(native, glslang, tr.vertex, "vert", wd)
                ps = _compile_stage(native, glslang, tr.fragment, "frag", wd)
        except ShaderError as e:
            skipped.append((name, str(e)))
            if verbose:
                print("skip %s: %s" % (name, e), file=sys.stderr)
            continue

        (vs_container, vs_push_reg, vs_push_regs, vs_samplers, vs_literals) = vs
        (ps_container, ps_push_reg, ps_push_regs, ps_samplers, ps_literals) = ps

        uniforms = list(tr.uniforms)  # (name, stage, type, role, rows, cols, elems, floatOffset, strideFloats)

        samplers = []
        for sname, binding in tr.samplers:
            reg = ps_samplers.get((0, binding))
            if reg is None:
                reg = vs_samplers.get((0, binding))
            if reg is None:
                raise ShaderError("shader '%s': sampler '%s' did not land in a fetch constant" % (name, sname))
            samplers.append((sname, reg))

        literals = [(0, r, v) for (r, v) in vs_literals] + [(1, r, v) for (r, v) in ps_literals]
        entries.append({
            "name": name,
            "attributes": tr.attributes,
            "vs": vs_container, "ps": ps_container,
            "vs_push_reg": vs_push_reg, "vs_push_regs": vs_push_regs,
            "ps_push_reg": ps_push_reg, "ps_push_regs": ps_push_regs,
            "uniforms": uniforms, "samplers": samplers, "literals": literals,
        })
        if verbose:
            print("compiled %s: vs %d B, ps %d B, %d uniform(s), %d sampler(s)"
                  % (name, len(vs_container), len(ps_container), len(uniforms), len(samplers)))

    _write_sidecar(out_path, entries)
    if verbose:
        print("wrote %s (%d shader(s)%s)"
              % (out_path, len(entries), ", %d skipped" % len(skipped) if skipped else ""))
    return len(entries), skipped


def _w_str(f, s: str):
    b = s.encode("utf-8")
    f.write(struct.pack("<I", len(b)))
    f.write(b)


def _write_sidecar(path: str, entries):
    with open(path, "wb") as f:
        f.write(SIDECAR_MAGIC)
        f.write(struct.pack("<I", SIDECAR_VERSION))
        f.write(struct.pack("<I", len(entries)))
        for e in entries:
            _w_str(f, e["name"])
            f.write(struct.pack("<I", len(e["attributes"])))
            for aname, usage, fmt, off in e["attributes"]:
                _w_str(f, aname)
                f.write(struct.pack("<III", usage, fmt, off))
            for key in ("vs", "ps"):
                blob = e[key]
                f.write(struct.pack("<I", len(blob)))
                f.write(blob)
            f.write(struct.pack("<IIII", e["vs_push_reg"], e["vs_push_regs"],
                                e["ps_push_reg"], e["ps_push_regs"]))
            f.write(struct.pack("<I", len(e["uniforms"])))
            for uname, stage, utype, role, rows, cols, elems, foff, stride in e["uniforms"]:
                _w_str(f, uname)
                f.write(struct.pack("<BBBB", stage, utype, role, 0))
                f.write(struct.pack("<IIII", rows, cols, elems, foff))
                f.write(struct.pack("<I", stride))
            f.write(struct.pack("<I", len(e["samplers"])))
            for sname, reg in e["samplers"]:
                _w_str(f, sname)
                f.write(struct.pack("<I", reg))
            f.write(struct.pack("<I", len(e["literals"])))
            for stage, reg, values in e["literals"]:
                f.write(struct.pack("<BBxx", stage, 0))
                f.write(struct.pack("<I", reg))
                f.write(struct.pack("<4f", *values))


# ===[ Self-test shaders ]===
# Synthetic GameMaker shaders in the documented dialect, so the pipeline can be
# exercised without game data. These are written by hand, not extracted from a game.
SELFTEST = [
    {
        "index": 0, "name": "selftest_passthrough",
        "vertex": """
// Simple passthrough vertex shader
attribute vec3 in_Position;
attribute vec4 in_Colour;
attribute vec2 in_TextureCoord;
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
void main() {
    vec4 object_space_pos = vec4(in_Position.x, in_Position.y, in_Position.z, 1.0);
    gl_Position = gm_Matrices[MATRIX_WORLD_VIEW_PROJECTION] * object_space_pos;
    v_vColour = in_Colour;
    v_vTexcoord = in_TextureCoord;
}
""",
        "fragment": """
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
uniform sampler2D gm_BaseTexture;
void main() {
    gl_FragColor = v_vColour * texture2D(gm_BaseTexture, v_vTexcoord);
}
""",
    },
    {
        "index": 1, "name": "selftest_grayscale",
        "vertex": """
attribute vec3 in_Position;
attribute vec4 in_Colour;
attribute vec2 in_TextureCoord;
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
void main() {
    gl_Position = gm_Matrices[MATRIX_WORLD_VIEW_PROJECTION] * vec4(in_Position, 1.0);
    v_vColour = in_Colour;
    v_vTexcoord = in_TextureCoord;
}
""",
        "fragment": """
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
uniform sampler2D gm_BaseTexture;
uniform float u_amount;
void main() {
    vec4 c = texture2D(gm_BaseTexture, v_vTexcoord) * v_vColour;
    float g = dot(c.rgb, vec3(0.299, 0.587, 0.114));
    gl_FragColor = vec4(mix(c.rgb, vec3(g), u_amount), c.a);
}
""",
    },
    {
        "index": 2, "name": "selftest_arrays",
        "vertex": """
attribute vec3 in_Position;
attribute vec4 in_Colour;
attribute vec2 in_TextureCoord;
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
uniform vec4 u_colours[2];
uniform float u_values[4];
void main() {
    vec4 p = gm_Matrices[MATRIX_WORLD_VIEW_PROJECTION] * vec4(in_Position, 1.0);
    p.x += u_values[0] + u_values[3] + u_colours[1].x;
    gl_Position = p;
    v_vColour = in_Colour * u_colours[0];
    v_vTexcoord = in_TextureCoord;
}
""",
        "fragment": """
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
uniform sampler2D gm_BaseTexture;
void main() {
    gl_FragColor = v_vColour * texture2D(gm_BaseTexture, v_vTexcoord);
}
""",
    },
    {
        "index": 3, "name": "selftest_builtins",
        "vertex": """
attribute vec3 in_Position;
attribute vec4 in_Colour;
attribute vec2 in_TextureCoord;
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
void main() {
    gl_Position = gm_Matrices[MATRIX_WORLD_VIEW_PROJECTION] * vec4(in_Position, 1.0);
    v_vColour = in_Colour;
    v_vTexcoord = in_TextureCoord;
}
""",
        "fragment": """
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
uniform sampler2D gm_BaseTexture;
uniform vec4 gm_FogColour;
uniform bool gm_AlphaTestEnabled;
uniform float gm_AlphaRefValue;
void main() {
    vec4 c = v_vColour * texture2D(gm_BaseTexture, v_vTexcoord);
    if (gm_AlphaTestEnabled && c.a < gm_AlphaRefValue) discard;
    gl_FragColor = vec4(mix(c.rgb, gm_FogColour.rgb, gm_FogColour.a), c.a);
}
""",
    },
]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("data_win", nargs="?", help="path to data.win")
    ap.add_argument("--out", help="sidecar path (default: data.x360shaders next to data.win)")
    ap.add_argument("--xsdk-root", default=os.environ.get("XSDK_ROOT", ""),
                    help="xSDK checkout root (env XSDK_ROOT)")
    ap.add_argument("--glslang", default="glslang", help="glslang binary (default: glslang)")
    ap.add_argument("--selftest", action="store_true", help="compile the built-in synthetic shaders instead")
    args = ap.parse_args(argv)

    if not args.xsdk_root:
        print("error: --xsdk-root (or XSDK_ROOT) is required", file=sys.stderr)
        return 2
    try:
        native = _load_xsc(args.xsdk_root)
    except ShaderError as e:
        print("error: %s" % e, file=sys.stderr)
        return 2

    if args.selftest:
        # Write the throwaway sidecar to the temp directory so running the selftest never drops a
        # data.x360shaders into the working tree.
        out = args.out or os.path.join(tempfile.gettempdir(), "data.x360shaders")
        try:
            build_sidecar(SELFTEST, args.glslang, native, out)
        except ShaderError as e:
            print("error: %s" % e, file=sys.stderr)
            return 1
        return 0

    if not args.data_win:
        ap.error("data.win is required unless --selftest is given")
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(args.data_win)), "data.x360shaders")
    try:
        dw = DataWin(args.data_win)
        shaders = dw.shaders()
    except (ShaderError, OSError, ValueError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    if not shaders:
        print("no shaders in %s; nothing to do" % args.data_win)
        return 0
    print("%d shader(s) in %s" % (len(shaders), args.data_win))
    try:
        build_sidecar(shaders, args.glslang, native, out)
    except ShaderError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
