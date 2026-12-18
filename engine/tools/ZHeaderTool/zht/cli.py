"""Command-line driver.

    ZHeaderTool.py list     --headers-file F --output O
    ZHeaderTool.py generate --headers-file F --include-root R
                            --out-inc DIR --out-src DIR
                            --manifest M --stamp S [--module NAME] [--dump-ir J]
    ZHeaderTool.py bindings --header Runtime/Host/ZHostABI.h
                            --csharp PATH --python PATH [--python PATH ...]
                            --typescript PATH --gdscript PATH
                            --mcp PATH --ir PATH [--check]

`bindings` (A6) is a second, narrow front-end for the pure-C ZHost ABI header:
it parses declarations into a JSON IR and emits checked-in bindings for five
languages. `--check` re-generates in memory and fails if any file is stale.

`list` runs at CMake configure time and writes the set of annotated headers
(one absolute path per line) so CMake knows which .gen.cpp files exist.

`generate` runs at build time. It re-scans every header of the module (so a
freshly annotated header is noticed), regenerates outputs, writes files only
when their content changed (Ninja `restat` keeps downstream TUs untouched),
prunes stale outputs and touches the stamp. If the annotated set no longer
matches the configure-time manifest, the manifest is rewritten (CMake watches
it via CMAKE_CONFIGURE_DEPENDS) and the step fails asking for one more build,
which re-configures automatically.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from typing import Dict, List, Optional, Sequence, Tuple

from .codegen import generate_header, generate_source, has_script_field_properties
from .model import HeaderInfo
from .parser import ParseError, has_annotations, parse_header

GENERATED_SUFFIXES = (".generated.h", ".gen.cpp")


def _norm(path: str) -> str:
    path = os.path.abspath(path)
    return path.replace("\\", "/")


def _key(path: str) -> str:
    # Case-insensitive file systems (Windows / default macOS) must not see
    # Foo.h and foo.h as different headers.
    return path.lower() if os.name == "nt" or sys.platform == "darwin" else path


def _diag(path: str, line: int, message: str) -> str:
    if os.name == "nt":
        return "%s(%d): error ZHT: %s" % (path.replace("/", "\\"), line, message)
    return "%s:%d: error: %s" % (path, line, message)


def _read_lines(path: str) -> List[str]:
    with open(path, "r", encoding="utf-8") as f:
        return [line.strip() for line in f if line.strip()]


def _read_text(path: str) -> str:
    with open(path, "rb") as f:
        data = f.read()
    if data.startswith(b"\xef\xbb\xbf"):
        data = data[3:]
    return data.decode("utf-8", errors="replace")


def write_if_changed(path: str, content: str) -> bool:
    data = content.encode("utf-8")
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return False
    except FileNotFoundError:
        pass
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)
    return True


def scan_annotated(headers: Sequence[str]) -> List[str]:
    annotated = []
    for header in headers:
        try:
            with open(header, "rb") as f:
                data = f.read()
        except OSError:
            continue
        # Byte-level pre-filter: the vast majority of headers never mention
        # ZCLASS, so skip decoding + tokenizing them entirely. (A header whose
        # only annotation is ZENUM is also worth scanning -- it produces a
        # .gen.cpp with just the enum table.)
        if b"ZCLASS" not in data and b"ZENUM" not in data:
            continue
        if has_annotations(_read_text(header)):
            annotated.append(header)
    return sorted(annotated, key=_key)


def _manifest_text(paths: Sequence[str]) -> str:
    return "".join(p + "\n" for p in paths)


def cmd_list(args) -> int:
    headers = [_norm(h) for h in _read_lines(args.headers_file)]
    annotated = scan_annotated(headers)
    write_if_changed(args.output, _manifest_text(annotated))
    return 0


def _include_path(header: str, include_root: str) -> Optional[str]:
    rel = os.path.relpath(header, include_root).replace("\\", "/")
    if rel.startswith("../") or rel == "..":
        return None
    return rel


def cmd_generate(args) -> int:
    include_root = _norm(args.include_root)
    headers = [_norm(h) for h in _read_lines(args.headers_file)]
    annotated = scan_annotated(headers)
    errors: List[str] = []

    parsed: List[HeaderInfo] = []
    for header in annotated:
        include_path = _include_path(header, include_root)
        if include_path is None:
            errors.append(_diag(header, 1, "header is outside the include root %s" % include_root))
            continue
        try:
            parsed.append(parse_header(header, include_path, _read_text(header)))
        except ParseError as exc:
            errors.append(_diag(header, exc.line, exc.message))

    # Generated files land in one flat directory per module, so base names
    # must be unique (same rule as UHT's "<Name>.generated.h").
    by_base: Dict[str, HeaderInfo] = {}
    for info in parsed:
        other = by_base.get(info.base_name.lower())
        if other is not None:
            where = info.classes[0].line if info.classes else (info.enums[0].line if info.enums else 1)
            errors.append(_diag(info.path, where, "reflected header base name '%s' collides with %s" % (info.base_name, other.path)))
        else:
            by_base[info.base_name.lower()] = info

    seen_classes: Dict[str, Tuple[HeaderInfo, int]] = {}
    for info in parsed:
        for cls in info.classes:
            prev = seen_classes.get(cls.name)
            if prev is not None:
                errors.append(_diag(info.path, cls.line, "reflected class '%s' is also declared in %s:%d" % (cls.name, prev[0].path, prev[1])))
            else:
                seen_classes[cls.name] = (info, cls.line)

    # ZENUMs become globals of their bare name, so two of them may not share
    # one, and neither may shadow a class (both land in the same global scope).
    seen_enums: Dict[str, Tuple[HeaderInfo, int]] = {}
    for info in parsed:
        for enum in info.enums:
            prev = seen_enums.get(enum.name)
            if prev is not None:
                errors.append(_diag(info.path, enum.line, "reflected enum '%s' is also declared in %s:%d"
                                    % (enum.name, prev[0].path, prev[1])))
            elif enum.name in seen_classes:
                prev_cls = seen_classes[enum.name]
                errors.append(_diag(info.path, enum.line, "reflected enum '%s' collides with the class declared in %s:%d"
                                    % (enum.name, prev_cls[0].path, prev_cls[1])))
            else:
                seen_enums[enum.name] = (info, enum.line)

    if errors:
        for e in errors:
            print(e, file=sys.stderr)
        print("ZHeaderTool[%s]: %d error(s)" % (args.module, len(errors)), file=sys.stderr)
        return 1

    expected_paths: Dict[str, str] = {}
    if os.path.exists(args.manifest):
        expected_paths = {_key(p): p for p in _read_lines(args.manifest)}
    actual_paths = {_key(p): p for p in annotated}
    expected = set(expected_paths)
    actual = set(actual_paths)

    # Module-wide lookup tables for the ZFUNCTION emitters.
    #   type_headers: "Foo" -> "Runtime/.../Foo.h" so a bound signature that
    #     mentions a forward-declared type can pull in its real header.
    #   bound_classes / base_of: which classes own a binding table and what each
    #     class derives from, so a binding's `super` skips binding-less middle
    #     layers (Behaviour) and stays a valid prototype chain.
    #
    # ZENUM lookup: "CameraMode" / "ns::CameraMode" -> the name scripts see.
    # Consumed twice -- a ZPROPERTY field of that type becomes a script
    # property declared as `mode: CameraMode`, and a bound signature mentioning
    # it pulls in the declaring header through type_headers (a scoped enum can
    # be forward-declared, and `std::is_enum<T>` needs the real definition).
    # It has to be built before bound_classes: a field of enum type is what
    # makes many of those classes script-visible in the first place.
    script_enums: Dict[str, str] = {}
    type_headers: Dict[str, str] = {}
    for info in parsed:
        for enum in info.enums:
            script_enums[enum.qualified_name] = enum.name
            script_enums[enum.name] = enum.name
            type_headers[enum.qualified_name] = info.include_path
            if enum.name != enum.qualified_name:
                type_headers[enum.name] = info.include_path

    bare_name_counts: Dict[str, int] = {}
    bound_classes = set()
    base_of: Dict[str, Optional[str]] = {}
    for info in parsed:
        for cls in info.classes:
            qname = cls.qualified_name
            type_headers[qname] = info.include_path
            bare_name_counts[cls.name] = bare_name_counts.get(cls.name, 0) + 1
            base_of[qname] = cls.base
            # Script-visible == owns a binding table: a ZFUNCTION, a
            # ZSCRIPTPROPERTY, or at least one marshallable ZPROPERTY field.
            # Keep in lock-step with codegen._script_field_properties, otherwise
            # a class would be emitted with properties but treated as unbound
            # when its super chain is flattened.
            if cls.methods or cls.script_properties or has_script_field_properties(cls, script_enums):
                bound_classes.add(qname)
    for info in parsed:
        for cls in info.classes:
            # The bare spelling is only a usable key when it is unambiguous.
            if cls.name != cls.qualified_name and bare_name_counts.get(cls.name, 0) == 1:
                type_headers[cls.name] = info.include_path

    written = 0
    produced = set()
    for info in parsed:
        h_path = os.path.join(args.out_inc, info.generated_header_name)
        s_path = os.path.join(args.out_src, info.generated_source_name)
        produced.add(_key(_norm(h_path)))
        produced.add(_key(_norm(s_path)))
        written += write_if_changed(h_path, generate_header(info, script_enums))
        written += write_if_changed(s_path, generate_source(info, type_headers, bound_classes, base_of, script_enums,
                                                            args.script_domain))

    pruned = 0
    for out_dir in (args.out_inc, args.out_src):
        if not os.path.isdir(out_dir):
            continue
        for name in os.listdir(out_dir):
            if not name.endswith(GENERATED_SUFFIXES):
                continue
            full = _norm(os.path.join(out_dir, name))
            if _key(full) not in produced:
                os.remove(full)
                pruned += 1

    if args.dump_ir:
        write_if_changed(args.dump_ir, json.dumps([p.to_dict() for p in parsed], indent=2, sort_keys=True) + "\n")

    if actual != expected:
        write_if_changed(args.manifest, _manifest_text(annotated))
        added = sorted(actual_paths[k] for k in actual - expected)
        removed = sorted(expected_paths[k] for k in expected - actual)
        print(
            "ZHeaderTool[%s]: the set of ZCLASS headers changed (added: %s; removed: %s). "
            "The manifest was updated -- build again and CMake will re-configure automatically."
            % (args.module, ", ".join(added) or "-", ", ".join(removed) or "-"),
            file=sys.stderr,
        )
        return 2

    os.makedirs(os.path.dirname(args.stamp) or ".", exist_ok=True)
    with open(args.stamp, "w", encoding="utf-8") as f:
        f.write("%d headers, %d classes, %d enums\n"
                % (len(parsed), sum(len(p.classes) for p in parsed), sum(len(p.enums) for p in parsed)))

    if args.verbose:
        print("ZHeaderTool[%s]: %d reflected header(s), %d file(s) updated, %d stale file(s) removed" % (args.module, len(parsed), written, pruned))
    return 0


def cmd_bindings(args: argparse.Namespace) -> int:
    """A6: emit C#/Python/TS/GDScript/MCP bindings from the ZHost C ABI header.

    `--check` is the CI gate: it re-generates into memory and fails if any
    checked-in binding is stale, without touching the working tree.
    """
    from .abi_ir import parse_abi_header
    from .abi_bindings import generate

    ir = parse_abi_header(args.header)
    targets = {
        "csharp": args.csharp,
        "python": args.python,
        "typescript": args.typescript,
        "gdscript": args.gdscript,
        "mcp": args.mcp,
        "ir": args.ir,
    }
    generated = generate(ir, targets)
    stale: List[str] = []
    written = 0
    for path, content in sorted(generated.items()):
        try:
            with open(path, "r", encoding="utf-8", newline="") as f:
                existing = f.read()
        except FileNotFoundError:
            existing = None
        if existing == content:
            continue
        if args.check:
            stale.append(path)
            continue
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(content)
        written += 1

    summary = "%d exports, %d structs, %d enums" % (
        len(ir["functions"]), len(ir["structs"]), len(ir["enums"]))
    if args.check:
        if stale:
            for path in stale:
                print("ZHeaderTool[bindings]: STALE %s" % path, file=sys.stderr)
            print("ZHeaderTool[bindings]: regenerate with `ZHeaderTool.py bindings`",
                  file=sys.stderr)
            return 1
        print("ZHeaderTool[bindings]: %d file(s) up to date (%s)" %
              (len(generated), summary))
        return 0
    print("ZHeaderTool[bindings]: %d/%d file(s) written (%s)" %
          (written, len(generated), summary))
    return 0


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(prog="ZHeaderTool", description="ZEngine reflection code generator")
    sub = ap.add_subparsers(dest="command", required=True)

    p_list = sub.add_parser("list", help="write the list of ZCLASS-annotated headers")
    p_list.add_argument("--headers-file", required=True)
    p_list.add_argument("--output", required=True)
    p_list.set_defaults(func=cmd_list)

    p_gen = sub.add_parser("generate", help="generate .generated.h / .gen.cpp")
    p_gen.add_argument("--headers-file", required=True)
    p_gen.add_argument("--include-root", required=True)
    p_gen.add_argument("--out-inc", required=True)
    p_gen.add_argument("--out-src", required=True)
    p_gen.add_argument("--manifest", required=True)
    p_gen.add_argument("--stamp", required=True)
    p_gen.add_argument("--module", default="Module")
    p_gen.add_argument("--script-domain", choices=("runtime", "editor"), default="runtime",
                       help="which script VM the module's bindings are visible from")
    p_gen.add_argument("--dump-ir", default="")
    p_gen.add_argument("--verbose", action="store_true")
    p_gen.set_defaults(func=cmd_generate)

    p_bind = sub.add_parser(
        "bindings",
        help="generate host-language bindings from the ZHost C ABI header (A6)")
    p_bind.add_argument("--header", required=True,
                        help="path to engine/Source/Runtime/Host/ZHostABI.h")
    for flag in ("csharp", "python", "typescript", "gdscript", "mcp", "ir"):
        p_bind.add_argument("--" + flag, action="append", default=[],
                            metavar="PATH", help="output path for %s (repeatable)" % flag)
    p_bind.add_argument("--check", action="store_true",
                        help="fail if any generated file is stale; do not write")
    p_bind.set_defaults(func=cmd_bindings)

    args = ap.parse_args(argv)
    return args.func(args)
