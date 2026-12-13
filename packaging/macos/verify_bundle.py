#!/usr/bin/env python3
"""Verify a SnapRack.app bundle has no unresolvable dylib references.

Scans every mach-o file in the bundle, parses LC_LOAD_DYLIB commands and
checks that each @rpath/@executable_path/@loader_path reference resolves
inside the bundle (system paths /usr/lib and /System are ignored).

Exit code 0 = clean, 1 = broken references found.

Designed to run on macOS CI runners with only the python3 stdlib, so a
packaging mistake like pruning a framework that QtGui links can never
ship again.
"""

import os
import struct
import sys

MH_MAGIC_64 = b"\xcf\xfa\xed\xfe"
LC_LOAD_DYLIB = {0xC, 0xD, 0x18, 0x1F, 0x80000018}


def load_dylibs(path):
    deps = []
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != MH_MAGIC_64:
        return deps
    (ncmds,) = struct.unpack("<I", data[16:20])
    off = 32
    for _ in range(ncmds):
        cmd, size = struct.unpack("<II", data[off : off + 8])
        if cmd in LC_LOAD_DYLIB:
            name = data[off + 24 : off + size].split(b"\0")[0].decode(
                "utf8", "replace"
            )
            deps.append(name)
        off += size
    return deps


def main():
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <App.app>")
        return 2
    contents = os.path.join(sys.argv[1], "Contents")
    if not os.path.isdir(contents):
        print(f"not an app bundle: {sys.argv[1]}")
        return 2

    # collect all mach-o files (symlinks included — they resolve to files)
    machos = []
    for root, _dirs, files in os.walk(contents):
        for fn in files:
            p = os.path.join(root, fn)
            try:
                with open(p, "rb") as f:
                    if f.read(4) == MH_MAGIC_64:
                        machos.append(p)
            except OSError:
                continue

    def exists_in_bundle(ref, referrer):
        for prefix, repl in (
            ("@executable_path/../Frameworks/", ""),
            ("@executable_path/", "MacOS/../"),
            ("@loader_path/../Frameworks/", ""),
            ("@loader_path/", ""),
            ("@rpath/", ""),
        ):
            if ref.startswith(prefix):
                rel = ref[len(prefix) :]
                # direct: Frameworks/<rel>
                c1 = os.path.join(contents, "Frameworks", rel)
                # framework-style: <name>.framework/Versions/A/<bin>
                if "/" in rel:
                    parts = rel.split("/")
                    c2 = os.path.join(
                        contents,
                        "Frameworks",
                        parts[0],
                        "Versions",
                        "A",
                        parts[-1],
                    )
                else:
                    c2 = os.path.join(contents, "Frameworks", rel)
                # relative to the referrer itself (plugins reference
                # ../Frameworks style chains)
                c3 = os.path.normpath(os.path.join(os.path.dirname(referrer), rel))
                c4 = os.path.join(contents, "Frameworks", os.path.basename(ref))
                return any(
                    os.path.exists(c) for c in (c1, c2, c3, c4)
                )
        return True  # system path — not our problem

    missing = []
    for p in machos:
        for dep in load_dylibs(p):
            if dep.startswith(("/usr/lib", "/System")):
                continue
            if not exists_in_bundle(dep, p):
                missing.append((os.path.relpath(p, contents), dep))

    print(f"verify_bundle: checked {len(machos)} mach-o files")
    if missing:
        print(f"verify_bundle: {len(missing)} UNRESOLVABLE references:")
        for ref_file, dep in missing:
            print(f"  {ref_file} -> {dep}")
        return 1
    print("verify_bundle: all references resolve inside the bundle")
    return 0


if __name__ == "__main__":
    sys.exit(main())
