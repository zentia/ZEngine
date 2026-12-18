"""ZHost ABI v0.1 跨语言宿主探针（P1 / Blender Python 线的最小验证）。

A6 之后：ctypes 结构体、全部函数签名与 x64 sizeof 由
`ZHeaderTool.py bindings` 从 Runtime/Host/ZHostABI.h 生成的
zhost_abi_generated.py 提供；本文件只保留探针断言，不再手写 ABI 声明。
生成物与头不一致时，CTest 的 `bindings --check` 会直接失败。

用 ctypes 加载只含 ZHostPlugin.cpp 的 ZHostAbiProbe.dll，在 **没有 Unity /
Blender / GPU / C++ 编译器参与** 的情况下证明：另一种语言只靠 C ABI 就能
加载 ZEngine 插件、枚举能力、读诊断并干净卸载。

用法：python zhost_ctypes_probe.py <path-to-ZHostAbiProbe.dll>
退出码 0 = 全部通过，1 = 有失败。
"""

import ctypes
import json
import sys

from zhost_abi_generated import *  # noqa: F401,F403
from zhost_abi_generated import (
    bind as zhost_bind,
    validate_layout as zhost_validate_layout,
    ZHOST_ABI_VERSION, ZResult_OK, ZResult_BadArgument,
)

OK = ZResult_OK
BAD_ARGUMENT = ZResult_BadArgument
ABI_MAJOR_SHIFT = 16
EXPECTED_ABI = ZHOST_ABI_VERSION


class Probe:
    def __init__(self, dll_path):
        self.dll = ctypes.CDLL(dll_path)
        d = self.dll

        zhost_validate_layout()
        zhost_bind(d)

        self.checks = 0
        self.failures = 0

    def check(self, condition, name):
        self.checks += 1
        if condition:
            print(f"  [ ok ] {name}")
        else:
            print(f"  [FAIL] {name}", file=sys.stderr)
            self.failures += 1

    def diag(self, host=None):
        slot = ZHostDiag()
        slot.struct_size = ctypes.sizeof(ZHostDiag)
        result = self.dll.ZHost_GetDiagnostics(host, ctypes.byref(slot))
        return result, slot


def make_desc(abi=EXPECTED_ABI):
    desc = ZHostDesc()
    desc.struct_size = ctypes.sizeof(ZHostDesc)
    desc.abi_version = abi
    desc.host_id = b"blender-python-probe"
    desc.host_version = b"4.x"
    desc.plugin_version = b"0.1.0"
    desc.graphics_api = 0  # ZGraphics_None：Python 宿主不提供 GPU device
    desc.requested_tier = 0  # ZTier_Auto
    desc.caps.struct_size = ctypes.sizeof(ZCapabilities)
    desc.caps.abi_version = EXPECTED_ABI
    desc.caps.bits = 1 << 8  # 只声明 ZCap_DataWriteBack（Tier C 数据写回）
    desc.caps.max_texture_size = 2048
    desc.native_window = None
    desc.writable_dir_utf8 = None
    desc.log_cb = LOGCB()
    desc.log_userdata = None
    return desc


def main():
    if len(sys.argv) != 2:
        print("usage: zhost_ctypes_probe.py <ZHostAbiProbe.dll>", file=sys.stderr)
        return 1

    probe = Probe(sys.argv[1])
    print("ZHostAbiPythonProbe -- cross-language C ABI host (Blender/Python line)")

    # 结构体布局对齐检查：ctypes 算出来的尺寸必须等于 C 侧 sizeof。
    probe.check(ctypes.sizeof(ZHostDesc) == 176,
                f"ZHostDesc size matches C (got {ctypes.sizeof(ZHostDesc)}, expect 176 on x64)")
    probe.check(ctypes.sizeof(ZCapabilities) == 32,
                f"ZCapabilities size matches C (got {ctypes.sizeof(ZCapabilities)})")
    probe.check(ctypes.sizeof(ZHostDiag) == 32,
                f"ZHostDiag size matches C (got {ctypes.sizeof(ZHostDiag)})")

    version = probe.dll.ZPlugin_GetAbiVersion()
    probe.check(version == EXPECTED_ABI,
                f"GetAbiVersion == 0.1.0 (got 0x{version:08x})")
    probe.check(version >> ABI_MAJOR_SHIFT == 0, "ABI major is 0")

    info_raw = probe.dll.ZPlugin_GetInfo()
    info = json.loads(info_raw.decode("utf-8"))
    probe.check(info["abi"] == "0.1.0" and info["systems_initialized"] == [],
                "GetInfo self-reports v0.1 skeleton with no engine systems")

    # A1 跨语言版本：宿主声明 major=1 必须被拒绝。
    bad = make_desc(abi=(1 << ABI_MAJOR_SHIFT))
    bad_handle = c_ptr(1)
    result = probe.dll.ZPluginLoad(ctypes.byref(bad), ctypes.byref(bad_handle))
    probe.check(result == 2, f"ABI mismatch is refused across the language boundary (got {result})")
    probe.check(bad_handle.value is None, "out_host cleared on rejection")
    err = probe.dll.ZPlugin_GetLastError(None).decode("utf-8")
    probe.check("blender-python-probe" in err and "abi_major" in err,
                "rejection error carries host_id + both majors")

    # 正常加载。
    desc = make_desc()
    handle = c_ptr()
    result = probe.dll.ZPluginLoad(ctypes.byref(desc), ctypes.byref(handle))
    probe.check(result == OK and handle.value is not None,
                f"ZPluginLoad succeeds from Python (got {result})")
    if result != OK:
        print(probe.dll.ZPlugin_GetLastError(None).decode("utf-8"), file=sys.stderr)
        return 1

    # A2 副作用审计：Python 侧看到的也必须是一张干净的空切片。
    diag_result, diag = probe.diag(handle)
    probe.check(diag_result == OK and diag.startup_audit_bits == 0,
                "startup_audit_bits == 0 (no RHI/window/main loop/engine systems)")
    probe.check(diag.live_instance_count == 1, "exactly one live instance")
    probe.check(diag.selected_tier == 3, "selected Tier C (data-only host)")
    probe.check(diag.interface_count >= 2, "built-in interfaces enumerable from Python")
    probe.check(probe.dll.ZHost_InterfaceCount(handle) == diag.interface_count,
                "InterfaceCount agrees with diagnostics")

    # GUID 注册表跨语言往返。
    guid = ZInterfaceGUID()
    probe.check(probe.dll.ZHost_ComputeInterfaceGUID(b"ZHost.Core", ctypes.byref(guid)) == OK,
                "ComputeInterfaceGUID callable from Python")
    probe.check(guid.high != 0 or guid.low != 0, "GUID is non-zero")
    probe.check(probe.dll.ZHost_GetInterface(handle, guid) is not None,
                "GetInterface finds the built-in Core interface")

    probe.check(probe.dll.ZPluginUnload(handle) == OK, "ZPluginUnload succeeds")
    _, final_diag = probe.diag(None)
    probe.check(final_diag.live_instance_count == 0, "no leaked instances after unload")

    print(f"\n{probe.checks} checks, {probe.failures} failures")
    return 0 if probe.failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
