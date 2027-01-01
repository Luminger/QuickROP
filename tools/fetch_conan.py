#!/usr/bin/env python3
"""Download the pinned standalone Conan 2 binary into the repo cache."""
import hashlib
import platform
import shutil
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

VERSION = sys.argv[1] if len(sys.argv) > 1 else "2.36.0"
ROOT = Path(sys.argv[2] if len(sys.argv) > 2 else ".cache")
MACHINE = platform.machine().lower()
ARCH = {"amd64": "x86_64", "x86_64": "x86_64", "aarch64": "aarch64",
        "arm64": "aarch64"}.get(MACHINE)
if ARCH is None:
    raise SystemExit(f"unsupported machine architecture: {MACHINE}")
SYSTEM = platform.system()
BASE = f"https://github.com/conan-io/conan/releases/download/{VERSION}"


def release_asset():
    """Return (asset name, binary name) for this host, or fail clearly."""
    if SYSTEM == "Linux":
        return f"conan-{VERSION}-linux-{ARCH}.tgz", "conan"
    if SYSTEM == "Darwin":
        return f"conan-{VERSION}-macos-{ARCH}.tgz", "conan"
    if SYSTEM == "Windows":
        return f"conan-{VERSION}-windows-{ARCH}.zip", "conan.exe"
    raise SystemExit(f"unsupported host operating system: {SYSTEM}")


def download(url: str, target: Path) -> None:
    with urllib.request.urlopen(url, timeout=60) as response, target.open("wb") as output:
        while chunk := response.read(1 << 20):
            output.write(chunk)


def extract_binary(archive: Path, asset: str, binary_name: str, temp: Path) -> Path:
    """Pull the conan binary out of the release archive and return its path."""
    # The Windows zip carries conan.exe at its root; the Linux/macOS tarballs
    # nest the binary under bin/.
    suffix = "conan.exe" if asset.endswith(".zip") else f"bin/{binary_name}"
    if asset.endswith(".zip"):
        with zipfile.ZipFile(archive) as bundle:
            matches = [name for name in bundle.namelist()
                       if name.endswith(suffix) and not name.endswith("/")]
            if not matches:
                raise SystemExit(f"{asset} did not contain {suffix}")
            target = (temp / matches[0]).resolve()
            if not target.is_relative_to(temp.resolve()):
                raise SystemExit(f"unsafe path in {asset}: {matches[0]}")
            bundle.extract(matches[0], temp)
            return target
    with tarfile.open(archive, "r:gz") as tar:
        matches = [member for member in tar.getmembers()
                   if member.isfile() and member.name.endswith(suffix)]
        if not matches:
            raise SystemExit(f"{asset} did not contain {suffix}")
        target = (temp / matches[0].name).resolve()
        if not target.is_relative_to(temp.resolve()):
            raise SystemExit(f"unsafe path in {asset}: {matches[0].name}")
        tar.extract(matches[0], temp)
        return target


def main() -> None:
    asset, binary_name = release_asset()
    DEST = ROOT / f"conan-{VERSION}"
    BIN = DEST / "bin" / binary_name
    if BIN.exists():
        return
    ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT) as temp_dir:
        temp = Path(temp_dir)
        archive = temp / asset
        download(f"{BASE}/{asset}", archive)
        checksums = temp / f"{VERSION}-SHA-256.txt"
        download(f"{BASE}/{VERSION}-SHA-256.txt", checksums)
        expected = None
        for line in checksums.read_text().splitlines():
            fields = line.split()
            if len(fields) >= 2 and fields[-1] == asset:
                expected = fields[0].lower()
                break
        if expected is None:
            raise SystemExit(f"no checksum for {asset}")
        actual = hashlib.sha256(archive.read_bytes()).hexdigest()
        if actual != expected:
            raise SystemExit(f"checksum mismatch for {asset}: {actual} != {expected}")
        binary = extract_binary(archive, asset, binary_name, temp)
        DEST.mkdir(parents=True, exist_ok=True)
        BIN.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(binary, BIN)
    if SYSTEM != "Windows":
        BIN.chmod(0o755)
    if not BIN.exists():
        raise SystemExit(f"Conan archive did not contain {BIN}")


if __name__ == "__main__":
    main()
