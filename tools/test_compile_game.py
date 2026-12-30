"""Roundtrip actual game assets and reject malformed input before upload."""
from pathlib import Path
import struct
from subprocess import run
import sys
from tempfile import TemporaryDirectory

from compile_asset import compile_asset, encode

ROOT = Path(__file__).resolve().parents[1]


def verify(reader, test, folder):
    # Uncompressed 32-bit TGA. Four colours have distinct alpha and row positions.
    image = folder / "pattern.tga"
    header = struct.pack("<BBB9xHHBB", 0, 0, 2, 32, 32, 32, 40)
    pixels = bytes(c for y in range(32) for x in range(32)
                   for c in (x % 2 * 255, y % 2 * 255, 32, (x % 2 + y % 2 * 2) * 85))
    image.write_bytes(header + pixels)
    mesh = ROOT / "examples" / "spaceship" / "assets" / "meshes" / "hull.obj"
    output = folder / "compiled"
    for kind, source in (("mesh", mesh), ("texture", image)):
        data = compile_asset(reader, kind, source)
        assert data == compile_asset(reader, kind, source)
        output.write_bytes(data)
        run([test, kind, source, output], check=True)
        raw = folder / (kind + ".raw")
        run([reader, kind, source, raw], check=True)
        assert len(data) < raw.stat().st_size
        print(kind, raw.stat().st_size - 8, "raw bytes to", len(data), "bytes")
        invalid = [data[:15], data[:-1], data + b"x", data[:-1] + bytes([data[-1] ^ 1]),
                   data[:8] + b"\xff" * 4 + data[12:]]
        if kind == "mesh":
            # Valid checksums over a bad index and a non-finite position.
            invalid += [encode(kind, raw.read_bytes()[:-4] + b"\xff" * 4),
                        encode(kind, raw.read_bytes()[:8] + b"\xff" * 4 + raw.read_bytes()[12:])]
        for sample in invalid:
            output.write_bytes(sample)
            run([test, "reject", output], check=True)


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        verify(sys.argv[1], sys.argv[2], Path(tmp))
