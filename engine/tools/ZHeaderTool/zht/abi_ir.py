"""Parse the ZHost **C** ABI header into a language-neutral JSON IR (A6).

`zht/parser.py` is a token-level parser for ZCLASS-annotated C++ headers.
`ZHostABI.h` is different: it is plain C, has no reflection macros, and is the
one contract every host consumes. Reusing the ZCLASS parser here would force
fake annotations into a pure-C header, so A6 gives ZHeaderTool a second,
narrow front-end that reads the C declarations directly. Both front-ends feed
the same tool and the same "generated, never hand-edited" policy.

Single source of truth: `engine/Source/Runtime/Host/ZHostABI.h`.
Everything the emitters know (types, parameter counts, x64 layout, enum values)
comes from this IR. Blender's makesrna (`D:/blender/source/blender/makesrna/
intern/rna_define.cc`) is the design precedent: one RNA definition, many
generated bindings.

Only stdlib. Python 3.9+.
"""

from __future__ import annotations

import ast
import re
from typing import Any, Dict, List, Optional, Tuple

# x64 / LLP64 primitive layout: (size, alignment).
PRIMITIVES: Dict[str, Tuple[int, int]] = {
    "uint8_t": (1, 1), "int8_t": (1, 1), "unsigned char": (1, 1),
    "uint16_t": (2, 2), "int16_t": (2, 2),
    "uint32_t": (4, 4), "int32_t": (4, 4), "int": (4, 4),
    "unsigned": (4, 4), "float": (4, 4),
    "uint64_t": (8, 8), "int64_t": (8, 8),
    "double": (8, 8), "size_t": (8, 8),
}

PRIMITIVE_ALIASES = {
    "ZHandle": "void*", "ZTextureHandle": "void*",
    "ZRenderEventAndDataFunc": "void*",
}

_ENUM_RE = re.compile(r"typedef\s+enum\s+(\w+)\s*\{(.*?)\}\s*(\w+)\s*;", re.S)
_STRUCT_RE = re.compile(r"typedef\s+struct\s+(\w+)\s*\{(.*?)\}\s*(\w+)\s*;", re.S)
_OPAQUE_RE = re.compile(r"typedef\s+struct\s+(\w+)\s*\*\s*(\w+)\s*;")
# [^;{}] keeps the match inside a single typedef: without it, a struct's
# `void (*on_event)(...)` field would be swallowed as a bogus typedef.
_FNPTR_RE = re.compile(
    r"typedef\s+([^;{}]*?)\(\s*\*\s*(\w+)\s*\)\s*\(([^;{}]*?)\)\s*;", re.S)
_FUNC_RE = re.compile(r"ZHOST_API\s+(.*?);", re.S)
_DEFINE_RE = re.compile(r"^\s*#define\s+(\w+)\s+(.+?)\s*$", re.M)
_META_RE = re.compile(
    r"//\s*ZHT_ARRAY_NAMES\(([\w.]+)\)\s*:\s*([A-Za-z0-9_,\s]+?)\s*$", re.M)
_FNPTR_FIELD_RE = re.compile(r"^(.*?)\(\s*\*\s*(\w+)\s*\)\s*\((.*)\)\s*$", re.S)
_ARRAY_FIELD_RE = re.compile(r"^(.*?)\s+(\w+)\s*\[([^\]]+)\]\s*$", re.S)
_PLAIN_FIELD_RE = re.compile(r"^(.*?)([A-Za-z_]\w*)\s*$", re.S)


class AbiParseError(ValueError):
    pass


def strip_comments(text: str) -> str:
    """Remove // and /* */ comments, preserving newlines and string literals."""
    out: List[str] = []
    i, n, state = 0, len(text), "code"
    while i < n:
        if state == "code":
            if text.startswith("//", i):
                state, i = "line", i + 2
                continue
            if text.startswith("/*", i):
                state, i = "block", i + 2
                continue
            out.append(text[i])
            i += 1
        elif state == "line":
            if text[i] == "\n":
                out.append("\n")
                state = "code"
            i += 1
        else:
            if text.startswith("*/", i):
                state, i = "code", i + 2
                continue
            if text[i] == "\n":
                out.append("\n")
            i += 1
    return "".join(out)


def _strip_preprocessor(text: str) -> str:
    return "\n".join("" if line.lstrip().startswith("#") else line
                     for line in text.splitlines())


