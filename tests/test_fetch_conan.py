import io
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

from tools.fetch_conan import extract_bundle
from tools.fetch_conan import release_asset


class ConanBundleTests(unittest.TestCase):
    def test_tarball_keeps_runtime_next_to_executable(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root) / "conan.tgz"
            with tarfile.open(archive, "w:gz") as bundle:
                for name, content in (
                    ("bin/conan", b"executable"),
                    ("bin/_internal/libpython.so", b"runtime"),
                ):
                    member = tarfile.TarInfo(name)
                    member.size = len(content)
                    bundle.addfile(member, io.BytesIO(content))
            target = Path(root) / "unpacked" / "bin"

            extract_bundle(archive, "conan.tgz", "conan", target)

            self.assertEqual((target / "conan").read_bytes(), b"executable")
            self.assertEqual((target / "_internal/libpython.so").read_bytes(), b"runtime")

    def test_zip_keeps_runtime_next_to_executable(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root) / "conan.zip"
            with zipfile.ZipFile(archive, "w") as bundle:
                bundle.writestr("conan.exe", b"executable")
                bundle.writestr("_internal/python311.dll", b"runtime")
            target = Path(root) / "unpacked" / "bin"

            extract_bundle(archive, "conan.zip", "conan.exe", target)

            self.assertEqual((target / "conan.exe").read_bytes(), b"executable")
            self.assertEqual((target / "_internal/python311.dll").read_bytes(), b"runtime")

    def test_rejects_archive_path_outside_bin(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root) / "conan.tgz"
            with tarfile.open(archive, "w:gz") as bundle:
                member = tarfile.TarInfo("bin/../../outside")
                member.size = 1
                bundle.addfile(member, io.BytesIO(b"x"))

            with self.assertRaisesRegex(SystemExit, "unsafe archive path"):
                extract_bundle(archive, "conan.tgz", "conan", Path(root) / "unpacked/bin")
            self.assertFalse((Path(root) / "outside").exists())

    def test_rejects_missing_runtime(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root) / "conan.zip"
            with zipfile.ZipFile(archive, "w") as bundle:
                bundle.writestr("conan.exe", b"executable")

            with self.assertRaisesRegex(SystemExit, "missing conan.exe or its runtime"):
                extract_bundle(archive, "conan.zip", "conan.exe", Path(root) / "unpacked/bin")

    def test_host_archive_names(self) -> None:
        self.assertEqual(
            release_asset("2.36.0", "Linux", "x86_64"), ("conan-2.36.0-linux-x86_64.tgz", "conan")
        )
        self.assertEqual(
            release_asset("2.36.0", "Darwin", "arm64"), ("conan-2.36.0-macos-arm64.tgz", "conan")
        )
        self.assertEqual(
            release_asset("2.36.0", "Windows", "ARM64"),
            ("conan-2.36.0-windows-arm64.zip", "conan.exe"),
        )


if __name__ == "__main__":
    unittest.main()
