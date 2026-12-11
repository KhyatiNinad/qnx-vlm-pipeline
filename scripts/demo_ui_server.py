#!/usr/bin/env python3
"""
Zero-dependency local UI + reverse proxy server for the QNX ADAS VLM + Decision
Demo Console (`scripts/demo_console.html`).

Serves the light frosted-glass UI on http://127.0.0.1:<port>/, serves open-source
dashcam videos from `submissions/media/` (with Range support & attribution), and proxies:
  - /vlm/*      -> QNX OS 8.0 `llama-server --mmproj` (default http://127.0.0.1:18080)
  - /decision/* -> QNX OS 8.0 `ladecided --serve-http` (default http://127.0.0.1:18081)

  # Live QNX 8.0 mode (proxies to llama-server + ladecided over SSH tunnels):
  python3 scripts/demo_ui_server.py --port 3000 \
    --vlm-upstream http://127.0.0.1:18080 \
    --decision-upstream http://127.0.0.1:18081

  # Offline dry-run mode (test video & UI flow locally without QNX QEMU):
  python3 scripts/demo_ui_server.py --port 3000 --offline-mock
"""

import argparse
import http.server
import json
import mimetypes
import socketserver
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
UI_HTML_PATH = Path(__file__).resolve().parent / "demo_console.html"
MEDIA_DIR = ROOT_DIR / "submissions" / "media"

KNOWN_ATTRIBUTIONS = {
    "Dashcam_video_of_driving_through_Kose_in_December_2021.webm": {
        "short_label": "Kose Drive (2m 27s)",
        "title": "Dashcam video of driving through Kose in December 2021 (2m 27s)",
        "author": "Sillerkiil",
        "license": "CC BY-SA 4.0 (Creative Commons Attribution-ShareAlike 4.0)",
        "source": "https://commons.wikimedia.org/wiki/File:Dashcam_video_of_driving_through_Kose_in_December_2021.webm",
    },
    "Cäcilienbrücke_Oldenburg_(Dashcam).webm": {
        "short_label": "Oldenburg Bridge (19s)",
        "title": "Cäcilienbrücke Oldenburg (Dashcam, 19s)",
        "author": "Jacek Rużyczka",
        "license": "CC BY-SA 4.0 (Creative Commons Attribution-ShareAlike 4.0)",
        "source": "https://commons.wikimedia.org/wiki/File:C%C3%A4cilienbr%C3%BCcke_Oldenburg_(Dashcam).webm",
    },
    "kose-dashcam-2021.webm": {
        "short_label": "Kose Drive (2m 27s)",
        "title": "Dashcam video of driving through Kose in December 2021 (2m 27s)",
        "author": "Sillerkiil",
        "license": "CC BY-SA 4.0 (Creative Commons Attribution-ShareAlike 4.0)",
        "source": "https://commons.wikimedia.org/wiki/File:Dashcam_video_of_driving_through_Kose_in_December_2021.webm",
    },
    "oldenburg-dashcam-19s.webm": {
        "short_label": "Oldenburg Bridge (19s)",
        "title": "Cäcilienbrücke Oldenburg (Dashcam, 19s)",
        "author": "Jacek Rużyczka",
        "license": "CC BY-SA 4.0 (Creative Commons Attribution-ShareAlike 4.0)",
        "source": "https://commons.wikimedia.org/wiki/File:C%C3%A4cilienbr%C3%BCcke_Oldenburg_(Dashcam).webm",
    },
}


class ReusableTCPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def make_handler(vlm_upstream: str, decision_upstream: str, offline_mock: bool = False):
    vlm_base = vlm_upstream.rstrip("/")
    dec_base = decision_upstream.rstrip("/")
    mock_counter = {"n": 0}

    class DemoHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args) -> None:
            pass

        def _send_json(self, code: int, payload: bytes) -> None:
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

        def _serve_media_manifest(self) -> None:
            videos = []
            if MEDIA_DIR.is_dir():
                for p in sorted(MEDIA_DIR.iterdir()):
                    if p.is_file() and p.suffix.lower() in (".mp4", ".webm", ".ogv", ".mov"):
                        attr = KNOWN_ATTRIBUTIONS.get(
                            p.name,
                            {
                                "title": p.name,
                                "author": "Open-Source / Local Contributor",
                                "license": "See submissions/media/ATTRIBUTION.md",
                                "source": "submissions/media/" + p.name,
                            },
                        )
                        videos.append({"filename": p.name, "url": f"/media/{urllib.parse.quote(p.name)}", **attr})
            self._send_json(200, json.dumps({"videos": videos}).encode())

        def _serve_media_file(self, rel_name: str) -> None:
            safe_name = Path(urllib.parse.unquote(rel_name)).name
            target = (MEDIA_DIR / safe_name).resolve()
            if not target.is_file() or MEDIA_DIR.resolve() not in target.parents:
                self.send_error(404, "Media not found")
                return

            size = target.stat().st_size
            ctype, _ = mimetypes.guess_type(str(target))
            if not ctype:
                ctype = "video/webm" if target.suffix.lower() == ".webm" else "application/octet-stream"

            range_hdr = self.headers.get("Range")
            if range_hdr and range_hdr.startswith("bytes="):
                spec = range_hdr[6:].split(",")[0].strip()
                parts = spec.split("-")
                start = int(parts[0]) if parts[0] else 0
                end = int(parts[1]) if len(parts) > 1 and parts[1] else size - 1
                end = min(end, size - 1)
                length = max(0, end - start + 1)
                self.send_response(206)
                self.send_header("Content-Type", ctype)
                self.send_header("Accept-Ranges", "bytes")
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
                self.send_header("Content-Length", str(length))
                self.end_headers()
                with target.open("rb") as f:
                    f.seek(start)
                    remaining = length
                    while remaining > 0:
                        chunk = f.read(min(65536, remaining))
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        remaining -= len(chunk)
                return

            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            with target.open("rb") as f:
                while True:
                    chunk = f.read(65536)
                    if not chunk:
                        break
                    self.wfile.write(chunk)

        def _proxy(self, upstream_base: str, stripped_path: str, method: str, label: str) -> None:
            target = f"{upstream_base}{stripped_path}"
            length = int(self.headers.get("Content-Length", "0") or "0")
            body = self.rfile.read(length) if length > 0 else None
            headers = {}
            if body is not None:
                headers["Content-Type"] = self.headers.get("Content-Type", "application/json")
            req = urllib.request.Request(target, data=body, headers=headers, method=method)
            try:
                with urllib.request.urlopen(req, timeout=180) as resp:
                    data = resp.read()
                    self._send_json(resp.status, data)
            except urllib.error.HTTPError as err:
                data = err.read()
                if not data:
                    data = json.dumps({"ok": False, "error": f"HTTP_{err.code}", "detail": str(err)}).encode()
                self._send_json(err.code, data)
            except Exception as exc:
                err_payload = json.dumps(
                    {
                        "ok": False,
                        "error": f"{label}_UNREACHABLE",
                        "detail": f"Cannot reach {label} at {upstream_base}: {exc}",
                    }
                ).encode()
                self._send_json(502, err_payload)

        def do_GET(self) -> None:
            if self.path == "/" or self.path == "/index.html":
                html = UI_HTML_PATH.read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(html)))
                self.end_headers()
                self.wfile.write(html)
                return
            if self.path == "/media-manifest.json":
                self._serve_media_manifest()
                return
            if self.path.startswith("/media/"):
                self._serve_media_file(self.path[7:])
                return
            if self.path.startswith("/vlm/"):
                if offline_mock:
                    if self.path == "/vlm/health":
                        self._send_json(200, json.dumps({"status": "ok", "mode": "offline_mock"}).encode())
                        return
                    self.send_error(404, "Not Found")
                    return
                self._proxy(vlm_base, self.path[4:], "GET", "VLM_SERVER")
                return
            if self.path.startswith("/decision/"):
                if offline_mock:
                    self._send_json(200, json.dumps({"models": [{"id": "laya-latest", "mode": "offline_mock"}]}).encode())
                    return
                self._proxy(dec_base, self.path[9:], "GET", "DECISION_SERVER")
                return
            self.send_error(404, "Not Found")

        def do_POST(self) -> None:
            if self.path.startswith("/vlm/"):
                if offline_mock:
                    length = int(self.headers.get("Content-Length", "0") or "0")
                    if length > 0:
                        self.rfile.read(length)
                    mock_counter["n"] += 1
                    samples = [
                        "A red sedan is leading in the clear lane ahead under a green traffic signal.",
                        "A pedestrian wearing a high-visibility jacket is walking across the marked crosswalk.",
                        "Three orange construction cones are blocking the right lane ahead.",
                    ]
                    cap = samples[(mock_counter["n"] - 1) % len(samples)]
                    self._send_json(200, json.dumps({
                        "choices": [{"message": {"content": f"[OFFLINE MOCK] {cap}"}}]
                    }).encode())
                    return
                self._proxy(vlm_base, self.path[4:], "POST", "VLM_SERVER")
                return
            if self.path.startswith("/decision/"):
                if offline_mock:
                    length = int(self.headers.get("Content-Length", "0") or "0")
                    body = self.rfile.read(length) if length > 0 else b"{}"
                    req_json = json.loads(body.decode("utf-8", errors="replace"))
                    state_txt = str(req_json.get("state", "")).lower()
                    qs = req_json.get("questions", {})
                    if isinstance(qs, list):
                        feats = qs[0].get("features", [0.1]) if qs else [0.1]
                        p_true = 0.86 if (sum(feats) / max(1, len(feats))) > 0.5 else 0.14
                        self._send_json(200, json.dumps({
                            "ok": True, "latency_ms": 0.4,
                            "answers": [{"id": "pedestrian_hazard", "qtype": "noul", "p_true": p_true, "decision": p_true >= 0.5}]
                        }).encode())
                        return
                    if "pedestrian" in state_txt or "crosswalk" in state_txt:
                        res = {"pedestrian_hazard": {"noul": True}, "brake_urgency": {"expected_score": 2.75}, "lane_action": {"choice": "BRAKE_YIELD"}}
                    elif "cone" in state_txt or "obstacle" in state_txt:
                        res = {"pedestrian_hazard": {"noul": False}, "brake_urgency": {"expected_score": 1.65}, "lane_action": {"choice": "SLOW_DOWN"}}
                    else:
                        res = {"pedestrian_hazard": {"noul": False}, "brake_urgency": {"expected_score": 0.15}, "lane_action": {"choice": "KEEP_LANE"}}
                    self._send_json(200, json.dumps({"ok": True, "latency_ms": 1.2, "results": res}).encode())
                    return
                self._proxy(dec_base, self.path[9:], "POST", "DECISION_SERVER")
                return
            self.send_error(404, "Not Found")

    return DemoHandler


