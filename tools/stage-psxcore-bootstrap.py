#!/usr/bin/env python3
"""Stage the PSXCore ELF without changing the linker output used for debugging."""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


def check_image(original, release):
    # Both ELF32 files have passed LUNA's bounds and layout checks. Only the
    # section table fields in the ELF header may change during stripping.
    if original[:32] != release[:32] or original[36:46] != release[36:46]:
        raise SystemExit("PSXCore strip changed the ELF header or entry point")
    phoff, = struct.unpack_from("<I", original, 28)
    count, = struct.unpack_from("<H", original, 44)
    ph = struct.Struct("<8I")
    for index in range(count):
        pos = phoff + index * ph.size
        header = ph.unpack_from(original, pos)
        if header != ph.unpack_from(release, pos):
            raise SystemExit(f"PSXCore strip changed program header {index}")
        # Include the MIPS ABI metadata as well as both loadable segments.
        kind, offset, _, _, size, _, _, _ = header
        if kind and original[offset:offset + size] != release[offset:offset + size]:
            raise SystemExit(f"PSXCore strip changed segment {index}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("symbols", choices=("retained", "stripped"))
    parser.add_argument("return_path")
    args = parser.parse_args()
    output = args.build_dir / "psxcore-runtime-bootstrap.elf"
    validator = args.build_dir.resolve() / "validate-psxcore-bootstrap"
    if output.resolve() == args.source.resolve():
        raise SystemExit("PSXCore staging would overwrite the original ELF")
    subprocess.run([validator, args.source], check=True)
    with tempfile.TemporaryDirectory(dir=args.build_dir) as temp:
        candidate = Path(temp) / output.name
        if args.symbols == "stripped":
            strip = Path(os.environ["PS2DEV"]) / "ee/bin/mips64r5900el-ps2-elf-strip"
            subprocess.run([strip, "--strip-all", "--remove-section=.pdr",
                            "-o", candidate, args.source], check=True)
        else:
            shutil.copy(args.source, candidate)
        subprocess.run([validator, candidate], check=True)
        original, staged = args.source.read_bytes(), candidate.read_bytes()
        check_image(original, staged)
        # Match the NUL-terminated feature checks in nhddl/src/psxcore_launch.c.
        for token in ("cue-layout-unverified", "--code-validation", "--disc-set",
                      "--hdtv-fix", "--physical-card0-write", "--mmce-card0-write",
                      args.return_path):
            if token.encode() + b"\0" not in staged:
                raise SystemExit(f"PSXCore bootstrap missing {token}")
        candidate.replace(output)
        print(f"PSXCore bootstrap ({args.symbols}): {len(original)} -> {len(staged)} bytes")


if __name__ == "__main__":
    main()
