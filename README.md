# fit3-agent-bridge

Two-way universal AI agent bridge for the **Samsung Galaxy Fit3 (`SM-R390`, firmware `R390XXU0AZA3`)**, built on top of [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit).

Unlike standalone mock-AI watch apps or single-turn chat demos, **fit3-agent-bridge v2** connects your wrist to **any AI agent** (via webhook callbacks, local CLI runner, or an OpenAI-compatible LLM endpoint) with **async job execution**, **proactive push alerts**, and **human-in-the-loop wrist approvals (`YES`/`NO`)**.

> **Spanish guide:** see [README.es.md](README.es.md).  
> **Step-by-step setup:** see [docs/setup.md](docs/setup.md).

## How the Pieces Work Together

The Galaxy Fit3 has **no Wi-Fi and no IP stack**, only Bluetooth Low Energy (BLE GATT) and RFCOMM:

1. **Watch app (`watch-app/` → `agent.f3x`)** — native C/LVGL `.f3x` app running on the Fit3:
   - Procedural radar-node emblem (zero third-party artwork; bring your own PNG with `--src`).
   - Animated splash screen, EaseInOut pulse bar, typewriter reply reveal, and key flash.
   - Dual **T9 multi-tap** (default, `80x50 px` thumb-friendly keys) + **QWERTY** keyboard toggle (`<= 44` ASCII chars per task/question).
   - Differentiated non-blocking haptic patterns (`tap`, `ack`, `send`, `reply`, `ai`, `error`, `alert`).
   - Built-in **wrist approval overlay** (`APPROVAL`: `YES` / `NO` / `LATER` → sends `APPROVE:<id>` or `DENY:<id>`, keeps dismissed approvals accessible under `OPS -> ALERT`).
   - Local notification viewer (`NOTIS`), full message reader (`MSG`), and customizable `OPS` presets.
2. **Phone bridge (`android-bridge/` → `agent-bridge.apk`)** — lightweight Android foreground relay (`io.fit3agent.bridge`):
   - Connects in parallel to the Fit3 BLE link (`svc=7` notify, `svc=25` write) **without calling `requestMtu()`**, so **Fit3-App** or **Galaxy Wearable** keeps working normally.
   - Implements the real SM-R390 **4-byte SAP header** (`[Lhi, Llo, hdrCrcHi, hdrCrcLo]`, CRC16-ARC BE) and retries automatically on `rc=201` (`ERROR_GATT_WRITE_REQUEST_BUSY`).
   - **Adaptive alert polling:** idles at `60 s` to save battery, switches to `3 s` polling when an async job is queued (`async: true`), and delivers replies/approvals via **both** a high-importance Android notification (wakes sleeping/closed watch) **and** a direct `FA1|p` frame.
   - Lets you configure Watch MAC, Server URL, and Bearer token directly in the app UI.
3. **Server (`server/` → `agent_watch_server.py`)** — zero-dependency Python HTTP backend:
   - Configured in one file: `config/config.json` (copy from `config/config.example.json`).
   - Dispatches `ASK:<text>` **asynchronously** (`JOB#N QUEUED` in `< 1 s`) over a bounded worker pool using one of **3 adapters**:
     - **`webhook` (universal):** `POST` JSON to any agent endpoint (n8n, Home Assistant, LangGraph, custom agent API). Supports immediate `200 {"reply": "..."}`, `200 {"approval": {...}}`, or async `202` callback via `POST /jobs/{id}/result`.
     - **`cli` (local agents):** runs any user-configured CLI agent via `argv[]` with `shell=False` (`stdin` prompt by default; leading `-` blocked in `arg` mode unless preceded by `--`). Final stdout line `APPROVE:<summary>` triggers a wrist approval prompt.
     - **`openai_chat` (LLM mode):** any OpenAI-compatible `/v1/chat/completions` endpoint (Ollama, LM Studio, OpenRouter, vLLM), also run async so slower reasoning models never time out the watch.
   - **`POST /alerts`** lets any external agent push proactive notifications to your wrist; **`POST /approvals`** lets it request `YES`/`NO` permission from the watch.
   - Safe allowlisted `OPS` checks (`tcp_probe`, `http_probe`, `cron_json`, `systemd_failed`, `git_status`, `static`) and optional thermal/battery/HTTP alert monitor.

## Quick Start

1. **Configure and run the server** on your PC/homelab:
   ```bash
   cp config/config.example.json config/config.json
   # Choose agent.adapter ("webhook", "cli", or "openai_chat") and allowed_cidrs
   python3 server/agent_watch_server.py --config config/config.json
   ```
   A random primary Bearer token is created at `~/.config/fit3-agent/token` (`chmod 600`). Optional separate least-privilege callback token: export `FIT3_AGENT_CALLBACK_TOKEN` (`>= 24` chars).
2. **Build the watch app** (requires `arm-none-eabi-gcc` + a local clone of `yksen/fit3-toolkit`):
   ```bash
   FIT3_TOOLKIT_DIR=/path/to/fit3-toolkit bash watch-app/build.sh
   ```
   Sideload `watch-app/agent.f3x` using **Fit3 Toolkit** (`Apps` tab).
3. **Build & install the Android bridge** (requires JDK 21 + Android SDK API 33 build-tools):
   ```bash
   ANDROID_SDK_ROOT=/path/to/android-sdk bash android-bridge/build_apk.sh
   adb install -r android-bridge/agent-bridge.apk
   ```
4. **Boot order & Android battery optimization matter for notifications:**
   Close Fit3 Toolkit, open **Fit3-App** (or Galaxy Wearable) **first** so it negotiates MTU `517` (avoiding `onConfigureMTU status=4` / ATT Error `0x04`), and **then** tap **START** inside **Agent Bridge**. Set **both** apps to **Unrestricted / Doze whitelist** so Android does not kill notification forwarding.

Full walkthrough, adapter examples, and troubleshooting: [docs/setup.md](docs/setup.md).

## Safety & Legal

- **No sandbox on `.f3x`:** watch apps run native code in the firmware's address space. Read `watch-app/` before installing.
- **Agent permissions are yours:** when using `webhook`, `cli`, or an `openai_chat` backend that exposes tools, connect a **restricted** agent profile/allowlist — never grant unrestricted root/destructive shell actions to a 44-character wrist prompt without explicit confirmation.
- **Built-in hardening:** Bearer token + optional least-privilege callback token (blocked on `/cmd` and `/alerts/test`), CIDR allowlist, wildcard bind refusal, outbound link-local/metadata SSRF guard, bounded worker pool, `shell=False` CLI runner, and same-origin decision webhook enforcement. See [docs/security.md](docs/security.md).
- Licensed under [Apache-2.0](LICENSE).
