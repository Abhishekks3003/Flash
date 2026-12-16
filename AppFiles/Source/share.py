"""Build a portable Windows x64 ZIP from the outputs of build.ps1."""
from pathlib import Path
import base64
import hashlib
import json
import shutil
import subprocess
import uuid
import zipfile

SOURCE = Path(__file__).resolve().parent
APP = SOURCE.parent
EXT = APP.parent / "extension"
OUTPUT = APP / "Releases" / "Flash-Windows-x64.zip"


def tool(name):
    found = shutil.which(name + ".exe")
    if not found:
        raise RuntimeError(f"Missing build dependency: {name}")
    return Path(found).resolve()


def payload():
    node = tool("node")
    ffmpeg = tool("ffmpeg")
    version = subprocess.check_output([node, "--version"], text=True).strip()
    ff = ffmpeg.parent.parent
    files = {
        "DownloadManager.exe": APP / "DownloadManager.exe",
        "AppFiles/Browser/VideoBridge.exe": APP / "VideoBridge.exe",
        "AppFiles/Browser/video-host.json": APP / "Browser/video-host.json",
        "AppFiles/tools/node.exe": node,
        "AppFiles/tools/ffmpeg.exe": ffmpeg,
        "AppFiles/tools/ffprobe.exe": ffmpeg.with_name("ffprobe.exe"),
        "AppFiles/licenses/Node-LICENSE.txt": SOURCE / f"Node-{version}-LICENSE.txt",
        "AppFiles/licenses/FFmpeg-LICENSE.txt": ff / "LICENSE",
        "AppFiles/licenses/FFmpeg-README.txt": ff / "README.txt",
        "START HERE.txt": SOURCE / "portable.txt",
    }
    for sub in ("media-runtime", "transfer_plugins"):
        for file in sorted((APP / sub).rglob("*")):
            if file.is_file() and "__pycache__" not in file.parts and file.suffix != ".pyc":
                files[file.relative_to(APP.parent).as_posix()] = file
    manifest = json.loads((EXT / "manifest.json").read_text(encoding="utf8"))
    names = {"manifest.json", manifest["background"]["service_worker"]}
    names.update(manifest["icons"].values())
    names.update(manifest["action"]["default_icon"].values())
    for script in manifest["content_scripts"]:
        names.update(script["js"])
    for name in sorted(names):
        files["extension/" + name] = EXT / name
    digest = hashlib.sha256(base64.b64decode(manifest["key"])).hexdigest()
    extension_id = "".join(chr(97 + int(c, 16)) for c in digest[:32])
    host = json.loads(files["AppFiles/Browser/video-host.json"].read_text(encoding="utf8"))
    if (host["allowed_origins"] != [f"chrome-extension://{extension_id}/"] or
            host["path"] != "VideoBridge.exe" or host["name"] != "local.download_manager.video"):
        raise ValueError("Browser host does not match extension")
    for expected in ("AppFiles/media-runtime/yt-dlp.exe",
                     "AppFiles/media-runtime/_internal/THIRD_PARTY_LICENSES.txt",
                     "AppFiles/transfer_plugins/download_manager/yt_dlp_plugins/postprocessor/transferdetails.py"):
        if expected not in files:
            raise FileNotFoundError(expected)
    for name, file in files.items():
        if not file.is_file() or file.is_symlink() or ".." in Path(name).parts:
            raise ValueError(f"Invalid payload: {file}")
    return files


def sha(stream):
    h = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
        h.update(chunk)
    return h.hexdigest()


if __name__ == "__main__":
    files = payload()
    OUTPUT.parent.mkdir(exist_ok=True)
    # Create the archive directly in Releases so it inherits the folder's
    # Windows permissions when a different account publishes the build.
    temp = OUTPUT.with_suffix(f".{uuid.uuid4().hex}.tmp")
    try:
        with zipfile.ZipFile(temp, "x", zipfile.ZIP_DEFLATED, compresslevel=5) as z:
            for name, file in files.items():
                z.write(file, "Flash/" + name)
        with zipfile.ZipFile(temp) as z:
            for name, file in files.items():
                with z.open("Flash/" + name) as packed, file.open("rb") as original:
                    if sha(original) != sha(packed):
                        raise ValueError("File verification failed: " + name)
        with temp.open("rb") as stream:
            digest = sha(stream)
        temp.replace(OUTPUT)
        OUTPUT.with_suffix(".zip.sha256").write_text(f"{digest}  {OUTPUT.name}\n", encoding="ascii")
        print(f"Verified {len(files)} files, {OUTPUT.stat().st_size} bytes, SHA256 {digest}")
    finally:
        temp.unlink(missing_ok=True)