def main() -> None:
    parser = argparse.ArgumentParser(description="QNX ADAS VLM + Decision Demo Console Server")
    parser.add_argument("--port", type=int, default=3000, help="Local UI port (default: 3000)")
    parser.add_argument("--vlm-upstream", default="http://127.0.0.1:18080", help="Upstream llama-server URL")
    parser.add_argument("--decision-upstream", default="http://127.0.0.1:18081", help="Upstream ladecided URL")
    parser.add_argument("--offline-mock", action="store_true", help="Serve mock VLM + ADAS responses for offline video testing")
    args = parser.parse_args()

    if not UI_HTML_PATH.is_file():
        raise FileNotFoundError(f"Missing UI file: {UI_HTML_PATH}")

    server = ReusableTCPServer(("127.0.0.1", args.port), make_handler(args.vlm_upstream, args.decision_upstream, args.offline_mock))
    print(f"[demo-ui] ADAS VLM + Decision Console at http://127.0.0.1:{args.port}")
    if args.offline_mock:
        print("[demo-ui] Mode: OFFLINE MOCK (testing video & UI flow without QNX QEMU)")
    else:
        print(f"[demo-ui] Proxying /vlm/* -> {args.vlm_upstream} | /decision/* -> {args.decision_upstream}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[demo-ui] Stopped.")


if __name__ == "__main__":
    main()
