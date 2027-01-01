"""List and extract Bethesda BSA archives (versions 103, 104 and 105).

Version 105 (Skyrim Special Edition) compresses members with LZ4 frames; 103/104 (Oblivion, Fallout 3/NV,
Skyrim LE) with zlib. The LZ4 decoder is pure Python, so no extra package is needed (the `lz4` module is used
when it is installed, for speed). Texture members are DDS: extract them, then convert with an image tool before
import (the character importer samples PNG/JPG glTF textures).

    python tools/bsa_archive.py list  <archive.bsa> [--filter textures/actors/dragon]
    python tools/bsa_archive.py extract <archive.bsa> <out_dir> [--filter ...] [member ...]

As a module:  BsaArchive(path).members(), .read(member), .extract(member, out_root)

(feedback 2026-12-31 skytest: bethesda-structs 0.1.4 fails on SE archives with
"LZ4F_getFrameInfo failed with code: ERROR_frameType_unknown".)
"""
from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

ARCHIVE_DIR_NAMES = 0x1
ARCHIVE_FILE_NAMES = 0x2
ARCHIVE_COMPRESSED = 0x4
ARCHIVE_EMBED_NAMES = 0x100
SIZE_COMPRESSION_TOGGLE = 0x40000000


# --- LZ4 -----------------------------------------------------------------------------------------------------------

def _lz4_block(src: bytes, out: bytearray) -> None:
    """Decode one LZ4 block, appending to `out` (which holds earlier blocks: linked blocks reference them)."""
    i, n = 0, len(src)
    while i < n:
        token = src[i]
        i += 1
        lit = token >> 4
        if lit == 15:
            while True:
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= n:
            break  # the last sequence has literals only
        offset = src[i] | (src[i + 1] << 8)
        i += 2
        if offset == 0:
            raise ValueError("LZ4: zero match offset")
        mlen = token & 0xF
        if mlen == 15:
            while True:
                b = src[i]
                i += 1
                mlen += b
                if b != 255:
                    break
        mlen += 4
        start = len(out) - offset
        if start < 0:
            raise ValueError("LZ4: match offset before the start of the data")
        if offset >= mlen:
            out += out[start:start + mlen]
        else:  # overlapping copy repeats the last `offset` bytes
            for k in range(mlen):
                out.append(out[start + k])


def lz4_frame_decompress(data: bytes) -> bytes:
    try:
        import lz4.frame  # type: ignore
        return lz4.frame.decompress(data)
    except ImportError:
        pass
    if len(data) < 7 or struct.unpack_from("<I", data, 0)[0] != 0x184D2204:
        raise ValueError("not an LZ4 frame (bad magic)")
    flg = data[4]
    if (flg >> 6) != 1:
        raise ValueError("LZ4 frame: unsupported version")
    block_checksum = bool(flg & 0x10)
    content_size = bool(flg & 0x08)
    content_checksum = bool(flg & 0x04)
    dict_id = bool(flg & 0x01)
    i = 6 + (8 if content_size else 0) + (4 if dict_id else 0) + 1  # + header checksum byte
    out = bytearray()
    while True:
        (size,) = struct.unpack_from("<I", data, i)
        i += 4
        if size == 0:
            break
        raw = bool(size & 0x80000000)
        size &= 0x7FFFFFFF
        block = data[i:i + size]
        i += size
        if raw:
            out += block
        else:
            _lz4_block(block, out)
        if block_checksum:
            i += 4
    if content_checksum:
        i += 4
    return bytes(out)


# --- BSA -------------------------------------------------------------------------------------------------------------

def _bzstring(buf: bytes, i: int) -> tuple[str, int]:
    n = buf[i]
    s = buf[i + 1:i + 1 + n].split(b"\0", 1)[0].decode("cp1252")
    return s, i + 1 + n


class BsaArchive:
    def __init__(self, path):
        self.path = Path(path)
        data = self.path.read_bytes()
        if data[:4] != b"BSA\0":
            raise ValueError(f"{self.path}: not a BSA archive")
        (self.version, offset, self.flags, folder_count, file_count,
         _folder_names_len, file_names_len, _file_flags) = struct.unpack_from("<IIIIIIIH", data, 4)
        if self.version not in (103, 104, 105):
            raise ValueError(f"{self.path}: unsupported BSA version {self.version} (103, 104, 105 are)")
        self._data = data
        folders = []
        i = offset
        for _ in range(folder_count):
            if self.version == 105:
                _h, count, _pad, _off = struct.unpack_from("<QIIQ", data, i)
                i += 24
            else:
                _h, count, _off = struct.unpack_from("<QII", data, i)
                i += 16
            folders.append(count)
        records = []  # (folder, size, offset)
        for count in folders:
            folder = ""
            if self.flags & ARCHIVE_DIR_NAMES:
                folder, i = _bzstring(data, i)
            for _ in range(count):
                _h, size, off = struct.unpack_from("<QII", data, i)
                i += 16
                records.append((folder, size, off))
        names = []
        if self.flags & ARCHIVE_FILE_NAMES:
            block = data[i:i + file_names_len]
            names = [s.decode("cp1252") for s in block.split(b"\0")[:file_count]]
        self._entries = {}
        for k, (folder, size, off) in enumerate(records):
            name = names[k] if k < len(names) else f"file_{k:05d}"
            path = (folder.replace("\\", "/") + "/" + name).lstrip("/").lower()
            self._entries[path] = (size, off)

    def members(self) -> list[str]:
        return sorted(self._entries)

    def read(self, member: str) -> bytes:
        key = member.replace("\\", "/").lstrip("/").lower()
        if key not in self._entries:
            raise KeyError(f"archive member not found: {member}")
        size, off = self._entries[key]
        compressed = bool(self.flags & ARCHIVE_COMPRESSED) != bool(size & SIZE_COMPRESSION_TOGGLE)
        size &= ~SIZE_COMPRESSION_TOGGLE & 0xFFFFFFFF
        d = self._data
        i = off
        if self.version >= 104 and self.flags & ARCHIVE_EMBED_NAMES:
            n = d[i]
            i += 1 + n
            size -= 1 + n
        if not compressed:
            return d[i:i + size]
        (original,) = struct.unpack_from("<I", d, i)
        payload = d[i + 4:i + size]
        out = lz4_frame_decompress(payload) if self.version == 105 else zlib.decompress(payload)
        if len(out) != original:
            raise ValueError(f"{member}: decompressed {len(out)} bytes, the archive says {original}")
        return out

    def extract(self, member: str, out_root) -> Path:
        key = member.replace("\\", "/").lstrip("/").lower()
        dest = Path(out_root) / Path(*key.split("/"))
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(self.read(key))
        return dest


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    ls = sub.add_parser("list")
    ls.add_argument("archive")
    ls.add_argument("--filter", default="")
    ex = sub.add_parser("extract")
    ex.add_argument("archive")
    ex.add_argument("out_dir")
    ex.add_argument("members", nargs="*")
    ex.add_argument("--filter", default="")
    a = ap.parse_args(argv)
    arc = BsaArchive(a.archive)
    want = a.filter.replace("\\", "/").lower()
    if a.cmd == "list":
        for m in arc.members():
            if want in m:
                print(m)
        return 0
    members = [m.replace("\\", "/").lower() for m in a.members] or [m for m in arc.members() if want in m]
    for m in members:
        print(arc.extract(m, a.out_dir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
