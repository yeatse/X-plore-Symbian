#!/usr/bin/env python3
"""Prepare and verify the manual X-plore/SMB round trip described in README.md."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def prepare(local, share):
    sample = local / "Roundtrip"
    archive = share / "solid.7z"
    if sample.exists() or archive.exists():
        raise SystemExit("Use fresh test directories to avoid overwriting existing files")
    sample.mkdir()
    (sample / "Empty").mkdir()
    (sample / "empty.txt").touch()
    (sample / "hello.txt").write_bytes(b"7z file read over SMB.\r\n")
    (sample / "upload.bin").write_bytes(bytes(range(256)) * 1000 + b"short tail")
    (sample / "中文目录").mkdir()
    (sample / "中文目录/说明.txt").write_text("X-plore 7z\n", encoding="utf-8")
    subprocess.run(["7zz", "a", "-t7z", "-m0=lzma2", "-ms=on", str(archive), sample.name],
                   cwd=local, check=True)


def compare(expected, actual):
    def contents(tree):
        return {p.relative_to(tree): None if p.is_dir() else p.read_bytes()
                for p in tree.rglob("*")}

    reference = contents(expected)
    result = contents(actual)
    if not reference or result != reference:
        raise SystemExit(f"Content mismatch between {expected} and {actual}")
    print(f"All {len(result)} entries match in {actual}")


def verify(local, share, extracted):
    source = local / "Roundtrip"
    archive = share / "Roundtrip.7z"
    if (source / "upload.bin").read_bytes() != (share / "upload.bin").read_bytes():
        raise SystemExit("SMB upload mismatch")
    compare(source, extracted / "Roundtrip")
    subprocess.run(["7zz", "t", str(archive)], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["7zz", "x", str(archive), "-o" + tmp], check=True)
        compare(source, Path(tmp) / "Roundtrip")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("prepare", "verify"))
    parser.add_argument("local", type=Path, help="guest source drive root")
    parser.add_argument("share", type=Path, help="host directory exported via SMB")
    parser.add_argument("extracted", type=Path, nargs="?", help="guest extraction drive root")
    args = parser.parse_args()
    if not shutil.which("7zz"):
        parser.error("7zz is required on the host")
    if args.action == "prepare":
        prepare(args.local.resolve(), args.share.resolve())
    elif args.extracted:
        verify(args.local, args.share, args.extracted)
    else:
        parser.error("verify needs the guest extraction drive root")
