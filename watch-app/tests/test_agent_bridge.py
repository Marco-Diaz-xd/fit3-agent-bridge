#!/usr/bin/env python3
"""Integration checks for agent.f3x + SM-R390 4-byte SAP framing."""
import base64
import os
import random
import struct
import sys
import zlib

TOOLKIT = os.environ.get("FIT3_TOOLKIT_DIR", "")
if TOOLKIT:
    sys.path.insert(0, os.path.join(TOOLKIT, "src", "f3x"))
import f3x  # noqa: E402

FA_SEQ_ID = 0xFFFFFFFA


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc >> 1) ^ 0xA001) if (crc & 1) else (crc >> 1)
    return crc


def encode_fa_frame(kind: str, seq: int, tot: int, off: int, chunk: bytes) -> bytes:
    b64 = base64.urlsafe_b64encode(chunk).rstrip(b"=")
    hdr = f"FA1|{kind}|{seq & 0xFFFF}|{tot}|{off}|{len(chunk)}|".encode("ascii")
    crc = crc16_arc(hdr + b64)
    out = hdr + f"{crc:04x}|".encode("ascii") + b64 + b";"
    assert len(out) <= 96 and b"\x00" not in out
    return out


def _sap_hdr4(body_len: int) -> bytes:
    lb = struct.pack(">H", body_len)
    return lb + struct.pack(">H", crc16_arc(lb))


def pack_sap_svc25(msg: bytes, stream_num: int = 0) -> bytes:
    body = bytes([0x00, stream_num & 0xFF, 0x19, 0x19]) + msg
    crc = crc16_arc(body)
    return _sap_hdr4(len(body)) + body + bytes([crc >> 8, crc & 0xFF])


def pack_sap_svc7_reply(msg: bytes, seq_id: int = FA_SEQ_ID, stream_num: int = 0) -> bytes:
    inner = bytes([0x8A, 0x02, 0x01]) + struct.pack("<I", seq_id) + bytes([0x0A, len(msg)]) + msg
    body = bytes([0x00, stream_num & 0xFF, 0x07, 0x07]) + inner
    crc = crc16_arc(body)
    return _sap_hdr4(len(body)) + body + bytes([crc >> 8, crc & 0xFF])


class SapResyncDecoder:
    def __init__(self):
        self.buf = bytearray()

    def feed(self, chunk: bytes):
        self.buf.extend(chunk)
        found = []
        while len(self.buf) >= 4:
            hdr_len = 0
            L = 0
            cand_len = (self.buf[0] << 8) | self.buf[1]
            cand_hcrc = (self.buf[2] << 8) | self.buf[3]
            if 4 <= cand_len <= 1024 and crc16_arc(bytes(self.buf[:2])) == cand_hcrc:
                hdr_len, L = 4, cand_len
            else:
                l0, l1 = self.buf[0], self.buf[1]
                if l0 == l1 and l0 >= 4:
                    if len(self.buf) < 6:
                        break
                    if (self.buf[2] & 0xC6) == 0 and self.buf[4] == self.buf[5] and self.buf[4] <= 64:
                        hdr_len, L = 2, l0
            if hdr_len == 0:
                del self.buf[0]
                continue
            total = hdr_len + L + 2
            if len(self.buf) < total:
                break
            body = bytes(self.buf[hdr_len : hdr_len + L])
            got_crc = (self.buf[hdr_len + L] << 8) | self.buf[hdr_len + L + 1]
            if crc16_arc(body) != got_crc:
                del self.buf[0]
                continue
            del self.buf[:total]
            if (body[0] & 0xC6) == 0 and body[2] == 7 and body[3] == 7 and len(body) >= 13 and body[4:7] == b"\x8a\x02\x01":
                seq_id = struct.unpack_from("<I", body, 7)[0]
                if body[11] == 0x0A:
                    mlen = body[12]
                    if 13 + mlen <= len(body):
                        found.append((seq_id, body[13 : 13 + mlen]))
        return found


def main():
    assert crc16_arc(b"\x00\x27") == 0x1A40
    m = encode_fa_frame("r", 65535, 6, 0, b"BAT OK")
    sap25 = pack_sap_svc25(m)
    assert len(sap25) == 10 + len(m) and sap25[4:8] == b"\x00\x00\x19\x19"

    f1 = pack_sap_svc7_reply(encode_fa_frame("q", 1, 6, 0, b"STATUS"))
    f2 = pack_sap_svc7_reply(encode_fa_frame("b", 1, 0, 0, b""))
    bad = bytearray(f1)
    bad[-1] ^= 0xFF
    stream = b"\xff\x00garbage" + bytes(bad) + f1 + b"\x05\x05\x99" + f2
    dec = SapResyncDecoder()
    got, rng, pos = [], random.Random(1234), 0
    while pos < len(stream):
        step = rng.randint(1, 7)
        got.extend(dec.feed(stream[pos : pos + step]))
        pos += step
    assert len(got) == 2 and got[0][0] == FA_SEQ_ID and got[1][1].startswith(b"FA1|b|1|")

    f3x_path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "agent.f3x")
    data = open(f3x_path, "rb").read()
    parsed = f3x.parse(data)
    assert parsed["name"] == "Agent"
    img = parsed["image"]
    assert len(img) % 4 == 0 and len(img) <= f3x.MAX_IMAGE
    ic = parsed["icon"]
    assert len(ic) == f3x.ICON_SIZE
    opaque_entries = sum(1 for i in range(16) if ic[4 * i + 3] > 0)
    assert opaque_entries >= 4 and any(b != 0 for b in ic[64:])
    assert b"FA1|" not in img and b"FA1" not in img, "literal FA1 leaked into image"
    print(
        f"ALL AGENT F3X CHECKS PASSED: total={len(data)}B image={len(img)}B/{f3x.MAX_IMAGE}B "
        f"relocs={len(parsed['relocs'])} icon_pal={opaque_entries}/16 "
        f"fw_id={zlib.crc32(b'R390XXU0AZA3') & 0xffffffff:#010x}"
    )


if __name__ == "__main__":
    main()
