"""Exercise the actual installer against a loopback pack with no game data."""
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Thread
import zipfile


def digest(data):
    return hashlib.sha256(data).hexdigest()


class PackServer(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path not in self.server.files:
            self.send_error(404)
            return
        data = self.server.files[self.path]
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


def exercise(game, root, server):
    url = f"http://127.0.0.1:{server.server_port}"
    stream = io.BytesIO()
    name = "0123456789abcdef"
    manifest = {"version": "1.0", "atlases": [{
        "file": name + ".webp", "atlas_sha256": digest(b"art"),
        "reference_file": name + ".ref.png", "reference_sha256": digest(b"ref"),
    }]}
    with zipfile.ZipFile(stream, "w") as archive:
        archive.writestr("manifest.json", json.dumps(manifest))
        archive.writestr(name + ".webp", b"art")
        archive.writestr(name + ".ref.png", b"ref")
    blob = stream.getvalue()
    path = "/pe2/upscale-v1.0.zip"
    catalog = {"version": "1.0", "format": "webp-reference-png", "size": len(blob),
               "sha256": digest(blob), "url": url + path}
    server.files = {"/pe2/api/mods/upscale/latest": json.dumps(catalog).encode(), path: blob}
    Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ, PE2_CONFIG_DIR=str(root), PE2_HD_SERVER=url,
               PSYZ_HEADLESS="1", SDL_AUDIODRIVER="dummy", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    settings = root / "settings.ini"
    for base in [root, root / "Second drive", root]:
        if settings.exists():
            retained = [line for line in settings.read_text().splitlines() if not line.startswith("hd_install_base=")]
            settings.write_text("\n".join(retained + [f"hd_install_base={base}", ""]))
        subprocess.run([game, "--download-hd"], env=env, check=True, timeout=30)
        dest = base / "mods/upscale"
        active = Path(json.loads((dest / "active.json").read_text())["directory"])
        assert active.parent == dest and (active / (name + ".webp")).read_bytes() == b"art"
        assert not list(dest.glob("*.partial*"))
        assert f"hd_background_path={active}" in settings.read_text()
        subprocess.run([game, "--verify-hd"], env=env, check=True, timeout=30)
    assert len(list((root / "mods/upscale").glob("v*"))) == 1
    assert (root / "Second drive/mods/upscale/active.json").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp, HTTPServer(("127.0.0.1", 0), PackServer) as server:
        exercise(sys.argv[1], Path(tmp), server)
