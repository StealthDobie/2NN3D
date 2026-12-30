"""Roundtrip actual game assets and reject malformed input before upload."""
from pathlib import Path
import struct
from subprocess import run
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]


def verify(reader, folder):
    # Uncompressed 32-bit TGA. Four colours have distinct alpha and row positions.
    image = folder / "pattern.tga"
    header = struct.pack("<BBB9xHHBB", 0, 0, 2, 32, 32, 32, 40)
    pixels = bytes(c for y in range(32) for x in range(32)
                   for c in (x % 2 * 255, y % 2 * 255, 32, (x % 2 + y % 2 * 2) * 85))
    image.write_bytes(header + pixels)
    mesh = ROOT / "examples" / "spaceship" / "assets" / "meshes" / "hull.obj"
    for kind, source in (("mesh", mesh), ("texture", image)):
        raw = folder / (kind + ".raw")
        run([reader, kind, source, raw], check=True)
        data = raw.read_bytes()
        first, second = struct.unpack_from("<II", data)
        if kind == "mesh":
            assert first > 0 and second == 30
            assert len(data) == 8 + first * 48 + second * 4
            assert max(struct.unpack_from("<30I", data, 8 + first * 48)) < first
        else:
            assert (first, second) == (32, 32)
            assert data[8:12] == bytes([32, 255, 0, 170])
        assert run([reader, kind, source, raw]).returncode != 0
        assert raw.read_bytes() == data


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        verify(sys.argv[1], Path(tmp))
