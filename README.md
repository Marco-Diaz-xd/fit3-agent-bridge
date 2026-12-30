# fit3-agent-bridge

Two-way AI agent bridge for the **Samsung Galaxy Fit3 (`SM-R390`, firmware `R390XXU0AZA3`)**, built on top of [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit).

Unlike standalone mock-AI watch apps, **fit3-agent-bridge** connects your wrist directly to **any OpenAI-compatible LLM endpoint** (Ollama, LM Studio, OpenRouter, vLLM, or your own agent gateway) through a minimal Android BLE relay and a hardened, zero-dependency Python backend.

> **Spanish guide:** see [README.es.md](README.es.md).  
> **Step-by-step setup:** see [docs/setup.md](docs/setup.md).

## Why Both Apps Work Together

The Galaxy Fit3 has **no Wi-Fi and no IP stack**, only Bluetooth Low Energy (BLE GATT) and RFCOMM. To put a real agent on your wrist, the two apps complement each other:

1. **Watch app (`watch-app/` → `agent.f3x`)** — native C/LVGL `.f3x` app running on the Fit3:
   - Procedural radar-node emblem (zero third-party artwork; bring your own PNG with `--src`).
   - Animated splash screen, EaseInOut pulse bar while waiting for the LLM, typewriter reply reveal, and key flash.
   - Dual **T9 multi-tap** (default, `80x50 px` thumb-friendly keys) + **QWERTY** keyboard toggle (`<= 44` ASCII chars per query).
   - Differentiated non-blocking haptic patterns (`tap`, `ack`, `send`, `reply`, `ai`, `error`, `alert`).
   - Local notification viewer (`NOTIS`), full message reader (`MSG`), and customizable `OPS` presets.
2. **Phone bridge (`android-bridge/` → `agent-bridge.apk`)** — lightweight Android foreground relay (`io.fit3agent.bridge`):
   - Connects in parallel to the Fit3 BLE link (`svc=7` notify, `svc=25` write) **without calling `requestMtu()`**, so **Fit3-App** or **Galaxy Wearable** keeps working normally.
   - Implements the real SM-R390 **4-byte SAP header** (`[Lhi, Llo, hdrCrcHi, hdrCrcLo]`, CRC16-ARC BE) and retries automatically on `rc=201` (`ERROR_GATT_WRITE_REQUEST_BUSY`).
   - Polls backend alerts and delivers them via **both** a high-importance Android notification (forwarded to the sleeping/closed watch by Fit3-App or Wearable) **and** a direct `FA1|p` frame when the watch app is open.
   - Lets you configure Watch MAC, Server URL, and Bearer token directly in the app UI.
3. **Server (`server/` → `agent_watch_server.py`)** — zero-dependency Python HTTP server:
   - Configured via one file: `config/config.json` (copy from `config/config.example.json`).
   - Connects `ASK:<text>` to **any** OpenAI-compatible `/v1/chat/completions` URL with rate limits and timeout caps.
   - Maps `OPS` buttons to safe allowlisted checks (`tcp_probe`, `http_probe`, `cron_json`, `systemd_failed`, `git_status`, `static`) — **no arbitrary shell execution**.
   - Optional thermal, battery, and HTTP alert monitor.

## Directory Structure

```text
fit3-agent-bridge/
├── config/
│   └── config.example.json     # Server config template
├── watch-app/                  # Native Fit3 .f3x app (C/LVGL, freestanding Thumb-2)
│   ├── agent.c
│   ├── brand_config.h          # Edit app name, colors & OPS labels here
│   ├── agent_proto.h           # FA1 framing, CRC16-ARC, base64url, anti-replay
│   ├── agent_ui_logic.h        # T9, EaseInOut curve, typewriter, haptic sequencer
│   ├── make_assets.py          # Procedural icon/sprite generator (+ optional --src)
│   ├── build.sh
│   └── tests/
├── android-bridge/             # Pure-SDK Android relay APK (no Gradle needed)
│   ├── AndroidManifest.xml
│   ├── build_apk.sh
│   ├── res/xml/network_security_config.xml
│   ├── src/io/fit3agent/bridge/
│   └── tests/TestAgentProto.java
├── server/                     # Zero-dependency Python HTTP backend
│   ├── agent_watch_server.py
│   ├── agent-watch.service.example
│   └── test_agent_watch_server.py
├── docs/
│   ├── architecture.md         # Architecture and implementation notes
│   ├── protocol.md             # FA1 wire format + SM-R390 4-byte SAP header
│   ├── security.md             # No-sandbox notice, RFCOMM warning, token/CIDR rules
│   ├── setup.md                # Complete step-by-step installation guide
│   └── upstream-notes.md       # Technical findings ready to share with fit3-toolkit
├── scripts/
│   └── verify_all.sh           # Runs tests, builds (if toolchains found) & leak check
├── README.es.md                # Spanish documentation
├── LICENSE                     # Apache License 2.0
└── NOTICE
```

## Quick Start

1. **Configure and run the server** on your PC/homelab:
   ```bash
   cp config/config.example.json config/config.json
   # Edit config/config.json (LLM endpoint, models, allowed_cidrs, ops)
   python3 server/agent_watch_server.py --config config/config.json
   ```
   A random Bearer token is created at `~/.config/fit3-agent/token` (`chmod 600`).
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
4. **Boot order matters for notifications:**
   After installing `.f3x` or rebooting your phone, close Fit3 Toolkit, open **Fit3-App** (or Galaxy Wearable) **first** so it negotiates MTU `517`, and **then** tap **START** inside **Agent Bridge**.

Full walkthrough and troubleshooting: [docs/setup.md](docs/setup.md).

## Safety & Legal

- **No sandbox on `.f3x`:** watch apps run native code in the firmware's address space. Read `watch-app/` before installing.
- **No Samsung firmware or copyrighted assets included:** bring your own stock firmware copy when using `fit3-toolkit`, and use `--src` if you want a custom local icon.
- **Security model:** Bearer token + CIDR allowlist + wildcard bind refusal + strict command allowlist. See [docs/security.md](docs/security.md).
- Licensed under [Apache-2.0](LICENSE).
