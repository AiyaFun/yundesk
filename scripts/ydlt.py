#!/usr/bin/env python3
"""YDLT1 binary delta generator and applier for YunDesk incremental OTA updates.

Format:
  - 8 bytes magic: b"YDLT1\x00\x00\x00"
  - 8 bytes uint64_le: target_size
  - remaining bytes: zlib-compressed stream of operations:
      0x01 + uint32_le(old_offset) + uint32_le(length): copy from old file
      0x02 + uint32_le(length) + <length bytes>: insert literal bytes
"""

import hashlib
import os
import struct
import sys
import zlib

MAGIC = b"YDLT1\x00\x00\x00"
OP_COPY = 1
OP_INSERT = 2
BLOCK_SIZE = 64


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def make_delta(old_bytes: bytes, new_bytes: bytes) -> bytes:
    old_len = len(old_bytes)
    new_len = len(new_bytes)
    # Build block index over old_bytes (step = BLOCK_SIZE, keep first occurrence).
    index = {}
    limit = old_len - BLOCK_SIZE
    for pos in range(0, limit + 1, BLOCK_SIZE):
        key = old_bytes[pos : pos + BLOCK_SIZE]
        if key not in index:
            index[key] = pos

    ops = bytearray()
    literal = bytearray()

    def flush_literal():
        if literal:
            ops.append(OP_INSERT)
            ops.extend(struct.pack("<I", len(literal)))
            ops.extend(literal)
            literal.clear()

    i = 0
    while i < new_len:
        if i + BLOCK_SIZE <= new_len:
            key = new_bytes[i : i + BLOCK_SIZE]
            old_pos = index.get(key)
            if old_pos is not None:
                # Extend match forward as far as possible.
                match_len = BLOCK_SIZE
                max_len = min(new_len - i, old_len - old_pos)
                # Fast chunked comparison.
                while match_len + 4096 <= max_len and (
                    new_bytes[i + match_len : i + match_len + 4096]
                    == old_bytes[old_pos + match_len : old_pos + match_len + 4096]
                ):
                    match_len += 4096
                while match_len < max_len and new_bytes[i + match_len] == old_bytes[old_pos + match_len]:
                    match_len += 1
                flush_literal()
                ops.append(OP_COPY)
                ops.extend(struct.pack("<II", old_pos, match_len))
                i += match_len
                continue
        literal.append(new_bytes[i])
        i += 1
    flush_literal()

    compressed = zlib.compress(bytes(ops), level=6)
    return MAGIC + struct.pack("<Q", new_len) + compressed


def apply_delta(old_bytes: bytes, patch_bytes: bytes) -> bytes:
    if len(patch_bytes) < 16 or patch_bytes[:8] != MAGIC:
        raise ValueError("Invalid YDLT1 patch header")
    (target_size,) = struct.unpack("<Q", patch_bytes[8:16])
    ops = zlib.decompress(patch_bytes[16:])
    out = bytearray()
    pos = 0
    ops_len = len(ops)
    while pos < ops_len:
        op = ops[pos]
        pos += 1
        if op == OP_COPY:
            old_off, length = struct.unpack_from("<II", ops, pos)
            pos += 8
            if old_off + length > len(old_bytes):
                raise ValueError("Copy out of bounds")
            out.extend(old_bytes[old_off : old_off + length])
        elif op == OP_INSERT:
            (length,) = struct.unpack_from("<I", ops, pos)
            pos += 4
            if pos + length > ops_len:
                raise ValueError("Insert out of bounds")
            out.extend(ops[pos : pos + length])
            pos += length
        else:
            raise ValueError(f"Unknown delta op: {op}")
    if len(out) != target_size:
        raise ValueError(f"Size mismatch: expected {target_size}, got {len(out)}")
    return bytes(out)


def main() -> int:
    if len(sys.argv) != 5 or sys.argv[1] not in ("diff", "patch"):
        print("Usage: ydlt.py diff <old> <new> <patch> | patch <old> <patch> <out>", file=sys.stderr)
        return 2
    cmd, p1, p2, p3 = sys.argv[1:5]
    if cmd == "diff":
        with open(p1, "rb") as f:
            old_b = f.read()
        with open(p2, "rb") as f:
            new_b = f.read()
        patch_b = make_delta(old_b, new_b)
        # Self-verify before writing.
        rebuilt = apply_delta(old_b, patch_b)
        if rebuilt != new_b:
            raise RuntimeError("Delta self-verification failed")
        with open(p3, "wb") as f:
            f.write(patch_b)
        ratio = (len(patch_b) / max(1, len(new_b))) * 100.0
        print(f"Created delta {p3}: {len(patch_b)} bytes ({ratio:.1f}% of {len(new_b)} bytes)")
    else:
        with open(p1, "rb") as f:
            old_b = f.read()
        with open(p2, "rb") as f:
            patch_b = f.read()
        out_b = apply_delta(old_b, patch_b)
        with open(p3, "wb") as f:
            f.write(out_b)
        print(f"Patched {p3}: {len(out_b)} bytes, sha256={sha256_bytes(out_b)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
