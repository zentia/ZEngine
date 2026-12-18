"""Emit host-language bindings from the ZHost C ABI IR (A6).

Every emitter consumes the SAME `abi_ir.parse_abi_header()` dict. Nothing about
types, parameter counts/order, enum values or x64 layout is hand-written here:
editing `ZHostABI.h` and re-running `ZHeaderTool.py bindings` is the only way
to change a binding. `bindings --check` makes that a build-time invariant.

Emitter-local *marshalling strategy* (which is language policy, not ABI data)
is confined to the two small tables below: which parameters are C# `out`, and
which ctypes fnptr field uses a callable callback type. The ABI itself stays
entirely in the header.

Blender precedent: `D:/blender/source/blender/makesrna/intern/rna_define.cc`
defines RNA once; `makesrna` then generates C API + Python bindings.
"""

from __future__ import annotations

import json
from typing import Any, Dict, List

GENERATOR = "ZHeaderTool.py bindings"

# ---- emitter-local marshalling policy ---------------------------------------
CS_OUT_PARAMS: Dict[str, set] = {
    "ZPluginLoad": {"out_host"},
    "ZHost_ComputeInterfaceGUID": {"out_guid"},
    "ZTexture_FromNative": {"out_tex"},
}
CS_FLAGS_ENUMS = {"ZCapabilityBit"}  # bit flags are stored in a uint64_t
PY_FNPTR_FIELDS: Dict[str, str] = {"ZHostDesc.log_cb": "LOGCB"}

CS_TYPES: Dict[str, str] = {
    "uint8_t": "byte", "int8_t": "sbyte", "uint16_t": "ushort",
    "int16_t": "short", "uint32_t": "uint", "int32_t": "int",
    "int": "int", "unsigned": "uint", "float": "float",
    "uint64_t": "ulong", "int64_t": "long", "double": "double",
    "size_t": "nuint", "void": "void", "void*": "IntPtr",
    "const void*": "IntPtr", "const char*": "IntPtr", "char*": "IntPtr",
    "fnptr": "IntPtr", "ZHandle": "IntPtr", "ZTextureHandle": "IntPtr",
    "ZRenderEventAndDataFunc": "IntPtr",
}

PY_TYPES: Dict[str, str] = {
    "uint8_t": "c_u8", "int8_t": "c_i8", "uint16_t": "c_u16",
    "int16_t": "c_i16", "uint32_t": "c_u32", "int32_t": "c_i32",
    "int": "c_i32", "unsigned": "c_u32", "float": "c_float",
    "uint64_t": "c_u64", "int64_t": "c_i64", "double": "c_double",
    "size_t": "c_size_t", "void": "None", "void*": "c_ptr", "const void*": "c_ptr",
    "const char*": "c_str", "char*": "c_str", "fnptr": "c_ptr",
    "ZHandle": "c_ptr", "ZTextureHandle": "c_ptr",
    "ZRenderEventAndDataFunc": "c_ptr",
}

TS_TYPES: Dict[str, str] = {
    "uint32_t": "number", "uint64_t": "number", "int": "number",
    "unsigned": "number", "float": "number", "double": "number",
    "size_t": "number", "void": "void", "void*": "ZPtr",
    "const void*": "ZPtr", "const char*": "string", "char*": "string",
    "fnptr": "ZPtr", "ZHandle": "ZPtr", "ZTextureHandle": "ZPtr",
}

MCP_TYPES: Dict[str, str] = {
    "uint32_t": "integer", "uint64_t": "integer", "int": "integer",
    "unsigned": "integer", "float": "number", "double": "number",
    "size_t": "integer", "const char*": "string", "char*": "string",
}


def _known_names(ir: Dict[str, Any]) -> Dict[str, str]:
    known: Dict[str, str] = {}
    for enum in ir["enums"]:
        known[enum["name"]] = "enum"
    for struct in ir["structs"]:
        known[struct["name"]] = "struct"
    for opaque in ir["opaque"]:
        known[opaque] = "opaque"
    for fnptr in ir["function_pointers"]:
        known[fnptr["name"]] = "fnptr"
    return known


def _pointer_base(ctype: str) -> str:
    base = ctype[:-1].strip()
    if base.startswith("const "):
        base = base[6:].strip()
    return base


def _cs_type(ctype: str, known: Dict[str, str]) -> str:
    if ctype in CS_TYPES:
        return CS_TYPES[ctype]
    if ctype.endswith("*"):
        return "IntPtr"
    kind = known.get(ctype)
    if kind == "enum":
        return "int"
    if kind == "struct":
        return ctype  # nested struct must be BY VALUE, never an IntPtr
    if kind in ("opaque", "fnptr"):
        return "IntPtr"
    raise ValueError("no C# mapping for %r" % ctype)


