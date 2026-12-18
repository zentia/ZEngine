"""宣发页专用静态服务（不要用 `python -m http.server` 直接起）。

原因：Windows 上 Python 的 `mimetypes` 常把 `.mjs` 识别成 `text/plain`，
浏览器对 ES module 强制严格 MIME 检查，于是 `import './zbrd.mjs'` 会直接失败
（页面停留在"载入中"）。本脚本显式声明 `.mjs` / `.js` / `.json` / `.zbrd`。

用法（仓库根执行）：
    python integration/chessboard/tools/serve.py
    # 数据验证页  http://127.0.0.1:8080/web/
    # 沉浸式宣发页 http://127.0.0.1:8080/web/starry.html
    # 12 个画境   http://127.0.0.1:8080/web/starry.html?world=<worlds.json 里的 id>
    #              （页面右上角下拉框也可切换，视觉包在 web/worlds.json）

或在 chessboard 目录内：
    python tools/serve.py --port 8080
"""

from __future__ import annotations

import argparse
import functools
import http.server
import json
import os
import socketserver

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REQUESTS_DIR = os.path.join(ROOT, "build", "asset-requests")

MIME = {
    ".mjs": "text/javascript; charset=utf-8",
    ".js": "text/javascript; charset=utf-8",
    ".json": "application/json; charset=utf-8",
    ".zbrd": "application/octet-stream",
    ".css": "text/css; charset=utf-8",
    ".html": "text/html; charset=utf-8",
    ".jpg": "image/jpeg",
    ".jpeg": "image/jpeg",
    ".png": "image/png",
}


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, **MIME}

    def guess_type(self, path):
        extension = os.path.splitext(path)[1].lower()
        if extension in MIME:
            return MIME[extension]
        return super().guess_type(path)

    # ---- 美术资产生成收单接口（纯本地，把表单落成 request.json 进队列）----

    def _send_json(self, payload, status=200):
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _read_json_body(self):
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length) if length else b"{}"
        return json.loads(raw.decode("utf-8") or "{}")

    def _list_requests(self):
        os.makedirs(REQUESTS_DIR, exist_ok=True)
        items = []
        for name in sorted(os.listdir(REQUESTS_DIR)):
            if not name.endswith(".request.json"):
                continue
            try:
                with open(os.path.join(REQUESTS_DIR, name), "r", encoding="utf-8") as f:
                    items.append(json.load(f))
            except (OSError, json.JSONDecodeError):
                continue
        return items

    def do_POST(self):  # noqa: N802 - 基类命名
        if self.path.rstrip("/") == "/api/asset-requests":
            try:
                data = self._read_json_body()
                asset_id = str(data.get("asset_id", "")).strip()
                if not asset_id or any(c in asset_id for c in "/\\ :*?\"<>|"):
                    self._send_json({"ok": False, "error": "asset_id 非法（空或含路径字符）"}, 400)
                    return
                label = str(data.get("label", "")).strip() or asset_id
                description = str(data.get("description", "")).strip()
                zone = str(data.get("zone", "")).strip()
                anchor = data.get("anchor")
                height_m = data.get("height_m")
                request = {
                    "asset_id": asset_id,
                    "label": label,
                    "description": description,
                    "zone": zone,
                    "anchor": anchor,
                    "height_m": height_m,
                    "status": "queued",
                    "log": [],
                    "created_at": data.get("created_at", ""),
                }
                os.makedirs(REQUESTS_DIR, exist_ok=True)
                path = os.path.join(REQUESTS_DIR, asset_id + ".request.json")
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    json.dump(request, f, ensure_ascii=False, indent=2)
                    f.write("\n")
                self._send_json({"ok": True, "request": request})
            except (OSError, ValueError) as exc:
                self._send_json({"ok": False, "error": str(exc)}, 500)
            return
        self.send_error(404, "Not Found")

    def do_GET(self):  # noqa: N802 - 基类命名
        if self.path.rstrip("/") == "/api/asset-requests":
            self._send_json({"ok": True, "requests": self._list_requests()})
            return
        super().do_GET()

    def end_headers(self):
        # 改 spec / 重新生成 ZBRD 后刷新即可看到变化，避免浏览器缓存旧几何。
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, format, *args):  # noqa: A002 - 与基类签名保持一致
        pass


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main() -> int:
    parser = argparse.ArgumentParser(description="serve the ZEngine chessboard promo page")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--bind", default="127.0.0.1")
    args = parser.parse_args()
    handler = functools.partial(Handler, directory=ROOT)
    with Server((args.bind, args.port), handler) as server:
        print("ZEngine chessboard: http://%s:%d/web/" % (args.bind, args.port))
        print("serving %s (Ctrl+C to stop)" % ROOT)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
