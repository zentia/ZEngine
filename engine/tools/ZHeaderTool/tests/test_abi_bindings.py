"""A6 generator tests: one header -> one IR -> five consistent languages.

    python -m unittest discover -s engine/tools/ZHeaderTool/tests -v

Also registered in CTest as ZHostAbiBindingsUnitTests.
"""

from __future__ import annotations

import json
import os
import re
import sys
import tempfile
import unittest

TOOL_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO_ROOT = os.path.abspath(os.path.join(TOOL_ROOT, "..", "..", ".."))
sys.path.insert(0, TOOL_ROOT)

from zht import abi_bindings  # noqa: E402
from zht.abi_ir import (  # noqa: E402
    AbiParseError, _eval_expr, parse_abi_header, strip_comments,
)

HEADER = os.path.join(REPO_ROOT, "engine", "Source", "Runtime", "Host",
                      "ZHostABI.h")

EXPECTED_SIZES = {
    "ZInterfaceGUID": 16,
    "ZInterfaceDesc": 40,
    "ZRenderEventHandlerVTable": 24,
    "ZCapabilities": 32,
    "ZHostDeviceHandles": 72,
    "ZHostDesc": 176,
    "ZHostDiag": 32,
    "ZTextureDesc": 48,
    "ZEffectDispatchDesc": 96,
    "ZEffectBackendVTable": 16,
}


def count_params(inner: str) -> int:
    """Count top-level commas (attributes like [MarshalAs(...)] contain parens)."""
    if not inner.strip():
        return 0
    depth, count = 0, 1
    for ch in inner:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == "," and depth == 0:
            count += 1
    return count


def declared_functions(text: str, prefix: str) -> dict:
    """Extract {name: parameter_count} from generated `declare/extern` lines."""
    found = {}
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith(prefix):
            continue
        body = line[len(prefix):].rstrip(";")
        # C# bodies start with a return type ("int ZPluginLoad("), TS bodies
        # start directly with the name ("ZPluginLoad(").
        match = re.match(r"^(?:.*?\s)?(\w+)\(", body)
        if not match:
            continue
        inner = body[body.find("(") + 1:body.rfind(")")]
        found[match.group(1)] = count_params(inner)
    return found


class TestIr(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ir = parse_abi_header(HEADER)

    def test_header_is_single_source(self):
        self.assertTrue(os.path.isfile(HEADER))
        self.assertTrue(self.ir["source"].endswith("ZHostABI.h"))

    def test_counts(self):
        self.assertEqual(self.ir["abi_version"], 0x100)
        self.assertEqual(len(self.ir["enums"]), 9)
        self.assertEqual(len(self.ir["structs"]), 10)
        self.assertEqual(len(self.ir["functions"]), 19)
        self.assertEqual(len(self.ir["opaque"]), 2)
        self.assertEqual(len(self.ir["function_pointers"]), 1)

    def test_x64_layout(self):
        sizes = {s["name"]: s["size"] for s in self.ir["structs"]}
        self.assertEqual(sizes, EXPECTED_SIZES)

    def test_array_lengths_from_enum_constant(self):
        by_name = {s["name"]: s for s in self.ir["structs"]}
        effect = {f["name"]: f for f in by_name["ZEffectDispatchDesc"]["fields"]}
        self.assertEqual(effect["inputs"]["array"], 4)   # ZEffectInput_Count
        self.assertEqual(effect["params"]["array"], 8)
        self.assertEqual(effect["inputs"]["names"][2], "input_color")
        device = {f["name"]: f for f in by_name["ZHostDeviceHandles"]["fields"]}
        self.assertEqual(device["reserved"]["array"], 4)
        self.assertEqual(device["reserved"]["names"][0], "reserved_0")

    def test_nested_struct_fields_are_by_value(self):
        by_name = {s["name"]: s for s in self.ir["structs"]}
        host = {f["name"]: f["ctype"] for f in by_name["ZHostDesc"]["fields"]}
        self.assertEqual(host["caps"], "ZCapabilities")
        self.assertEqual(host["device"], "ZHostDeviceHandles")

    def test_enum_values(self):
        by_name = {e["name"]: {v["name"]: v["value"] for v in e["values"]}
                   for e in self.ir["enums"]}
        self.assertEqual(by_name["ZResult"]["ZResult_OK"], 0)
        self.assertEqual(by_name["ZCapabilityBit"]["ZCap_DataWriteBack"], 256)
        self.assertEqual(by_name["ZEffectInputRole"]["ZEffectInput_Count"], 4)

    def test_ir_is_json_serialisable(self):
        self.assertEqual(json.loads(json.dumps(self.ir)), self.ir)


class TestHelpers(unittest.TestCase):
    def test_strip_comments(self):
        self.assertEqual(strip_comments("a // x\nb /* y */ c"), "a \nb  c")

    def test_eval_expr(self):
        self.assertEqual(_eval_expr("1u << 3", {}), 8)
        self.assertEqual(_eval_expr("(0 << 16) | (1 << 8) | 0", {}), 256)
        self.assertEqual(_eval_expr("(ZHOST_ABI_MAJOR << 16) | ZHOST_ABI_MINOR",
                                    {"ZHOST_ABI_MAJOR": 0, "ZHOST_ABI_MINOR": 1}), 1)
        with self.assertRaises(AbiParseError):
            _eval_expr("UNKNOWN", {})

    def test_bad_header_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "broken.h")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write("typedef struct Bad { mystery_type f; } Bad;\n")
            with self.assertRaises(AbiParseError):
                parse_abi_header(path)


