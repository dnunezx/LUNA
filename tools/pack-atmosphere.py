"""Pack the original PSBBN-Nexus wallpaper textures for LUNA."""
import struct
import sys
import zlib
from pathlib import Path


def layer(path):
    data = path.read_bytes()
    # Only the linear 4-bit TIM2 layout used by the two original layers.
    pixels = 1024 * 512 // 2
    if (len(data) != 64 + pixels + 64 or data[:8] != b"TIM2\x04\x00\x01\x00" or
            struct.unpack_from("<IIIHH", data, 16) != (48 + pixels + 64, 64, pixels, 48, 16) or
            struct.unpack_from("<BBBHH", data, 33) != (1, 3, 4, 1024, 512)):
        raise ValueError(f"Unexpected TIM2 layout: {path}")
    return data[64:]  # GS pixel indices followed by the original 16-color CLUT


def cloud(path):
    data = path.read_bytes()
    if (len(data) != 256 * 256 * 4 or not data[0::4] == data[1::4] == data[2::4]
            or max(data[3::4]) > 128):
        raise ValueError(f"Expected a grayscale cloud with GS alpha: {path}")
    # Keep gray and alpha interleaved for backwards expansion in the GS buffer.
    ga = bytearray(256 * 256 * 2)
    ga[::2], ga[1::2] = data[::4], data[3::4]
    stride = 256 * 2
    return ga[:stride] + bytes((a - b) & 255 for a, b in zip(ga[stride:], ga))


def main(source, output):
    streams = [zlib.compress(data, 9) for data in (
        layer(source / "space_layer1.tm2"), layer(source / "space_layer3.tm2"),
        cloud(source / "cloud_pattern_0000.raw"))]
    output.write_bytes(struct.pack("<4sIII", b"ATM1", *map(len, streams)) + b"".join(streams))


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
