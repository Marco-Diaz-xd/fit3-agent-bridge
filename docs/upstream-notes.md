# Upstream Notes for `yksen/fit3-toolkit`

Findings observed on real **Samsung Galaxy Fit3 (`SM-R390`, `R390XXU0AZA3`)** hardware paired with `Fit3-App v0.7.0b12` and a parallel Android BLE GATT bridge:

## 1. Real SAP Frame Header Is 4 Bytes Even for Payloads `<= 255 B`
- Current `docs/ble.md` describes `L L` (body length repeated twice) for bodies `<= 255` bytes.
- On a captured `btsnooz_hci.log` from a live SM-R390 session, **852 / 852** real frames (`0` using `L L`) used a 4-byte header:
  `[Lhi, Llo, hdrCrcHi, hdrCrcLo]` where `hdrCrc` is **CRC16-ARC big-endian** over `[Lhi, Llo]`.
- Observed vector (short PING frame): body length `0x0027` (39 B) → header CRC `0x1A40`.
- Updating `packSapSvc25` / resync decoders to emit 4-byte headers (with 2-byte fallback for decoding) resolved immediate silent drops on `svc=25`.

## 2. Parallel BLE Bridge + `Fit3-App` MTU `517` Boot Order
- When a second Android GATT client connects first (or keeps the ACL handle open) while `Fit3-App` reconnects and calls `requestMtu(517)`, the Fit3 returns **ATT Error `0x04`** on the second Exchange MTU.
- `Fit3-App` treats non-success `onMtuChanged` as fatal and enters a 60 s reconnect loop, stopping all native notification forwarding.
- Starting `Fit3-App` **first** (so it negotiates MTU `517`) and then connecting the parallel bridge without calling `requestMtu()` keeps both apps healthy simultaneously.

## 3. Handling `rc=201` (`ERROR_GATT_WRITE_REQUEST_BUSY`) on Android 13+
- When two apps share the BLE link and write concurrently, `BluetoothGatt.writeCharacteristic()` returns `201` (`ERROR_GATT_WRITE_REQUEST_BUSY`).
- Requeueing the frame to the front of the write deque with a short backoff (`250 ms`, up to 6 retries) prevents silent loss of `svc=25` replies and alerts.

## 4. Larger `.f3x` Image Verified on Real Hardware
- `docs/f3x.md` notes images above ~6 KB had not yet been exercised on a real watch.
- A `16,872 B` image (`19,204 B` total `.f3x`, 145 relocations, 1,612 B `app_malloc` state, embedded `40x40` + `72x72` `INDEXED_4BIT` sprites) loaded and ran reliably on a real SM-R390 (`R390XXU0AZA3`).
