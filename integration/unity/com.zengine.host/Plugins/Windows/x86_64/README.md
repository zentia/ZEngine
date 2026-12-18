# Native binary (not checked in)

`ZEngineHost.dll` is a **build output**, not source. It is intentionally absent
from version control.

Build it from the repository root:

```
cmake -S integration/unity/native -B build/unity-host
cmake --build build/unity-host --config Release
```

The CMake `POST_BUILD` step copies the DLL into this exact folder, which is
where `ZHostABI.cs` expects `DllImport("ZEngineHost")` to find it.

Constraints for A3:

- Windows x64 only. Other platforms need their own native build plus a
  `PluginImporter` configuration (Editor menu `ZEngine/Host/Configure Native Plugin`).
- The DLL contains only `ZHostPlugin.cpp` (the std-only capability slice) and
  `ZUnityBridge.cpp` (the Unity adapter). It does **not** link `ZRuntime`.
- Because the package ships no `.dll.meta` (see `AGENTS.md §2.1`), Unity may
  initially treat the DLL as compatible with every platform. Run the menu
  command once after importing to restrict it.
