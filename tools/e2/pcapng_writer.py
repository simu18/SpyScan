#!/usr/bin/env python3
"""Minimal pcapng writer for SpyScan EAPOL / IEEE 802.11 records."""
import struct
import sys


def _pad4(b: bytes) -> bytes:
    rem = len(b) % 4
    return b + (b"\x00" * (4 - rem) if rem else b"")


def _block(btype: int, body: bytes) -> bytes:
    total = 12 + len(body)
    return struct.pack("<II", btype, total) + body + struct.pack("<I", total)


def write_pcapng(path: str, packets: list[bytes], linktype: int = 105) -> None:
    shb = _block(0x0A0D0D0A, struct.pack("<IHHq", 0x1A2B3C4D, 1, 0, -1))
    idb = _block(0x00000001, struct.pack("<HHI", linktype, 0, 65535))
    epbs = []
    for i, pkt in enumerate(packets):
        padded = _pad4(pkt)
        ts = i * 1000
        body = struct.pack("<IIIII", 0, ts >> 32, ts & 0xFFFFFFFF, len(pkt), len(pkt)) + padded
        epbs.append(_block(0x00000006, body))
    with open(path, "wb") as f:
        f.write(shb + idb + b"".join(epbs))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("usage: pcapng_writer.py <out.pcapng>")
        sys.exit(2)
    write_pcapng(sys.argv[1], [b"\x80\x00\x00\x00" + b"\xff" * 20])
    print("wrote", sys.argv[1])