def _eval_expr(expr: str, constants: Dict[str, int]) -> int:
    """Evaluate integer constant expressions without eval()."""
    expr = expr.strip()
    # ZHOST_ABI_VERSION is defined as ZHOST_ABI_ENCODE(major, minor, patch).
    # Expand that one function-like macro so the IR carries the real number.
    expr = re.sub(
        r"\bZHOST_ABI_ENCODE\s*\(\s*([^,]+?)\s*,\s*([^,]+?)\s*,\s*([^)]+?)\s*\)",
        r"((\1 << 16) | (\2 << 8) | \3)", expr)
    expr = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", expr)
    if not expr:
        raise AbiParseError("empty constant expression")

    def walk(node) -> int:
        if isinstance(node, ast.Expression):
            return walk(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, int):
            return node.value
        if isinstance(node, ast.Name):
            if node.id not in constants:
                raise AbiParseError("unknown constant %r" % node.id)
            return constants[node.id]
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub, ast.Invert)):
            value = walk(node.operand)
            return value if isinstance(node.op, ast.UAdd) else (
                -value if isinstance(node.op, ast.USub) else ~value)
        if isinstance(node, ast.BinOp):
            left, right = walk(node.left), walk(node.right)
            op = node.op
            if isinstance(op, ast.LShift):
                return left << right
            if isinstance(op, ast.RShift):
                return left >> right
            if isinstance(op, ast.BitOr):
                return left | right
            if isinstance(op, ast.Add):
                return left + right
            if isinstance(op, ast.Sub):
                return left - right
            if isinstance(op, ast.Mult):
                return left * right
        raise AbiParseError("unsupported constant expression: %r" % expr)

    return walk(ast.parse(expr, mode="eval"))


def normalize_type(raw: str) -> str:
    """Collapse whitespace and canonicalise pointer spelling."""
    text = " ".join(raw.split())
    text = re.sub(r"\s*\*", "*", text)
    text = re.sub(r"\*\s+", "*", text)
    return text.strip()


def _split_top_level(text: str, separator: str = ",") -> List[str]:
    parts, depth, current = [], 0, []
    for ch in text:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == separator and depth == 0:
            parts.append("".join(current).strip())
            current = []
        else:
            current.append(ch)
    parts.append("".join(current).strip())
    return [p for p in parts if p]


def _parse_enum(name: str, body: str, constants: Dict[str, int]) -> Dict[str, Any]:
    values: List[Dict[str, Any]] = []
    next_value = 0
    for item in _split_top_level(body):
        item = " ".join(item.split())
        if not item:
            continue
        if "=" in item:
            member, expr = item.split("=", 1)
            member, expr = member.strip(), expr.strip()
            value = _eval_expr(expr, constants)
        else:
            member, value = item, next_value
        values.append({"name": member, "value": int(value)})
        constants[member] = int(value)
        next_value = int(value) + 1
    return {"name": name, "values": values}


def _parse_field_declaration(decl: str, owner: str,
                             array_names: Dict[str, List[str]],
                             constants: Dict[str, int]) -> List[Dict[str, Any]]:
    decl = " ".join(decl.split())
    if not decl:
        return []

    fnptr = _FNPTR_FIELD_RE.match(decl)
    if fnptr:
        return [{"name": fnptr.group(2), "ctype": "fnptr", "array": 0,
                 "names": [], "fnptr": True,
                 "signature": normalize_type(fnptr.group(1)) + "(*)(...)",}]

    array = _ARRAY_FIELD_RE.match(decl)
    if array:
        base, name, count_expr = (array.group(1).strip(), array.group(2),
                                  array.group(3).strip())
        count = _eval_expr(count_expr, constants)
        key = "%s.%s" % (owner, name)
        names = array_names.get(key, [])
        if names and len(names) != count:
            raise AbiParseError(
                "%s declares %d names for an array of %d" % (key, len(names), count))
        return [{"name": name, "ctype": normalize_type(base), "array": count,
                 "names": list(names), "fnptr": False}]

    pieces = _split_top_level(decl)
    fields: List[Dict[str, Any]] = []
    inherited_base: Optional[str] = None
    for piece in pieces:
        plain = _PLAIN_FIELD_RE.match(piece)
        if not plain:
            raise AbiParseError("cannot parse struct field %r in %s" % (piece, owner))
        base, name = plain.group(1).strip(), plain.group(2)
        if base:
            inherited_base = normalize_type(base)
        if inherited_base is None:
            raise AbiParseError("field %r in %s has no type" % (piece, owner))
        fields.append({"name": name, "ctype": inherited_base, "array": 0,
                       "names": [], "fnptr": False})
    return fields


