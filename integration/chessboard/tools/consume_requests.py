"""美术资产生成队列的 Agent 侧消费入口。

分工（关键边界）：
  * Web 表单（web/asset-generate.html）只负责收单 + 展示状态，不调模型。
  * ImageGen（设计图）与混元图生 3D 是 WorkBuddy 内置 / 短时 token 能力，
    只能由 Agent（我）在会话里执行，本脚本不直接调它们。
  * 本脚本负责「确定性编排 + 状态回写」：把 queued 的 request 推进到
    asset_ready，每一步都写回 request.json 的 status + log，美术在 Web 页
    实时看到状态灯。

用法（Agent 侧执行）：
    python tools/consume_requests.py --list              # 看队列
    python tools/consume_requests.py --next              # 取下一个 queued，打印要做的生成步骤
    python tools/consume_requests.py --mark <id> designing   # 手动推进状态
    python tools/consume_requests.py --import <id> --source <glb> [--height m]
        # 混元 glb 生成后，接管进 style-pack-autumn.json 并回写 asset_ready

设计约定：
  * 队列文件 build/asset-requests/<asset_id>.request.json（不入 git）。
  * 状态机 queued -> designing -> generating -> importing -> asset_ready / failed。
  * import 复用 external_mesh.import_asset，但 reference_ready entry 没有 mesh
    路径，_install_asset 会 KeyError——所以 import 前先调用 _ensure_proxy()
    为单个 entry 填好 mesh/cache 路径（等价于 export_proxies 只处理一个，
    避免把已接管的资产降级回 proxy_zbrd）。
"""

from __future__ import annotations

import argparse
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

import external_mesh  # noqa: E402
import zboard  # noqa: E402

# 本地 Hunyuan3D-2.1 生成后端（WSL 侧）。惰性 import：只有 --generate 才需要，
# 避免 --list / --next 等只读命令在没配 WSL 的机器上报错。
try:
    import hunyuan3d_local  # noqa: E402
    _HAS_LOCAL_HY3D = True
except Exception:  # noqa: BLE001 - 后端可选
    hunyuan3d_local = None  # type: ignore[assignment]
    _HAS_LOCAL_HY3D = False

REQUESTS_DIR = os.path.join(ROOT, "build", "asset-requests")
STYLE_AUTUMN = os.path.join(ROOT, "style-pack-autumn.json")
VISUAL_AUTUMN = os.path.join(ROOT, "visual-pack-autumn.json")

STATUS_FLOW = ("queued", "designing", "generating", "importing", "asset_ready", "failed")

# sd-turbo 是英文文生图模型，对中文 prompt 几乎无响应（会输出空白图 → shape 模型
# 重建失败）。这里为秋日装饰物内置「中文 description → 英文 prompt」映射，request
# 里若有 prompt_en 字段则优先用它（美术手动指定覆盖）。
PROMPT_EN = {
    "autumn_leaves": "a pile of scattered red and orange maple leaves fallen on the ground",
    "bamboo_hat": "a woven bamboo conical Asian farmer hat with a wide brim",
    "bird_nest": "a bird nest woven from twigs and dry grass with a few eggs inside",
    "fence_stones": "a row of round green stones forming a low fence",
    "lantern_trunk": "a cluster of warm orange glowing paper lanterns hanging beside a tree trunk",
    "rock_ledge": "a raised mossy green rock platform with a few red leaves on its surface",
    "swing_animal": "a wooden swing hanging from a tree branch with a small white animal sitting on it",
}


def _load_request(asset_id: str) -> dict:
    path = os.path.join(REQUESTS_DIR, asset_id + ".request.json")
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def _save_request(request: dict) -> None:
    os.makedirs(REQUESTS_DIR, exist_ok=True)
    path = os.path.join(REQUESTS_DIR, request["asset_id"] + ".request.json")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(request, f, ensure_ascii=False, indent=2)
        f.write("\n")


def _append_log(request: dict, message: str) -> None:
    request.setdefault("log", []).append(message)


def _set_status(request: dict, status: str, message: str = "") -> None:
    request["status"] = status
    if message:
        _append_log(request, message)
    _save_request(request)


