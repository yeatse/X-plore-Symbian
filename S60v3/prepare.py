#!/usr/bin/env python3
"""Prepare the two pinned C libraries and X-plore's resource pack before building."""
from pathlib import Path
import re
import subprocess
import zipfile

here = Path(__file__).resolve().parent
root = here.parent
for repo, revision in [
    ("ip7z/7zip", "d3296e39e1f1f92c7b41c0c3848e65640428d42d"),
    ("sahlberg/libsmb2", "70bc3f7c18bfcc74776489b553f2d5012c96abae"),
]:
    dest = here / "deps" / repo.split("/")[1]
    if not dest.exists():
        subprocess.run(["git", "init", "-q", dest], check=True)
    git = ["git", "-C", dest]
    if subprocess.run(git + ["cat-file", "-e", revision], stderr=subprocess.DEVNULL).returncode:
        subprocess.run(git + ["fetch", "--depth=1", f"https://github.com/{repo}.git", revision], check=True)
    subprocess.run(git + ["checkout", "--quiet", "--detach", revision], check=True)

# GCCE predeclares Int64 and predates in-function diagnostic pragmas. estlib's stddef.h has no NULL.
types = here / "deps/7zip/C/7zTypes.h"
original = subprocess.check_output(["git", "-C", types.parent, "show", "HEAD:C/7zTypes.h"])
types.write_bytes(original.replace(b"typedef int64_t Int64;", b"")
                  .replace(b"\nEXTERN_C_BEGIN\n", b"\n#ifndef NULL\n#define NULL 0\n#endif\n\nEXTERN_C_BEGIN\n", 1)
                  .replace(b"#if defined (__clang__) || defined(__GNUC__)\n#define Z7_DIAGNOSTIC_IGNORE_BEGIN_CAST_QUAL",
                           b"#if 0\n#define Z7_DIAGNOSTIC_IGNORE_BEGIN_CAST_QUAL"))

# Keep the additional text IDs out of the other targets' resources.
(here / "out").mkdir(exist_ok=True)
with zipfile.ZipFile(root / "LcgApps/Explorer/Data.dta") as src, \
        zipfile.ZipFile(here / "out/Data.dta", "w", zipfile.ZIP_DEFLATED) as out:
    for item in src.infolist():
        if not item.filename.lower().startswith("lang/"):
            out.writestr(item, src.read(item))
    languages = root / "LcgApps/Lang/Explorer"
    english = (languages / "English.txt").read_text(encoding="utf-16").splitlines()
    for lang in sorted(languages.glob("*.txt")):
        data = lang.read_bytes()
        extra = here / "Lang" / lang.name
        if extra.exists():
            lines = data.decode("utf-16").splitlines()
            lines.extend(english[len(lines):])
            lines.extend(extra.read_text(encoding="utf-8").splitlines())
            lines = [re.sub("X-?[Pp]lore", "XP Files", line) for line in lines]
            data = b"\xff\xfe" + ("\r\n".join(lines) + "\r\n").encode("utf-16-le")
        out.writestr("Lang/" + lang.name, data)
