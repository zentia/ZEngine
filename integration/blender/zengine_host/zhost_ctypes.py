"""ZHost C ABI 的 Blender 宿主会话（A6 之后）。

通用 ABI 的 ctypes 结构体 / 函数签名 / x64 sizeof **全部来自**
`ZHeaderTool.py bindings` 生成的 `zhost_abi_generated.py`；
本文件只保留 DLL 发现与 `HostSession` 生命周期。

A4 的设计不变：**导入功能不依赖任何 native DLL**。DLL 存在时用它做
`ZPluginLoad` 能力协商与 A2 副作用审计；不存在（Linux/macOS 常态）就
降级 `python-only`，Translator 与 mesh 写回照常工作。
"""

from __future__ import annotations

import ctypes
import os
from typing import Any, Dict, Optional

from .zhost_abi_generated import *  # noqa: F401,F403  (re-export generated ABI names)
from .zhost_abi_generated import (
    bind as zhost_bind,
    validate_layout as zhost_validate_layout,
    LOGCB, ZCapabilities, ZCap_DataWriteBack, ZHostDesc, ZHostDiag,
    ZHOST_ABI_VERSION, ZResult_OK, ZTier_C, c_ptr,
)

# A4 时代遗留的短别名，保留给 verify/test_a4.py 与已有脚本。
ZRESULT_OK = ZResult_OK
ZTIER_C = ZTier_C
ZCAP_DATA_WRITE_BACK = ZCap_DataWriteBack


def _dll_candidates(explicit: Optional[str]):
    if explicit is not None:
        # 显式指定时不回退：离线测试要靠这个强制走 python-only 路径。
        yield explicit
        return
    env = os.environ.get("ZENGINE_HOST_DLL")
    if env:
        yield env
    here = os.path.dirname(os.path.abspath(__file__))
    names = ("ZEngineHost.dll", "ZHostAbiProbe.dll",
             "libZEngineHost.so", "libZHostAbiProbe.so",
             "libZEngineHost.dylib", "libZHostAbiProbe.dylib")
    for name in names:
        yield os.path.join(here, name)
    # 同一台开发机上 A3 的 Unity 宿主 DLL（不是 add-on 分发的一部分）。
    yield os.path.join(here, "..", "..", "unity", "com.zengine.host",
                       "Plugins", "Windows", "x86_64", "ZEngineHost.dll")
    # 主树的 P0 探针 DLL（同上）。
    yield os.path.join(here, "..", "..", "..", "bin", "Release", "ZHostAbiProbe.dll")


def find_host_dll(explicit: Optional[str] = None) -> Optional[str]:
    for candidate in _dll_candidates(explicit):
        if candidate and os.path.isfile(candidate):
            return os.path.abspath(candidate)
    return None


class HostSession:
    """ZPluginLoad / ZPluginUnload 的上下文管理器；DLL 缺失时安全降级。"""

    def __init__(self, dll_path: Optional[str] = None,
                 host_id: str = "blender", host_version: str = "4.x"):
        self.dll_path = find_host_dll(dll_path)
        self.mode = "python-only"
        self.reason = "no ZEngine host DLL found; pure-Python Tier C data path"
        self.abi_version: Optional[int] = None
        self.diag: Dict[str, Any] = {}
        self._dll = None
        self._handle = None
        self._keepalive = []
        self._host_id = host_id
        self._host_version = host_version

    def __enter__(self) -> "HostSession":
        if self.dll_path is None:
            return self
        try:
            self._dll = ctypes.CDLL(self.dll_path)
        except OSError as exc:
            self.mode = "native-error"
            self.reason = f"cannot load {self.dll_path}: {exc}"
            self._dll = None
            return self
        zhost_validate_layout()
        zhost_bind(self._dll)
        self.abi_version = int(self._dll.ZPlugin_GetAbiVersion())
        desc = self._make_desc()
        handle = c_ptr()
        result = int(self._dll.ZPluginLoad(ctypes.byref(desc), ctypes.byref(handle)))
        if result != ZRESULT_OK or not handle.value:
            self.mode = "native-error"
            err = self._dll.ZPlugin_GetLastError(None)
            self.reason = err.decode("utf-8", "replace") if err else f"ZPluginLoad={result}"
            return self
        self._handle = handle
        self.mode = "native"
        self.reason = "ZHost C ABI session active"
        slot = ZHostDiag()
        slot.struct_size = ctypes.sizeof(ZHostDiag)
        if int(self._dll.ZHost_GetDiagnostics(handle, ctypes.byref(slot))) == ZRESULT_OK:
            self.diag = {
                "startup_audit_bits": int(slot.startup_audit_bits),
                "live_instance_count": int(slot.live_instance_count),
                "selected_tier": int(slot.selected_tier),
                "interface_count": int(slot.interface_count),
            }
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close()

    def close(self) -> None:
        if self._handle is not None and self._dll is not None:
            self._dll.ZPluginUnload(self._handle)
            self._handle = None
        self._keepalive.clear()

    def diagnostics(self) -> Dict[str, Any]:
        result: Dict[str, Any] = {
            "mode": self.mode, "reason": self.reason,
            "dll_path": self.dll_path, "abi_version": self.abi_version,
        }
        result.update(self.diag)
        return result

    def describe(self) -> str:
        d = self.diagnostics()
        if d["mode"] != "native":
            return f"{d['mode']} ({d['reason']})"
        return (f"Tier {'C' if d.get('selected_tier') == ZTIER_C else d.get('selected_tier')}"
                f", startup_audit_bits={d.get('startup_audit_bits')}"
                f", interfaces={d.get('interface_count')}")

    def _make_desc(self) -> ZHostDesc:
        desc = ZHostDesc()
        desc.struct_size = ctypes.sizeof(ZHostDesc)
        desc.abi_version = ZHOST_ABI_VERSION
        host_id = self._host_id.encode("utf-8")
        host_version = self._host_version.encode("utf-8")
        plugin_version = b"0.1.0"
        self._keepalive.extend((host_id, host_version, plugin_version))
        desc.host_id = host_id
        desc.host_version = host_version
        desc.plugin_version = plugin_version
        desc.graphics_api = 0          # ZGraphics_None：Tier C 不提供 GPU device
        desc.requested_tier = 0       # ZTier_Auto：由能力交集决定
        desc.caps.struct_size = ctypes.sizeof(ZCapabilities)
        desc.caps.abi_version = ZHOST_ABI_VERSION
        desc.caps.bits = ZCAP_DATA_WRITE_BACK
        desc.caps.max_texture_size = 2048
        desc.native_window = None
        desc.writable_dir_utf8 = None
        log_cb = LOGCB()
        self._keepalive.append(log_cb)
        desc.log_cb = log_cb
        desc.log_userdata = None
        return desc
