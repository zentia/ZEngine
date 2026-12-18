// ZEngine 装饰资产生成窗口：让美术在 Unity 里「一句话 → 图生 3D 资产进棋盘」。
//
// 架构分层（关键）：
//   Unity EditorWindow（本文件，Assets/Editor/ZEngineChessboard/，Unity 直接编译）
//     └─ Process.Start 调本地 Python 脚本
//   integration/chessboard/tools/consume_requests.py
//     ├─ --submit  ：收单写 build/asset-requests/<id>.request.json
//     ├─ --json-list：JSON 输出队列状态（本窗口解析）
//     └─ --import  ：接管混元 glb 进 style-pack-autumn.json
//   ［混元图生 3D 生成这一步现在由 WorkBuddy（短时 token + 每日额度）执行］
//   ［拿到长期 API 后，把 hunyuan3d.py 的 token 来源换成长期 key，即可全自助］
//
// 部署（UPM package 方式）：
//   源码放 G:/OSGame/Client_proj/Program/GameScripts/Packages/
//     com.tencent.osgame.deco-generator/Editor/ZDecoGeneratorWindow.cs
//   并在 Project/Packages/manifest.json 加：
//     "com.tencent.osgame.deco-generator":
//       "file:../../Program/GameScripts/Packages/com.tencent.osgame.deco-generator"
//   Editor 脚本用独立的 com.tencent.osgame.deco-generator.editor.asmdef
//   （includePlatforms: ["Editor"]），与 com.tencent.osgame.timeline 约定一致。
//
// 菜单：ZEngine/棋盘/装饰资产生成

#if UNITY_EDITOR
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text;
using UnityEditor;
using UnityEngine;

namespace ZEngine.Chessboard.EditorTools
{
    [Serializable]
    public class DecoRequestJson
    {
        public string asset_id;
        public string label;
        public string description;
        public string zone;
        public float[] anchor;
        public float height_m;
        public string status;
        public List<string> log;
    }

    public class ZDecoGeneratorWindow : EditorWindow
    {
        // 可配置路径（存 EditorPrefs，美术第一次填，之后记住）。
        private const string PrefPython = "ZEngineDeco.PythonExe";
        private const string PrefChessboard = "ZEngineDeco.ChessboardDir";

        private string _pythonExe = "python";
        private string _chessboardDir = "";
        private string _assetId = "";
        private string _description = "";
        private string _zone = "corner_se";
        private float _height = 1.0f;
        private string _status = "";
        private Vector2 _scroll = Vector2.zero;
        private List<DecoRequestJson> _queue = new List<DecoRequestJson>();

        private static readonly string[] Zones =
        {
            "corner_nw", "corner_se", "edge_n", "edge_s", "edge_w", "edge_e",
        };

        private static readonly Dictionary<string, string> ZoneLabels = new Dictionary<string, string>
        {
            { "corner_nw", "左上角" }, { "corner_se", "右下角" },
            { "edge_n", "上边缘" }, { "edge_s", "下边缘" },
            { "edge_w", "左边缘" }, { "edge_e", "右边缘" },
        };

        private static readonly Dictionary<string, string> ZoneAnchors = new Dictionary<string, string>
        {
            { "corner_nw", "-10.2,0,-9.0" }, { "corner_se", "10.2,0,9.0" },
            { "edge_n", "0,0,-9.7" }, { "edge_s", "0,0,9.7" },
            { "edge_w", "-11.0,0,0" }, { "edge_e", "11.0,0,0" },
        };

        [MenuItem("ZEngine/棋盘/装饰资产生成", false, 20)]
        public static void Open()
        {
            ZDecoGeneratorWindow window = GetWindow<ZDecoGeneratorWindow>("装饰资产生成");
            window.minSize = new Vector2(420, 560);
            window.Show();
        }

        private void OnEnable()
        {
            _pythonExe = EditorPrefs.GetString(PrefPython, "python");
            _chessboardDir = EditorPrefs.GetString(PrefChessboard, "");
            if (string.IsNullOrEmpty(_chessboardDir))
            {
                // 默认猜 ZEngine 仓库的 integration/chessboard 目录。
                _chessboardDir = GuessChessboardDir();
            }
            RefreshQueue();
        }