def list_requests() -> list[dict]:
    if not os.path.isdir(REQUESTS_DIR):
        return []
    items = []
    for name in sorted(os.listdir(REQUESTS_DIR)):
        if not name.endswith(".request.json"):
            continue
        with open(os.path.join(REQUESTS_DIR, name), "r", encoding="utf-8") as f:
            items.append(json.load(f))
    return items


def next_queued() -> dict | None:
    for r in list_requests():
        if r.get("status") == "queued":
            return r
    return None


def _design_prompt(request: dict) -> str:
    desc = request.get("description", "")
    return ("单体3D资产设计图，" + desc +
            "，秋日氛围，纯白背景，等距视角，单个完整物体")


def _ensure_proxy(asset_id: str, style_path: str = STYLE_AUTUMN) -> None:
    """为单个 reference_ready entry 填好 mesh/cache 路径（proxy_zbrd 代理），
    使 import_asset 的 _install_asset 能拿到 entry["mesh"]/entry["cache"]。

    等价于 export_proxies 只处理一个 entry，避免全局 --write-proxies 把已接管的
    资产降级回 proxy_zbrd。
    """
    with open(style_path, "r", encoding="utf-8") as f:
        pack = json.load(f)
    spec = zboard._load_spec() if hasattr(zboard, "_load_spec") else None
    # external_mesh 里的 spec 加载方式
    with open(os.path.join(ROOT, "board-spec.json"), "r", encoding="utf-8") as f:
        spec = json.load(f)

    contract = pack["external_mesh_contract"]
    entry = next(e for e in contract["items"] if e["asset_id"] == asset_id)
    if entry.get("status") == "asset_ready":
        return  # 已接管，无需 proxy

    with open(VISUAL_AUTUMN, "r", encoding="utf-8") as f:
        visual = json.load(f)

    glb = external_mesh.proxy_glb(asset_id, pack, visual)
    out_dir = os.path.join(ROOT, external_mesh.PROXY_DIR.replace("/", os.sep))
    os.makedirs(out_dir, exist_ok=True)
    glb_name = asset_id + ".glb"
    cache_name = asset_id + ".zbrd"
    style_id = entry["instances"][0]["id"]
    items = external_mesh.style_items(pack)
    item = items[style_id]
    part = zboard.Part(
        external_mesh._part_name(style_id, item),
        zboard.KIND_DECORATION,
        zboard.lod_mask_for(item["min_lod"]),
        "zboard_" + style_id, item.get("tag", ""),
        zboard._clamp_color(item.get("color") or [0.5, 0.5, 0.5, 1.0]),
        zboard.build_primitive(item, place=False))
    cache = external_mesh.glb_to_zbrd(glb, part)
    with open(os.path.join(out_dir, glb_name), "wb") as f:
        f.write(glb)
    with open(os.path.join(out_dir, cache_name), "wb") as f:
        f.write(cache)
    entry.update({
        "status": "asset_ready",
        "asset_origin": "proxy_zbrd",
        "mesh": external_mesh.PROXY_DIR + "/" + glb_name,
        "mesh_sha256": external_mesh.sha256_bytes(glb),
        "cache": external_mesh.PROXY_DIR + "/" + cache_name,
        "cache_sha256": external_mesh.sha256_bytes(cache),
        "pivot_offset": [0.0, 0.0, 0.0],
    })
    with open(style_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(pack, f, ensure_ascii=False, indent=2)
        f.write("\n")


def import_asset(asset_id: str, source: str, height: float | None,
                 style_path: str = STYLE_AUTUMN) -> None:
    """接管混元 glb：先 _ensure_proxy 填 mesh 路径（若 reference_ready），
    再 external_mesh.import_asset 原地替换为混元产物。"""
    _ensure_proxy(asset_id, style_path)
    report = external_mesh.import_asset(
        asset_id, source, origin="hunyuan_3d", height=height,
        texture_size=1024, style_path=style_path)
    print("IMPORTED %s scale=%s tris=%d" % (
        report["asset_id"], report["scale"], report["triangles"]))


def generate_and_import(asset_id: str, steps: int = 20,
                        target_faces: int = 60000,
                        style_path: str = STYLE_AUTUMN) -> None:
    """用本地 Hunyuan3D-2.1 文生 3D 生成一个装饰物，再接管进 style-pack。

    链路：request.description → hunyuan3d_local.generate_text（sd-turbo 文生图
    + Hunyuan3D shape，WSL 内执行）→ quadric decimation 压到 target_faces
    → external_mesh.import_asset（写契约路径 + 回写 sha256 + 派生 ZBRD 缓存）。
    产物先落在 D:/vllm/.workbuddy/outputs/3d/，接管后那份副本可删（契约里的
    mesh_sha256 是最终指纹）。
    """
    if not _HAS_LOCAL_HY3D:
        raise RuntimeError("本地 Hunyuan3D 后端不可用（缺 hunyuan3d_local）")
    request = _load_request(asset_id)
    # 中文 description 直接喂 sd-turbo（英文模型）会输出空白图；优先 request.prompt_en，
    # 其次内置英文映射，最后才回退 description（此时多半是英文或未登记的新资产）。
    prompt = (request.get("prompt_en")
              or PROMPT_EN.get(asset_id)
              or request.get("description")
              or request.get("label")
              or asset_id)
    height = request.get("height_m")
    print("GENERATING %s prompt=%r height=%sm steps=%d target_faces=%d" % (
        asset_id, prompt, height, steps, target_faces))
    result = hunyuan3d_local.generate_text(
        prompt, asset_id, steps=steps, target_faces=target_faces)
    if not result["ok"] or not result["glb"]:
        raise RuntimeError("文生 3D 失败：returncode=%s" % result.get("returncode"))
    if result.get("dec_stats"):
        ds = result["dec_stats"]
        print("DECIMATED %s: %d -> %d faces (target %d)" % (
            asset_id, ds["src_faces"], ds["out_faces"], ds["target_faces"]))
    print("GENERATED %s -> %s" % (asset_id, result["glb"]))
    import_asset(asset_id, result["glb"], height, style_path)


def submit_request(asset_id: str, description: str, zone: str,
                   anchor: list[float], height_m: float, label: str = "") -> dict:
    """统一收单入口：Unity 窗口 / Web 页 / Agent 三端共用这一份写 request 逻辑。

    返回写好的 request。asset_id 已存在时刷新描述/zone/height 并重置为 queued
    （幂等，方便美术反复提交同一资产）。
    """
    if not asset_id or any(c in asset_id for c in "/\\ :*?\"<>|"):
        raise ValueError("asset_id 非法（空或含路径字符）")
    if not description:
        raise ValueError("description 不能为空")
    request = {
        "asset_id": asset_id,
        "label": label or asset_id,
        "description": description,
        "zone": zone,
        "anchor": anchor,
        "height_m": height_m,
        "status": "queued",
        "log": [],
        "created_at": "",
    }
    existing = None
    for r in list_requests():
        if r["asset_id"] == asset_id:
            existing = r
            break
    if existing is not None:
        request["log"] = existing.get("log", [])
        request["created_at"] = existing.get("created_at", "")
    _save_request(request)
    return request


def main() -> int:
    parser = argparse.ArgumentParser(description="美术资产生成队列的 Agent 消费入口")
    parser.add_argument("--list", action="store_true", help="列出队列")
    parser.add_argument("--json-list", action="store_true",
                        help="以 JSON 输出队列（供 Unity 窗口/外部进程解析）")
    parser.add_argument("--submit", metavar="ID", help="提交一个新资产请求进队列")
    parser.add_argument("--label", default="", help="--submit 的语义标签")
    parser.add_argument("--description", default="", help="--submit 的一句话描述")
    parser.add_argument("--zone", default="", help="--submit 的落位 zone")
    parser.add_argument("--anchor", default="", help="--submit 的锚点 'x,y,z'")
    parser.add_argument("--next", action="store_true", help="取下一个 queued，打印生成步骤")
    parser.add_argument("--mark", nargs=2, metavar=("ID", "STATUS"),
                        help="手动推进状态")
    parser.add_argument("--import", dest="import_id", metavar="ID",
                        help="接管混元 glb 进 style-pack-autumn")
    parser.add_argument("--generate", dest="generate_id", metavar="ID",
                        help="用本地 Hunyuan3D-2.1 文生 3D 生成并接管（需 WSL）")
    parser.add_argument("--steps", type=int, default=20,
                        help="--generate 的 shape 采样步数（默认 20）")
    parser.add_argument("--target-faces", type=int, default=60000,
                        help="--generate 的降采样目标面数（默认 60000）")
    parser.add_argument("--source", default="", help="--import 的来源 glb")
    parser.add_argument("--height", type=float, default=None,
                        help="--import 的归一化高度（米）")
    args = parser.parse_args()

    if args.list:
        for r in list_requests():
            print("%-18s %-12s %s" % (r["asset_id"], r.get("status", "?"),
                                      r.get("description", "")[:40]))
        return 0

    if args.json_list:
        print(json.dumps(list_requests(), ensure_ascii=False))
        return 0

    if args.submit:
        try:
            anchor = [float(v) for v in args.anchor.split(",")] if args.anchor else None
            req = submit_request(args.submit, args.description, args.zone,
                                 anchor, args.height, args.label)
            print("SUBMITTED %s (zone=%s, height=%sm)" % (
                req["asset_id"], req["zone"], req["height_m"]))
        except (ValueError, json.JSONDecodeError) as exc:
            print("SUBMIT FAILED: %s" % exc)
            return 1
        return 0

    if args.next:
        r = next_queued()
        if r is None:
            print("队列为空")
            return 0
        print("NEXT %s (%s, zone=%s, height=%sm)" % (
            r["asset_id"], r.get("status"), r.get("zone"), r.get("height_m")))
        print("  [1] ImageGen prompt:")
        print("      " + _design_prompt(r))
        ref = "assets/style_refs/%s.png" % r["asset_id"]
        print("  [2] 混元图生 3D:")
        print("      python tools/hunyuan3d.py --image %s --out assets/external_meshes/%s.hunyuan.glb" % (
            ref, r["asset_id"]))
        print("  [3] 接管:")
        print("      python tools/consume_requests.py --import %s --source assets/external_meshes/%s.hunyuan.glb --height %s" % (
            r["asset_id"], r["asset_id"], r.get("height_m", "1.0")))
        _set_status(r, "designing", "已派单，开始生成设计图")
        return 0

    if args.mark:
        asset_id, status = args.mark
        if status not in STATUS_FLOW:
            print("非法 status：", status)
            return 2
        r = _load_request(asset_id)
        _set_status(r, status)
        print("MARKED %s -> %s" % (asset_id, status))
        return 0

    if args.import_id:
        if not args.source:
            print("--import 需要 --source <glb>")
            return 2
        r = _load_request(args.import_id)
        _set_status(r, "importing", "开始接管混元 glb")
        try:
            import_asset(args.import_id, args.source, args.height)
            _set_status(r, "asset_ready", "接管完成，已进 style-pack-autumn")
            print("DONE %s -> asset_ready" % args.import_id)
        except Exception as exc:  # noqa: BLE001 - 回写失败状态
            _set_status(r, "failed", "接管失败：%s" % exc)
            print("FAILED %s: %s" % (args.import_id, exc))
            return 1
        return 0

    if args.generate_id:
        r = _load_request(args.generate_id)
        _set_status(r, "generating", "本地 Hunyuan3D-2.1 文生 3D 中")
        try:
            generate_and_import(args.generate_id, steps=args.steps,
                                target_faces=args.target_faces)
            _set_status(r, "asset_ready", "文生 3D 完成，已接管进 style-pack-autumn")
            print("DONE %s -> asset_ready" % args.generate_id)
        except Exception as exc:  # noqa: BLE001 - 回写失败状态
            _set_status(r, "failed", "生成失败：%s" % exc)
            print("FAILED %s: %s" % (args.generate_id, exc))
            return 1
        return 0

    parser.print_help()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
