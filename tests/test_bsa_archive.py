"""tools/bsa_archive.py on hand-built archives: SE (v105, LZ4 frames) and v104 (zlib, embedded names)."""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import bsa_archive as B  # noqa: E402


def lz4_frame(block: bytes, raw: bool = False) -> bytes:
    size = len(block) | (0x80000000 if raw else 0)
    return struct.pack("<IBBB", 0x184D2204, 0x60, 0x40, 0) + struct.pack("<I", size) + block + struct.pack("<I", 0)


# "abc" + match(offset 3, length 9, overlapping) + "XYZ"
MATCH_BLOCK = bytes([0x35]) + b"abc" + bytes([3, 0]) + bytes([0x30]) + b"XYZ"
MATCH_TEXT = b"abcabcabcabcXYZ"
# a 20-byte literal run needs the length extension byte
LONG_BLOCK = bytes([0xF0, 5]) + bytes(range(65, 85))


def build(version, files, compressed=True, embed=False):
    """files: {folder: {name: payload_bytes}} -> archive bytes. Every member compressed when `compressed`."""
    flags = B.ARCHIVE_DIR_NAMES | B.ARCHIVE_FILE_NAMES | (B.ARCHIVE_COMPRESSED if compressed else 0) \
        | (B.ARCHIVE_EMBED_NAMES if embed else 0)
    folders = list(files.items())
    fcount = sum(len(v) for _, v in folders)
    names_block = b"".join(n.encode() + b"\0" for _, v in folders for n in v)
    folder_rec = 24 if version == 105 else 16
    header = 36
    dir_blocks_len = sum(1 + len(f) + 1 + 16 * len(v) for f, v in folders)
    data_start = header + folder_rec * len(folders) + dir_blocks_len + len(names_block)
    recs, blobs, off = [], b"", data_start
    for f, v in folders:
        for n, payload in v.items():
            body = payload
            if compressed:
                comp = lz4_frame(payload, raw=True) if version == 105 else zlib.compress(payload)
                if isinstance(payload, tuple):
                    pass
                body = struct.pack("<I", len(payload)) + comp
            if embed:
                full = (f + "\\" + n).encode()
                body = bytes([len(full)]) + full + body
            recs.append((f, n, len(body), off))
            blobs += body
            off += len(body)
    out = b"BSA\0" + struct.pack("<IIIIIIIH", version, header, flags, len(folders), fcount,
                                 sum(len(f) + 1 for f, _ in folders), len(names_block), 0) + b"\0\0"
    for f, v in folders:
        out += struct.pack("<QIIQ", 0, len(v), 0, 0) if version == 105 else struct.pack("<QII", 0, len(v), 0)
    k = 0
    for f, v in folders:
        out += bytes([len(f) + 1]) + f.encode() + b"\0"
        for _ in v:
            _f, _n, size, o = recs[k]
            out += struct.pack("<QII", 0, size, o)
            k += 1
    out += names_block
    assert len(out) == data_start
    return out + blobs


def test_lz4_block_with_overlapping_match_and_long_literals():
    assert B.lz4_frame_decompress(lz4_frame(MATCH_BLOCK)) == MATCH_TEXT
    assert B.lz4_frame_decompress(lz4_frame(LONG_BLOCK)) == bytes(range(65, 85))


def test_se_archive_reads_lz4_members(tmp_path):
    p = tmp_path / "se.bsa"
    p.write_bytes(build(105, {"textures\\actors\\dragon": {"dragon_d.dds": b"DDS " + bytes(300)},
                              "meshes": {"a.nif": b"NIFDATA"}}))
    arc = B.BsaArchive(p)
    assert arc.members() == ["meshes/a.nif", "textures/actors/dragon/dragon_d.dds"]
    assert arc.read("Textures\\Actors\\Dragon\\dragon_d.dds") == b"DDS " + bytes(300)
    dest = arc.extract("meshes/a.nif", tmp_path / "out")
    assert dest.read_bytes() == b"NIFDATA"


def test_v104_zlib_with_embedded_names(tmp_path):
    p = tmp_path / "le.bsa"
    p.write_bytes(build(104, {"meshes": {"b.nif": b"hello" * 50}}, embed=True))
    assert B.BsaArchive(p).read("meshes/b.nif") == b"hello" * 50


def test_uncompressed_archive(tmp_path):
    p = tmp_path / "raw.bsa"
    p.write_bytes(build(105, {"sound": {"x.wav": b"RIFF...."}}, compressed=False))
    assert B.BsaArchive(p).read("sound/x.wav") == b"RIFF...."