class TestEmitters(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ir = parse_abi_header(HEADER)
        cls.cs = abi_bindings.emit_csharp(cls.ir)
        cls.py = abi_bindings.emit_python(cls.ir)
        cls.ts = abi_bindings.emit_typescript(cls.ir)
        cls.gd = abi_bindings.emit_gdscript(cls.ir)
        cls.mcp = json.loads(abi_bindings.emit_mcp_schema(cls.ir))

    def _ir_param_counts(self):
        return {f["name"]: len(f["params"]) for f in self.ir["functions"]}

    def test_csharp_param_counts_match_ir(self):
        self.assertEqual(declared_functions(self.cs, "public static extern "),
                         self._ir_param_counts())

    def test_typescript_param_counts_match_ir(self):
        self.assertEqual(declared_functions(self.ts, "export declare function "),
                         self._ir_param_counts())

    def test_gdscript_signature_table_matches(self):
        found = {k: v for k, v in re.findall(r'"(\w+)": (\d+),', self.gd)}
        for name, count in self._ir_param_counts().items():
            self.assertEqual(found.get(name), str(count), name)

    def test_mcp_schema_has_one_tool_per_export(self):
        self.assertEqual(len(self.mcp["tools"]), len(self.ir["functions"]))
        for tool in self.mcp["tools"]:
            func = next(f for f in self.ir["functions"]
                        if f["name"] == tool["name"])
            self.assertEqual(len(tool["inputSchema"]["required"]),
                             len(func["params"]))
            self.assertEqual(set(tool["inputSchema"]["properties"]),
                             {p["name"] for p in func["params"]})
        self.assertEqual(self.mcp["struct_sizes_x64"], EXPECTED_SIZES)

    def test_python_signature_table_matches(self):
        entries = re.findall(r'^\s+\("(\w+)", \[(.*?)\], (\S+)\),$',
                             self.py, re.M)
        found = {name: count_params(args) for name, args, _ in entries}
        self.assertEqual(found, self._ir_param_counts())

    def test_csharp_nested_structs_are_not_pointers(self):
        self.assertIn("public ZCapabilities caps;", self.cs)
        self.assertIn("public ZHostDeviceHandles device;", self.cs)
        self.assertNotIn("public IntPtr caps;", self.cs)

    def test_csharp_marshalling(self):
        self.assertIn("public static partial class ZHostABI", self.cs)
        self.assertIn(
            "public static extern int ZPluginLoad(ref ZHostDesc desc, out IntPtr out_host);",
            self.cs)
        self.assertIn("public enum ZCapabilityBit : ulong", self.cs)
        self.assertIn(
            "public delegate void ZRenderEventAndDataFunc(int event_id, IntPtr data);",
            self.cs)

    def test_generated_files_are_deterministic(self):
        targets = {"csharp": ["a.cs"], "python": ["b.py"]}
        self.assertEqual(abi_bindings.generate(self.ir, targets),
                         abi_bindings.generate(self.ir, targets))

    def test_all_outputs_carry_the_generator_banner(self):
        for content in (self.cs, self.py, self.ts, self.gd):
            self.assertIn("AUTO-GENERATED", content)
            self.assertIn("ZHostABI.h", content)


if __name__ == "__main__":
    unittest.main(verbosity=2)
