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
- **Allowlisted commands & agent permissions:** `/cmd` accepts only `PING`, `BAT`, `STATUS`, configured `ops` keys, `ASK:<1..44 printable ASCII chars>`, `APPROVE:<1..9999>`, and `DENY:<1..9999>`. However, enabling `webhook`, `cli`, or a tool-enabled `openai_chat` backend **delegates real execution** to the agent you configure — connect a **restricted** agent profile and require wrist approvals for sensitive actions.
- **Least-privilege tokens:** the primary Bearer token (`chmod 600`) can call all endpoints. An optional `agent.callback_token_env` (`>= 24` chars) is scoped strictly to `/alerts`, `/jobs/*`, and `/approvals/*` and is **rejected (`401`)** on `/cmd` and `/alerts/test`.
- **SSRF & callback safety:** caller-supplied callback URLs in HTTP request bodies are ignored. Outbound webhook, decision, and LLM URLs come strictly from `config/config.json`, reject embedded URL credentials, block unspecified/multicast/link-local metadata targets (`169.254.0.0/16`, `fe80::/10`, `0.0.0.0/8`) both literally and after DNS resolution, **disable HTTP redirects (`301/302/307/308`)**, and require `decision_url` to share the same `(scheme, host, port)` origin as `webhook.url`. (Keep outbound URLs admin-controlled; socket-level IP pinning against microsecond DNS rebinding is out of scope for stdlib `urllib`.)
- **CLI runner safety:** `cli` uses `subprocess.run(argv, shell=False)` with bounded timeout and stdout reads. `prompt_mode: "stdin"` is the default; in `"arg"` mode, prompts starting with `'-'` are rejected unless `'--'` precedes `"{prompt}"`.
- **Network binding & DoS bounds:** refuses wildcard binds (`0.0.0.0` / `::`), enforces CIDR allowlist, uses a bounded `ThreadPoolExecutor` (`1..4` workers), `max_pending_jobs` cap, per-job `job_ttl_sec` deadline (default `300 s`, expiring abandoned `202` jobs), non-evicting active/pending queues, rate limits, and capped request bodies (`256 B` on `/cmd`, `4096 B` on agent endpoints) and upstream responses.
- **Secrets & state:** never commit `config/config.json`, `token`, `state.json`, `.env`, `*.keystore`, or `*.apk.idsig`.

## Legal & Assets
- No Samsung firmware, proprietary fonts, or copyrighted third-party game art are distributed here.
- The watch emblem and icon are procedurally generated geometric artwork (`watch-app/make_assets.py`). If you supply `--src your_image.png`, do not redistribute derived binaries containing assets you do not have rights to share.
