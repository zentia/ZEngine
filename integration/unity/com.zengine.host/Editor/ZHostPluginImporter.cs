// =============================================================================
// 把 native DLL 限定到 Windows x64 / Editor。
// -----------------------------------------------------------------------------
// ★ 为什么不用 .dll.meta：AGENTS.md §2.1 规定 ZEngine 资产系统不使用
//   Unity 风格的 .meta sidecar。UPM 包是宿主分发产物，Unity 会为包内文件
//   自动生成 .meta 到 Library；但为了不在仓库里引入 .meta，这里改为提供
//   一个显式的菜单命令，在 Unity 里点一次就把 PluginImporter 设置好。
//
//   若团队后续决定随包固定 GUID，可由 Unity 生成 .meta 后提交 —— 那是
//   Unity 包的文件，不属于 ZEngine 资产系统，不违反 §2.1。
// =============================================================================

#if UNITY_EDITOR
using UnityEditor;
using UnityEngine;

namespace ZEngine.Host.Editor
{
    public static class ZHostPluginImporter
    {
        private const string k_DllPath =
            "Packages/com.zengine.host/Plugins/Windows/x86_64/ZEngineHost.dll";

        [MenuItem("ZEngine/Host/Configure Native Plugin")]
        public static void Configure()
        {
            PluginImporter importer = AssetImporter.GetAtPath(k_DllPath) as PluginImporter;
            if (importer == null)
            {
                Debug.LogError("ZEngine: cannot find PluginImporter at " + k_DllPath +
                               ". Build integration/unity/native first, then refresh Assets.");
                return;
            }

            importer.SetCompatibleWithAnyPlatform(false);
            importer.SetCompatibleWithEditor(true);
            importer.SetEditorData("CPU", "X86_64");
            importer.SetCompatibleWithPlatform(BuildTarget.StandaloneWindows64, true);
            importer.SaveAndReimport();
            Debug.Log("ZEngine: ZEngineHost.dll configured for Editor + StandaloneWindows64 (x86_64).");
        }
    }
}
#endif
