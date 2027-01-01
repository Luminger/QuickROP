#!/usr/bin/env python3
import argparse
import hashlib
import struct
import zipfile
from pathlib import Path

ARCHIVE_SHA256 = "54a4586e6ae9958b7ebcbd1a69f1a9ec63f4b50773c72a38f272b3e954d18d45"
ARCHIVE_PREFIX = "Switch Button Icons [Essential pack] 0.9/Solid Duo/"
ICONS = (
    (
        "control_A.png",
        "Light theme/A_Button.png",
        "b43df7267f818a986cc15b0bb76931ff4cd4b6954f3c7a7e4dc4af82eac7285e",
    ),
    (
        "control_B.png",
        "Light theme/B_Button.png",
        "06e94054bfc2f370f6f40e86b9e2e2ee7d58af0bebc7b77c3f815cd3aae1256d",
    ),
    (
        "control_X.png",
        "Light theme/X_Button.png",
        "fe15b166836c70e02beaaa0d4a620243a4336cbae43be417b5902631fd4e836e",
    ),
    (
        "control_Y.png",
        "Light theme/Y_Button.png",
        "b69866e6a455a058e6a5313806b78a799623c98d772843f669e4d4b1e5c06b3f",
    ),
    (
        "control_plus.png",
        "Light theme/Plus_Button.png",
        "a967456f6fb6d5f7c1abbc9ce114fc59e6cd721753896c615767b4ce6dce9a74",
    ),
    (
        "control_minus.png",
        "Light theme/Minus_Button.png",
        "a65a9db15d04548e0bd10432ee7eafddaca5244b75faa70da95b7b69bba9f236",
    ),
    (
        "control_stick_r.png",
        "Light theme/RightStick_Button_CORE.png",
        "b3978f79897a8be4450435c9efdea10191b42ed76b8b1225079386e9fb040b14",
    ),
    (
        "control_A_dark.png",
        "Dark theme/A_Button.png",
        "ddb728190f558a54f45128af77f698a38c1a762d1670ef1e33c25fb22488e0d2",
    ),
    (
        "control_B_dark.png",
        "Dark theme/B_Button.png",
        "7a623d12f7926cc3ee752fc2df4a524dababbb6f03d504435461012b63008cb6",
    ),
    (
        "control_X_dark.png",
        "Dark theme/X_Button.png",
        "86b36fde8223d7e7f4fe02352286344e70191391192cbcbd246db1b4739f64b7",
    ),
    (
        "control_Y_dark.png",
        "Dark theme/Y_Button.png",
        "23c2c714d43a6232b16d94840eef7cc8ccdaae392e1314d2ed6b998fc0ef0eea",
    ),
    (
        "control_plus_dark.png",
        "Dark theme/Plus_Button.png",
        "49745f87d0fca90779614646c68ec3fcf4b4022b17e49ed93547aa2bf1337ebe",
    ),
    (
        "control_minus_dark.png",
        "Dark theme/Minus_Button.png",
        "5a120add13196dbbfa57b3b2241d7d6d9db7496d9129dee5dcb1ccaa84213fd3",
    ),
    (
        "control_stick_r_dark.png",
        "Dark theme/RightStick_Button_CORE.png",
        "5e5cf0481aad85bf64f8e7921fcaad799807ed6d1a86a2d275850a6dd80f073f",
    ),
)


def verify_png(data: bytes, expected_sha256: str, name: str) -> None:
    if hashlib.sha256(data).hexdigest() != expected_sha256:
        raise ValueError(f"{name}: expected the pinned upstream PNG bytes")
    if len(data) < 24 or data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{name}: not a PNG")
    if struct.unpack_from(">II", data, 16) != (32, 32):
        raise ValueError(f"{name}: expected a 32x32 icon")


def main() -> None:
    parser = argparse.ArgumentParser()
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument(
        "--archive", type=Path, help="Import from the Gioele Casazza v0.9 ZIP"
    )
    choice.add_argument(
        "--check", action="store_true", help="Verify bundled icon bytes"
    )
    options = parser.parse_args()
    destination = Path(__file__).resolve().parents[1] / "romfs/icons"
    try:
        if options.check:
            for name, _, digest in ICONS:
                verify_png((destination / name).read_bytes(), digest, name)
            print("Controller icons match the pinned Gioele Casazza pack.")
            return
        archive = options.archive
        if hashlib.sha256(archive.read_bytes()).hexdigest() != ARCHIVE_SHA256:
            parser.error(
                "The ZIP differs from Gioele Casazza's reviewed v0.9 download."
            )
        verified: dict[str, bytes] = {}
        with zipfile.ZipFile(archive) as source:
            for name, member, digest in ICONS:
                info = source.getinfo(ARCHIVE_PREFIX + member)
                if info.file_size > 4096:
                    raise ValueError(f"{member}: unexpected icon size")
                data = source.read(info)
                verify_png(data, digest, member)
                verified[name] = data
        for name in sorted(verified):
            (destination / name).write_bytes(verified[name])
        print("Imported the Solid Duo light and dark controller icons.")
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
