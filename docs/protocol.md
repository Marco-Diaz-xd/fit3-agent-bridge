# Wire Protocol (`FA1` + SM-R390 SAP Framing)

## 1. Inner Application Frame (`FA1`)

All payloads between the watch app and Android bridge use printable ASCII with zero embedded NUL bytes, capped at `96` bytes per wire frame:

```text
FA1|<kind>|<seq>|<tot>|<off>|<len>|<crc4>|<payload_b64url>;
```

| Field | Format | Range / Description |
|---|---|---|
| `kind` | 1 ASCII char | Watch → Phone: `'q'` (command/query), `'b'` (watch ACK). Phone → Watch: `'r'` (reply), `'p'` (push alert), `'a'` (phone ACK), `'k'` (keepalive). |
| `seq` | decimal `u16` | `0..65535`, wraparound-safe via RFC 1982 serial comparison (`1..32768`). |
| `tot` | decimal `u16` | Total logical message length `0..128` bytes. |
| `off` | decimal `u16` | Byte offset of this chunk `0..tot`. |
| `len` | decimal `u16` | Raw chunk byte length `0..48`. |
| `crc4` | 4 hex chars | CRC16-ARC (reflected poly `0xA001`, init `0`) over `FA1\|<kind>\|<seq>\|<tot>\|<off>\|<len>\|<payload_b64url>`. |
| `payload_b64url` | base64url | Unpadded URL-safe Base64 of raw chunk bytes (preserves `\n` for multi-line card formatting). |
| `;` | `0x3B` | Mandatory trailing sentinel so unrelated SAP CRC bytes in RAM are never swallowed into base64url. |

### Self-Match Prevention
The watch scans the BT message heap in RAM. To prevent the watch from finding its own code section, `"FA1|"` is constructed arithmetically at runtime (`fa_build_marker()`), and integration tests assert neither `b"FA1|"` nor `b"FA1"` appears verbatim in the compiled `.f3x` image.

### Per-Kind Reassembly & Anti-Replay
- Replies (`'r'`), push alerts (`'p'`), and keepalives (`'k'`) maintain **independent** sequence trackers and reassembly buffers so an interleaved reply never discards an in-progress multi-chunk alert.
- When no reassembly is active for a kind, continuation chunks (`off != 0`) are skipped without advancing `seq_rx_*` or sending an ACK, avoiding permanent desync on packet loss or reordering.

## 2. Outer Samsung Accessory Protocol (SAP) Header on `SM-R390`

Testing against real HCI Bluetooth snoop captures (`btsnooz_hci.log`) on `SM-R390` (`R390XXU0AZA3`) showed **852/852** real frames — including payloads `<= 255` bytes — use a **4-byte header**:

```text
[Lhi, Llo, hdrCrcHi, hdrCrcLo] + body + [bodyCrcHi, bodyCrcLo]
```

- `Lhi, Llo`: 16-bit big-endian length of `body`.
- `hdrCrcHi, hdrCrcLo`: CRC16-ARC big-endian over `[Lhi, Llo]` (verified vector: `0x0027` → `0x1A40`).
- `bodyCrcHi, bodyCrcLo`: CRC16-ARC big-endian over `body` only (excluding the 4-byte header).

### Channels Used
- **Watch → Phone (`svc=7`, notify char `797ae4e9-2e58-4fe8-b48d-b5c79599fb9b`):**
  `body = [0x00, stream, 0x07, 0x07, 0x8A, 0x02, 0x01, seq_id_u32_le(0xFFFFFFFA), 0x0A, mlen, fa_frame...]`
- **Phone → Watch (`svc=25`, write char `63e30bad-4206-4596-839f-e47cbf7a4b5d`):**
  `body = [0x00, stream, 0x19, 0x19, fa_frame...]` (written with `WRITE_TYPE_DEFAULT` when `PROPERTY_WRITE` is set).

`SapResyncDecoder` accepts the 4-byte header first and keeps a 2-byte `[L, L]` fallback for compatibility.

## 3. Approval & Async Job Payloads
- Watch → Phone (`FA1|q`): `ASK:<1..44 ASCII>`, `APPROVE:<1..9999>`, `DENY:<1..9999>`.
- Phone → Watch (`FA1|r`): `JOB#<id> QUEUED` (returned immediately for async jobs), `APV#<id> APPROVED|DENIED|EXPIRED|NOT FOUND`, or sync command replies.
- Phone → Watch (`FA1|p`): alerts (`kind: "alert"`), async agent replies (`kind: "job_reply"`), and wrist approval prompts (`kind: "approval"`, formatted strictly as `APV#<1..9999>:<summary <= 96 chars>` so the total stays `<= 105 B <= 128 B` and is never truncated mid-ID).