def _py_type(ctype: str, ir: Dict[str, Any]) -> str:
    if ctype in PY_TYPES:
        return PY_TYPES[ctype]
    if ctype.endswith("*"):
        return "ctypes.POINTER(%s)" % _py_type(_pointer_base(ctype), ir)
    if ctype in {s["name"] for s in ir["structs"]}:
        return ctype
    if ctype in {e["name"] for e in ir["enums"]}:
        return "c_i32"
    if ctype in ir["opaque"]:
        return "c_ptr"
    if ctype in {f["name"] for f in ir["function_pointers"]}:
        return "c_ptr"
    raise ValueError("no ctypes mapping for %r" % ctype)


def _ts_type(ctype: str, known: Dict[str, str]) -> str:
    if ctype in TS_TYPES:
        return TS_TYPES[ctype]
    if ctype.endswith("*"):
        return "ZPtr"
    kind = known.get(ctype)
    if kind == "enum":
        return "number"
    if kind == "struct":
        return ctype
    return "ZPtr"


# ---- C# ----------------------------------------------------------------------

def _short_enum_names(items: List[Dict[str, Any]]) -> Dict[str, str]:
    """Strip the C enum member prefix (ZResult_OK -> OK) for idiomatic C#."""
    names = [item["name"] for item in items]
    prefix = ""
    if len(names) > 1:
        import os
        common = os.path.commonprefix(names)
        cut = common.rfind("_")
        prefix = common[:cut + 1] if cut >= 0 else ""
    return {name: (name[len(prefix):] if prefix and name.startswith(prefix)
                   else name) for name in names}


def emit_csharp(ir: Dict[str, Any]) -> str:
    known = _known_names(ir)
    lines = [
        "// AUTO-GENERATED by %s. DO NOT EDIT." % GENERATOR,
        "// Source: %s (the single source of truth)." % ir["source"],
        "// Regenerate: ZHeaderTool.py bindings --header engine/Source/Runtime/Host/ZHostABI.h ...",
        "using System;",
        "using System.Runtime.InteropServices;",
        "",
        "namespace ZEngine.Host",
        "{",
    ]

    # Types are namespace-level (callers use bare ZHostDesc / ZResult.OK).
    for enum in ir["enums"]:
        short = _short_enum_names(enum["values"])
        if enum["name"] in CS_FLAGS_ENUMS:
            lines.append("    [Flags]")
            lines.append("    public enum %s : ulong" % enum["name"])
        else:
            lines.append("    public enum %s" % enum["name"])
        lines.append("    {")
        for item in enum["values"]:
            lines.append("        %s = %d," % (short[item["name"]], item["value"]))
        lines.append("    }")
        lines.append("")

    for struct in ir["structs"]:
        lines.append("    [StructLayout(LayoutKind.Sequential)]")
        lines.append("    public struct %s" % struct["name"])
        lines.append("    {")
        for field in struct["fields"]:
            if field["array"]:
                names = field["names"] or ["%s_%d" % (field["name"], i)
                                           for i in range(field["array"])]
                for name in names:
                    lines.append("        public %s %s;" %
                                 (_cs_type(field["ctype"], known), name))
            else:
                lines.append("        public %s %s;" %
                             (_cs_type(field["ctype"], known), field["name"]))
        lines.append("    }")
        lines.append("")

    for fnptr in ir["function_pointers"]:
        params = ", ".join("%s %s" % (_cs_type(p["ctype"], known), p["name"])
                           for p in fnptr["params"])
        lines.append("    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]")
        lines.append("    public delegate %s %s(%s);" %
                     (_cs_type(fnptr["ret"], known), fnptr["name"], params))
        lines.append("")

    lines += [
        "    public static partial class ZHostABI",
        "    {",
        "        public const uint ExpectedAbiVersion = 0x%08X;" % ir["abi_version"],
    ]
    for struct in ir["structs"]:
        lines.append("        public const int Expected%sSize = %d;" %
                     (struct["name"], struct["size"]))
    lines.append("")

    for func in ir["functions"]:
        params = []
        outs = CS_OUT_PARAMS.get(func["name"], set())
        for param in func["params"]:
            ctype, name = param["ctype"], param["name"]
            if ctype == "const char*":
                params.append("[MarshalAs(UnmanagedType.LPStr)] string %s" % name)
            elif ctype.endswith("*") and ctype not in ("void*", "const void*"):
                base = _cs_type(_pointer_base(ctype), known)
                keyword = "out" if name in outs else "ref"
                params.append("%s %s %s" % (keyword, base, name))
            else:
                params.append("%s %s" % (_cs_type(ctype, known), name))
        lines.append("        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]")
        lines.append("        public static extern %s %s(%s);" %
                     (_cs_type(func["ret"], known), func["name"], ", ".join(params)))
        lines.append("")

    lines += ["    }", "}", ""]
    return "\n".join(lines)


