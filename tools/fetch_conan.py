#!/usr/bin/env python3
import argparse
import hashlib
import platform
import shutil
import stat
import tarfile
import tempfile
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path
from pathlib import PurePosixPath

MAX_ARCHIVE_MEMBERS = 10000
MAX_MEMBER_BYTES = 512 * 1024 * 1024
CHECKSUM_FIELD_COUNT = 2


def release_asset(version: str, system: str, machine: str) -> tuple[str, str]:
    arch = {"amd64": "x86_64", "x86_64": "x86_64", "aarch64": "aarch64", "arm64": "aarch64"}.get(
        machine.lower()
    )
    if arch is None:
        raise SystemExit(f"unsupported machine architecture: {machine}")
    if system == "Linux":
        return f"conan-{version}-linux-{arch}.tgz", "conan"
    if system == "Darwin":
        mac_arch = "arm64" if arch == "aarch64" else arch
        return f"conan-{version}-macos-{mac_arch}.tgz", "conan"
    if system == "Windows":
        win_arch = "arm64" if arch == "aarch64" else arch
        return f"conan-{version}-windows-{win_arch}.zip", "conan.exe"
    raise SystemExit(f"unsupported host operating system: {system}")


def download(url: str, target: Path) -> None:
    parsed = urllib.parse.urlsplit(url)
    if (
        parsed.scheme != "https"
        or parsed.netloc != "github.com"
        or not parsed.path.startswith("/conan-io/conan/releases/download/")
    ):
        raise SystemExit(f"Expected a Conan release URL on github.com, got {url}")
    with urllib.request.urlopen(url, timeout=60) as response, target.open("wb") as output:  # noqa: S310
        while chunk := response.read(1 << 20):
            output.write(chunk)


def destination(directory: Path, name: str, strip_bin: bool) -> Path:
    parts = PurePosixPath(name).parts
    if not parts or name.startswith("/") or "\\" in name or ":" in parts[0] or ".." in parts:
        raise SystemExit(f"unsafe archive path: {name}")
    if strip_bin:
        if parts[0] != "bin":
            raise SystemExit(f"unexpected Conan archive path: {name}")
        parts = parts[1:]
    return directory.joinpath(*parts)


def extract_zip(archive: Path, asset: str, directory: Path) -> None:
    with zipfile.ZipFile(archive) as bundle:
        members = bundle.infolist()
        if len(members) > MAX_ARCHIVE_MEMBERS:
            raise SystemExit(f"too many Conan archive entries: {asset}")
        for member in members:
            target = destination(directory, member.filename, strip_bin=False)
            if member.file_size > MAX_MEMBER_BYTES or stat.S_ISLNK(member.external_attr >> 16):
                raise SystemExit(f"unsafe Conan archive entry: {member.filename}")
            if member.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.open(member) as source, target.open("wb") as output:
                    shutil.copyfileobj(source, output)


def extract_tar(archive: Path, asset: str, directory: Path) -> None:
    with tarfile.open(archive, "r:gz") as bundle:
        members = bundle.getmembers()
        if len(members) > MAX_ARCHIVE_MEMBERS:
            raise SystemExit(f"too many Conan archive entries: {asset}")
        for member in members:
            target = destination(directory, member.name, strip_bin=True)
            if member.size > MAX_MEMBER_BYTES or not (member.isdir() or member.isfile()):
                raise SystemExit(f"unsafe Conan archive entry: {member.name}")
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                source = bundle.extractfile(member)
                if source is None:
                    raise SystemExit(f"missing Conan archive entry: {member.name}")
                target.parent.mkdir(parents=True, exist_ok=True)
                with source, target.open("wb") as output:
                    shutil.copyfileobj(source, output)


def extract_bundle(archive: Path, asset: str, binary_name: str, directory: Path) -> None:
    if asset.endswith(".zip"):
        extract_zip(archive, asset, directory)
    else:
        extract_tar(archive, asset, directory)
    if not (directory / binary_name).is_file() or not (directory / "_internal").is_dir():
        raise SystemExit(f"Conan archive is missing {binary_name} or its runtime: {asset}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Install a pinned standalone Conan release.")
    parser.add_argument("--version", required=True, help="Conan release version")
    parser.add_argument("--cache-dir", required=True, type=Path, help="Download cache directory")
    args = parser.parse_args()
    asset, binary_name = release_asset(args.version, platform.system(), platform.machine())
    root = args.cache_dir
    dest = root / f"conan-{args.version}"
    binary = dest / "bin" / binary_name
    if binary.is_file() and (binary.parent / "_internal").is_dir():
        return
    root.mkdir(parents=True, exist_ok=True)
    base = f"https://github.com/conan-io/conan/releases/download/{args.version}"
    with tempfile.TemporaryDirectory(dir=root) as temp_dir:
        temp = Path(temp_dir)
        archive = temp / asset
        download(f"{base}/{asset}", archive)
        checksums = temp / f"{args.version}-SHA-256.txt"
        download(f"{base}/{checksums.name}", checksums)
        expected = None
        for line in checksums.read_text().splitlines():
            fields = line.split()
            if len(fields) >= CHECKSUM_FIELD_COUNT and fields[-1] == asset:
                expected = fields[0].lower()
                break
        if expected is None:
            raise SystemExit(f"no checksum for {asset}")
        actual = hashlib.sha256(archive.read_bytes()).hexdigest()
        if actual != expected:
            raise SystemExit(f"checksum mismatch for {asset}: {actual} != {expected}")
        unpacked = temp / "unpacked"
        unpacked_bin = unpacked / "bin"
        extract_bundle(archive, asset, binary_name, unpacked_bin)
        if dest.exists():
            shutil.rmtree(dest)
        shutil.move(str(unpacked), str(dest))
    if platform.system() != "Windows":
        binary.chmod(0o755)
    if not binary.is_file():
        raise SystemExit(f"Conan archive did not contain {binary}")


if __name__ == "__main__":
    main()