        private static string GuessChessboardDir()
        {
            // 从常见盘符找 integration/chessboard/tools/consume_requests.py。
            foreach (string drive in new[] { "E", "F", "G", "H", "I", "D" })
            {
                string candidate = drive + ":/Engine/ZEngine/integration/chessboard";
                if (File.Exists(Path.Combine(candidate, "tools/consume_requests.py")))
                {
                    return candidate;
                }
            }
            return "";
        }

        private void OnGUI()
        {
            _scroll = EditorGUILayout.BeginScrollView(_scroll);

            EditorGUILayout.LabelField("装饰资产生成", EditorStyles.boldLabel);
            EditorGUILayout.HelpBox(
                "填「要什么、放哪、多高」→ 提交进队列 → 生成 3D 资产并接管进棋盘。\n" +
                "生成这一步当前由 WorkBuddy 执行（混元短时 token + 每日额度），" +
                "拿到长期 API 后即可在窗口内全自助。",
                MessageType.Info);

            DrawSettings();
            DrawForm();
            DrawActions();
            DrawQueue();

            EditorGUILayout.EndScrollView();
        }

        private void DrawSettings()
        {
            EditorGUILayout.Space();
            EditorGUILayout.LabelField("路径设置", EditorStyles.boldLabel);
            _pythonExe = EditorGUILayout.TextField("Python", _pythonExe);
            _chessboardDir = EditorGUILayout.TextField("chessboard 目录", _chessboardDir);
            bool validDir = !string.IsNullOrEmpty(_chessboardDir)
                            && File.Exists(Path.Combine(_chessboardDir, "tools/consume_requests.py"));
            if (!validDir)
            {
                EditorGUILayout.HelpBox("chessboard 目录未找到 consume_requests.py，请确认路径。",
                    MessageType.Warning);
            }
            if (GUILayout.Button("记住路径并刷新", GUILayout.Height(22)))
            {
                EditorPrefs.SetString(PrefPython, _pythonExe);
                EditorPrefs.SetString(PrefChessboard, _chessboardDir);
                RefreshQueue();
            }
        }

        private void DrawForm()
        {
            EditorGUILayout.Space();
            EditorGUILayout.LabelField("我要一个装饰物", EditorStyles.boldLabel);
            _assetId = EditorGUILayout.TextField("资产名（英文 id）", _assetId);
            _description = EditorGUILayout.TextField("一句话描述", _description);

            int zoneIndex = Mathf.Max(0, Array.IndexOf(Zones, _zone));
            zoneIndex = EditorGUILayout.Popup("位置", zoneIndex, ZoneDisplayNames());
            _zone = Zones[zoneIndex];

            _height = EditorGUILayout.FloatField("目标高度（米）", _height);
            if (_height <= 0f) _height = 1.0f;
        }

        private static string[] ZoneDisplayNames()
        {
            string[] names = new string[Zones.Length];
            for (int i = 0; i < Zones.Length; i++)
            {
                names[i] = Zones[i] + " · " + ZoneLabels[Zones[i]];
            }
            return names;
        }

        private void DrawActions()
        {
            EditorGUILayout.Space();
            EditorGUILayout.BeginHorizontal();
            if (GUILayout.Button("提交进队列", GUILayout.Height(28)))
            {
                Submit();
            }
            if (GUILayout.Button("刷新队列", GUILayout.Height(28)))
            {
                RefreshQueue();
            }
            EditorGUILayout.EndHorizontal();
            if (!string.IsNullOrEmpty(_status))
            {
                EditorGUILayout.HelpBox(_status, MessageType.None);
            }
        }