# ---- Python (ctypes) ---------------------------------------------------------

def emit_python(ir: Dict[str, Any]) -> str:
    lines = [
        "# AUTO-GENERATED by %s. DO NOT EDIT." % GENERATOR,
        "# Source: %s (the single source of truth)." % ir["source"],
        "# Import this module instead of re-declaring ZHost structs by hand.",
        "from __future__ import annotations",
        "",
        "import ctypes",
        "import enum",
        "",
        "c_u8 = ctypes.c_uint8", "c_i8 = ctypes.c_int8",
        "c_u16 = ctypes.c_uint16", "c_i16 = ctypes.c_int16",
        "c_u32 = ctypes.c_uint32", "c_i32 = ctypes.c_int",
        "c_u64 = ctypes.c_uint64", "c_i64 = ctypes.c_int64",
        "c_float = ctypes.c_float", "c_double = ctypes.c_double",
        "c_ptr = ctypes.c_void_p", "c_str = ctypes.c_char_p",
        "c_size_t = ctypes.c_size_t",
        "",
        "ZHOST_ABI_VERSION = 0x%X" % ir["abi_version"],
        "",
        "# Callback used by ZHostDesc.log_cb; other fnptr fields stay c_ptr.",
        "LOGCB = ctypes.CFUNCTYPE(None, c_ptr, c_i32, c_str, c_str)",
        "",
    ]
    for enum in ir["enums"]:
        lines.append("class %s(enum.IntEnum):" % enum["name"])
        for item in enum["values"]:
            lines.append("    %s = %d" % (item["name"], item["value"]))
        lines.append("")
        for item in enum["values"]:
            lines.append("%s = %d" % (item["name"], item["value"]))
        lines.append("")

    struct_names = [s["name"] for s in ir["structs"]]
    for struct in ir["structs"]:
        lines.append("class %s(ctypes.Structure):" % struct["name"])
        lines.append("    _fields_ = [")
        for field in struct["fields"]:
            key = "%s.%s" % (struct["name"], field["name"])
            special = PY_FNPTR_FIELDS.get(key)
            if special:
                ctype = special
            elif field["array"]:
                ctype = "%s * %d" % (_py_type(field["ctype"], ir), field["array"])
            else:
                ctype = _py_type(field["ctype"], ir)
            lines.append('        ("%s", %s),' % (field["name"], ctype))
        # Forward-only references would need _fields_ deferred; assert none.
        lines.append("    ]")
        lines.append("")

    lines.append("EXPECTED_SIZES = {")
    for struct in ir["structs"]:
        lines.append('    "%s": %d,' % (struct["name"], struct["size"]))
    lines.append("}")
    lines.append("")
    lines += [
        "def validate_layout():",
        '    """Fail fast if ctypes disagrees with the C header layout."""',
        "    if ctypes.sizeof(ctypes.c_void_p) != 8:",
        "        raise RuntimeError('ZHost ABI bindings target x64 only')",
        "    for name, expected in EXPECTED_SIZES.items():",
        "        actual = ctypes.sizeof(globals()[name])",
        "        if actual != expected:",
        "            raise RuntimeError('%s: ctypes %d != header %d' % (name, actual, expected))",
        "    return True",
        "",
        "# (export name, argtypes, restype) generated from the header.",
        "_SIGNATURES = [",
    ]
    for func in ir["functions"]:
        argtypes = ", ".join(_py_type(p["ctype"], ir) for p in func["params"])
        lines.append('    ("%s", [%s], %s),' %
                     (func["name"], argtypes, _py_type(func["ret"], ir)))
    lines += [
        "]",
        "",
        "def bind(dll):",
        '    """Apply argtypes/restype; skip exports this DLL does not provide."""',
        "    for name, argtypes, restype in _SIGNATURES:",
        "        fn = getattr(dll, name, None)",
        "        if fn is not None:",
        "            fn.argtypes = argtypes",
        "            fn.restype = restype",
        "    return dll",
        "",
        "# structs: %s" % ", ".join(struct_names),
        "",
    ]
    return "\n".join(lines)


# ---- TypeScript --------------------------------------------------------------

