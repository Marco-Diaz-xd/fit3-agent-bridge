# Security & Safety Notes

Read this before installing anything on your watch or exposing the backend server.

## Watch Firmware Risks (`SM-R390`)
- **No sandbox on `.f3x`:** installed `.f3x` apps execute native ARM Cortex-M4 code with full access to firmware functions and NAND files. Only install binaries you built or audited yourself.
- **RFCOMM patching caveat:** `fit3-toolkit`'s convenience Bluetooth patches make RFCOMM channel 29 reachable **without pairing** by anyone in Bluetooth range who knows your watch MAC address. Close/revert the Bluetooth patches once you finish sideloading if you want maximum physical security (note: already installed `.f3x` apps keep working).
- **Do not touch forbidden firmware hooks:** this project never hooks window `0x408` (emergency SOS), never writes SAP services `11` (settings) or `30` (OTA), and never replies to SAP control frame `0x14`.
- **Single firmware target:** built strictly for `SM-R390` firmware **`R390XXU0AZA3`** (`fw_id = 0xdf60a3cc`). Do not bypass the firmware ID check.

## Android Bridge Risks
- The APK requests `BLUETOOTH_CONNECT`, `BLUETOOTH_SCAN` (`neverForLocation`), `INTERNET`, `FOREGROUND_SERVICE`, and `POST_NOTIFICATIONS`.
- `android:allowBackup="false"` is set so your Bearer token is not backed up automatically.
- By default, `res/xml/network_security_config.xml` **blocks cleartext HTTP** except for `127.0.0.1` and `localhost`. Use **HTTPS** (reverse proxy, Tailscale Funnel, or Cloudflare Tunnel) for remote access. If testing on a trusted home LAN over HTTP, add only that single LAN IP to `network_security_config.xml`.

## Server Risks
- **No arbitrary shell execution:** `agent_watch_server.py` accepts only allowlisted uppercase commands (`PING`, `BAT`, `STATUS`, configured `ops` keys) and `ASK:<1..44 printable ASCII chars>`.
- **Network binding:** refuses wildcard binds (`0.0.0.0` / `::`). Always combine explicit interface binding, `allowed_cidrs`, and a random Bearer token (`chmod 600`).
- **LLM prompt boundary:** `ASK:` wraps user input inside `<question>...</question>` and bounds both request rate and upstream HTTP response size (`max_upstream_bytes`). Do not connect the `ASK:` endpoint to an agent with unrestricted tool execution!
- **Secrets:** never commit `config/config.json`, `token`, `.env`, `*.keystore`, or `*.apk.idsig`.

## Legal & Assets
- No Samsung firmware, proprietary fonts, or copyrighted third-party game art are distributed here.
- The watch emblem and icon are procedurally generated geometric artwork (`watch-app/make_assets.py`). If you supply `--src your_image.png`, do not redistribute derived binaries containing assets you do not have rights to share.