        private void DrawQueue()
        {
            EditorGUILayout.Space();
            EditorGUILayout.LabelField("生成队列", EditorStyles.boldLabel);
            if (_queue.Count == 0)
            {
                EditorGUILayout.HelpBox("队列为空。填上面的表单提交第一个装饰物。", MessageType.Info);
                return;
            }
            foreach (DecoRequestJson req in _queue)
            {
                EditorGUILayout.BeginVertical("box");
                EditorGUILayout.LabelField(req.asset_id + "  [" + StatusLabel(req.status) + "]",
                    EditorStyles.boldLabel);
                if (!string.IsNullOrEmpty(req.description))
                {
                    EditorGUILayout.LabelField(req.description, EditorStyles.wordWrappedLabel);
                }
                EditorGUILayout.LabelField("位置 " + (req.zone ?? "—") + " · 高 "
                    + (req.height_m > 0f ? req.height_m + "m" : "—"),
                    EditorStyles.miniLabel);
                if (req.log != null && req.log.Count > 0)
                {
                    StringBuilder sb = new StringBuilder();
                    int start = Math.Max(0, req.log.Count - 3);
                    for (int i = start; i < req.log.Count; i++)
                    {
                        if (sb.Length > 0) sb.Append('\n');
                        sb.Append(req.log[i]);
                    }
                    EditorGUILayout.HelpBox(sb.ToString(), MessageType.None);
                }
                EditorGUILayout.EndVertical();
            }
        }

        private static string StatusLabel(string status)
        {
            switch (status)
            {
                case "queued": return "排队中";
                case "designing": return "生成设计图";
                case "generating": return "图生 3D";
                case "importing": return "接管进棋盘";
                case "asset_ready": return "已完成";
                case "failed": return "失败";
                default: return status ?? "?";
            }
        }

        // ---- Python 调用 ----

        private void Submit()
        {
            if (string.IsNullOrEmpty(_assetId) || string.IsNullOrEmpty(_description))
            {
                _status = "资产名和描述不能为空";
                return;
            }
            string anchor = ZoneAnchors.ContainsKey(_zone) ? ZoneAnchors[_zone] : "0,0,0";
            string args = BuildScriptArgs("--submit", _assetId,
                "--label", _assetId,
                "--description", _description,
                "--zone", _zone,
                "--anchor", anchor,
                "--height", _height.ToString("0.##"));
            RunPython(args, "提交中…");
        }

        private void RefreshQueue()
        {
            RunPython(BuildScriptArgs("--json-list"), null, refreshOnly: true);
        }

        private string BuildScriptArgs(params string[] args)
        {
            StringBuilder sb = new StringBuilder();
            sb.Append(Quote(Path.Combine(_chessboardDir, "tools/consume_requests.py")));
            foreach (string a in args)
            {
                sb.Append(' ');
                sb.Append(Quote(a));
            }
            return sb.ToString();
        }

        private static string Quote(string s)
        {
            // Windows cmd 下用双引号包裹，内部双引号转义。
            return "\"" + s.Replace("\"", "\\\"") + "\"";
        }

        private void RunPython(string args, string submitting, bool refreshOnly = false)
        {
            if (!File.Exists(Path.Combine(_chessboardDir, "tools/consume_requests.py")))
            {
                _status = "chessboard 目录无效，请先在上方填对路径";
                return;
            }
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo
                {
                    FileName = _pythonExe,
                    Arguments = args,
                    WorkingDirectory = _chessboardDir,
                    UseShellExecute = false,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    CreateNoWindow = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8,
                };
                using (Process proc = Process.Start(psi))
                {
                    string stdout = proc.StandardOutput.ReadToEnd();
                    string stderr = proc.StandardError.ReadToEnd();
                    proc.WaitForExit();
                    if (proc.ExitCode != 0)
                    {
                        _status = "Python 执行失败（exit " + proc.ExitCode + "）：" + stderr;
                        return;
                    }
                    if (refreshOnly)
                    {
                        _queue = ParseQueue(stdout);
                        _status = _queue.Count + " 个请求";
                    }
                    else
                    {
                        _status = stdout.Trim();
                        RefreshQueue();
                    }
                }
            }
            catch (Exception ex)
            {
                _status = "调用 Python 失败：" + ex.Message;
            }
        }

        private static List<DecoRequestJson> ParseQueue(string json)
        {
            try
            {
                string wrapped = "{\"items\":" + json.Trim() + "}";
                QueueWrapper wrapper = JsonUtility.FromJson<QueueWrapper>(wrapped);
                return wrapper != null ? wrapper.items : new List<DecoRequestJson>();
            }
            catch
            {
                return new List<DecoRequestJson>();
            }
        }

        [Serializable]
        private class QueueWrapper
        {
            public List<DecoRequestJson> items;
        }
    }
}
#endif