def emit_typescript(ir: Dict[str, Any]) -> str:
    known = _known_names(ir)
    lines = [
        "// AUTO-GENERATED by %s. DO NOT EDIT." % GENERATOR,
        "// Source: %s" % ir["source"],
        "// Declarations only: the C ABI is reached through the host's native bridge.",
        "",
        "export type ZPtr = number | bigint;",
        "export const ZHOST_ABI_VERSION = 0x%X;" % ir["abi_version"],
        "",
    ]
    for enum in ir["enums"]:
        lines.append("export enum %s {" % enum["name"])
        for item in enum["values"]:
            lines.append("  %s = %d," % (item["name"], item["value"]))
        lines.append("}")
        lines.append("")
    for struct in ir["structs"]:
        lines.append("export interface %s {" % struct["name"])
        for field in struct["fields"]:
            if field["array"]:
                names = field["names"] or ["%s_%d" % (field["name"], i)
                                           for i in range(field["array"])]
                for name in names:
                    lines.append("  %s: %s;" % (name, _ts_type(field["ctype"], known)))
            else:
                lines.append("  %s: %s;" %
                             (field["name"], _ts_type(field["ctype"], known)))
        lines.append("  readonly sizeof_x64: %d;" % struct["size"])
        lines.append("}")
        lines.append("")
    for func in ir["functions"]:
        params = ", ".join("%s: %s" % (p["name"], _ts_type(p["ctype"], known))
                           for p in func["params"])
        lines.append("export declare function %s(%s): %s;" %
                     (func["name"], params, _ts_type(func["ret"], known)))
    lines.append("")
    return "\n".join(lines)


# ---- GDScript ----------------------------------------------------------------

def emit_gdscript(ir: Dict[str, Any]) -> str:
    lines = [
        "# AUTO-GENERATED by %s. DO NOT EDIT." % GENERATOR,
        "# Source: %s" % ir["source"],
        "# Declaration-only: Godot needs a GDExtension before these can be called.",
        "class_name ZHostABI",
        "extends RefCounted",
        "",
        "const ZHOST_ABI_VERSION := 0x%X" % ir["abi_version"],
        "",
    ]
    for enum in ir["enums"]:
        for item in enum["values"]:
            lines.append("const %s := %d" % (item["name"], item["value"]))
        lines.append("")
    lines.append("# x64 sizeof of every ABI struct, for GDExtension layout checks.")
    lines.append("const STRUCT_SIZES := {")
    for struct in ir["structs"]:
        lines.append('    "%s": %d,' % (struct["name"], struct["size"]))
    lines.append("}")
    lines.append("")
    lines.append("# (name, parameter count) — kept in lockstep with the C header.")
    lines.append("const FUNCTION_SIGNATURES := {")
    for func in ir["functions"]:
        lines.append('    "%s": %d,' % (func["name"], len(func["params"])))
    lines.append("}")
    lines.append("")
    return "\n".join(lines)


# ---- MCP tool schema ---------------------------------------------------------

def emit_mcp_schema(ir: Dict[str, Any]) -> str:
    tools = []
    for func in ir["functions"]:
        properties, required = {}, []
        for param in func["params"]:
            ctype = param["ctype"]
            if ctype.endswith("*") and ctype not in ("void*", "const void*", "const char*"):
                schema = {"type": "object", "description": "pointer to %s" %
                          _pointer_base(ctype)}
            elif ctype.endswith("*"):
                schema = {"type": "string", "description": "opaque host pointer"}
            elif ctype in MCP_TYPES:
                schema = {"type": MCP_TYPES[ctype]}
            else:
                schema = {"type": "object", "description": "%s value" % ctype}
            properties[param["name"]] = schema
            required.append(param["name"])
        tools.append({
            "name": func["name"],
            "description": "ZHost C ABI v0.1 export (generated from %s)" % ir["source"],
            "inputSchema": {"type": "object", "properties": properties,
                            "required": required},
            "returns": _mcp_ret(func["ret"]),
        })
    document = {
        "generator": GENERATOR,
        "source": ir["source"],
        "abi_version": ir["abi_version"],
        "struct_sizes_x64": {s["name"]: s["size"] for s in ir["structs"]},
        "tools": tools,
    }
    return json.dumps(document, indent=2, sort_keys=True) + "\n"


def _mcp_ret(ctype: str) -> Dict[str, str]:
    if ctype == "void":
        return {"type": "null"}
    if ctype in MCP_TYPES:
        return {"type": MCP_TYPES[ctype]}
    if ctype == "const char*":
        return {"type": "string"}
    return {"type": "string", "description": "opaque handle / %s" % ctype}


EMITTERS = {
    "csharp": emit_csharp,
    "python": emit_python,
    "typescript": emit_typescript,
    "gdscript": emit_gdscript,
    "mcp": emit_mcp_schema,
}


def generate(ir: Dict[str, Any], targets: Dict[str, List[str]]) -> Dict[str, str]:
    """Return {output_path: content}; identical content for repeated targets."""
    output: Dict[str, str] = {}
    for language, paths in targets.items():
        if not paths:
            continue
        if language == "ir":
            content = json.dumps(ir, indent=2, sort_keys=True) + "\n"
        else:
            if language not in EMITTERS:
                raise ValueError("unknown binding target %r" % language)
            content = EMITTERS[language](ir)
        for path in paths:
            output[path] = content
    return output