def _parse_struct(name: str, body: str, array_names: Dict[str, List[str]],
                  constants: Dict[str, int]) -> Dict[str, Any]:
    fields: List[Dict[str, Any]] = []
    for decl in _split_top_level(body, ";"):
        fields.extend(_parse_field_declaration(decl, name, array_names, constants))
    return {"name": name, "fields": fields, "size": 0, "align": 0}


def _layout(ir: Dict[str, Any]) -> None:
    """Compute x64 struct size/alignment, then freeze them into the IR."""
    struct_map = {s["name"]: s for s in ir["structs"]}
    enum_names = {e["name"] for e in ir["enums"]}
    opaque = set(ir["opaque"])

    def sizeof(ctype: str) -> Tuple[int, int]:
        if ctype.endswith("*"):
            return (8, 8)
        if ctype == "fnptr":
            return (8, 8)
        if ctype in PRIMITIVES:
            return PRIMITIVES[ctype]
        base = PRIMITIVE_ALIASES.get(ctype, ctype)
        if base.endswith("*"):
            return (8, 8)
        if base in PRIMITIVES:
            return PRIMITIVES[base]
        if ctype in enum_names:
            return (4, 4)
        if ctype in opaque:
            return (8, 8)
        if ctype in struct_map:
            return (struct_map[ctype]["size"], struct_map[ctype]["align"])
        raise AbiParseError("unknown C type %r in layout" % ctype)

    def align_up(value: int, alignment: int) -> int:
        return (value + alignment - 1) // alignment * alignment

    # Structs in this header only reference earlier structs, so one pass is enough.
    for struct in ir["structs"]:
        offset, max_align = 0, 1
        for field in struct["fields"]:
            elem_size, elem_align = sizeof(field["ctype"])
            size = elem_size * (field["array"] or 1)
            offset = align_up(offset, elem_align)
            offset += size
            max_align = max(max_align, elem_align)
        struct["align"] = max_align
        struct["size"] = align_up(offset, max_align)


def _parse_params(raw: str) -> List[Dict[str, str]]:
    raw = " ".join(raw.split())
    if not raw or raw == "void":
        return []
    params = []
    for piece in _split_top_level(raw):
        plain = _PLAIN_FIELD_RE.match(piece)
        if not plain:
            raise AbiParseError("cannot parse parameter %r" % piece)
        params.append({"name": plain.group(2),
                       "ctype": normalize_type(plain.group(1))})
    return params


def parse_abi_header(path: str) -> Dict[str, Any]:
    with open(path, "r", encoding="utf-8") as handle:
        original = handle.read()

    array_names: Dict[str, List[str]] = {}
    for key, names in _META_RE.findall(original):
        array_names[key] = [n.strip() for n in names.split(",") if n.strip()]

    constants: Dict[str, int] = {}
    for name, expr in _DEFINE_RE.findall(original):
        try:
            constants[name] = _eval_expr(expr, constants)
        except (AbiParseError, SyntaxError, ValueError):
            continue  # function-like / non-numeric macros are not IR data

    text = _strip_preprocessor(strip_comments(original))

    enums = []
    for name, body, closing in _ENUM_RE.findall(text):
        if name != closing:
            raise AbiParseError("enum %s closes as %s" % (name, closing))
        enums.append(_parse_enum(name, body, constants))

    # ZEffectInput_Count etc. are now in `constants`; structs may use them.
    structs = []
    for name, body, closing in _STRUCT_RE.findall(text):
        if name != closing:
            raise AbiParseError("struct %s closes as %s" % (name, closing))
        structs.append(_parse_struct(name, body, array_names, constants))

    opaque = [match[1] for match in _OPAQUE_RE.findall(text)]
    fnptrs = [{"name": m[1], "ret": normalize_type(m[0]),
               "params": _parse_params(m[2])} for m in _FNPTR_RE.findall(text)]

    functions = []
    for body in _FUNC_RE.findall(text):
        body = " ".join(body.split())
        match = re.match(r"^(.*?)\s+(\w+)\s*\((.*)\)\s*$", body, re.S)
        if not match:
            raise AbiParseError("cannot parse ZHOST_API declaration %r" % body)
        functions.append({"name": match.group(2),
                          "ret": normalize_type(match.group(1)),
                          "params": _parse_params(match.group(3))})

    ir: Dict[str, Any] = {
        "source": "engine/Source/Runtime/Host/ZHostABI.h",
        "abi_version": constants.get("ZHOST_ABI_VERSION", 0),
        "constants": constants,
        "enums": enums,
        "structs": structs,
        "opaque": opaque,
        "function_pointers": fnptrs,
        "functions": functions,
        "array_names": array_names,
    }
    _layout(ir)
    return ir
