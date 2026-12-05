"""Build the standalone Games worker with a content-versioned offline cache."""

from hashlib import sha256
import json
from pathlib import Path
import posixpath

from mkdocs.structure.files import File


APP = "games/app/"
MODULES = "_javascript/browser_games/"
GAME_ASSETS = "_assets/browser-games/"
SHARED = {
    "_stylesheets/browser_games.css",
    "_javascript/lora_ota_port.js",
    "_javascript/lora_ota_wifi_port.js",
    "_javascript/lora_ota_companion.js",
}


def on_files(files, config):
    worker = Path(__file__).with_name("games_service_worker.js").read_text(encoding="ascii")
    digest = sha256(worker.encode("ascii"))
    urls = []
    selected = [
        file for file in files
        if file.src_uri.startswith((APP, MODULES, GAME_ASSETS)) or file.src_uri in SHARED
    ]
    for file in sorted(selected, key=lambda item: item.src_uri):
        digest.update(file.src_uri.encode("utf-8") + b"\0")
        digest.update(sha256(file.content_bytes).digest())
        url = "./" if file.src_uri == APP + "index.html" else posixpath.relpath(file.dest_uri, APP)
        urls.append(url)
    header = f"const offlineVersion = {json.dumps(digest.hexdigest()[:24])};\n"
    header += f"const offlineFiles = {json.dumps(urls, indent=2)};\n"
    files.append(File.generated(config, APP + "sw.js", content=header + worker))
    return files
