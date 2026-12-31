# Architecture

The Samsung Galaxy Fit3 (`SM-R390`, `R390XXU0AZA3`) has Bluetooth Low Energy (BLE GATT) and RFCOMM, **not** Wi-Fi or an IP stack. Reaching a real LLM or automation server therefore uses two complementary apps on the phone plus one lightweight server on your computer.

```mermaid
flowchart LR
    W["Galaxy Fit3\nagent.f3x (C/LVGL)"] -- "BLE GATT svc=7\nFA1|q / FA1|b" --> P["Android Phone\nAgent Bridge (io.fit3agent.bridge)"]
    P -- "BLE GATT svc=25\nFA1|r / FA1|p / FA1|a / FA1|k" --> W
    F["Fit3-App or\nGalaxy Wearable"] -- "MTU 517 + handshake 0x14\nNative notifications" --> W
    P -- "IMPORTANCE_HIGH\nagent_alerts notif" --> F
    P -- "HTTPS / LAN HTTP\nBearer token + CIDR" --> S["PC / Homelab\nagent_watch_server.py"]
    S -- "webhook / cli / openai_chat" --> L["Any AI Agent or LLM\nWebhook / Local CLI / OpenAI API"]
    L -- "POST /jobs/{id}/result\nPOST /alerts · POST /approvals" --> S
```

## Role of Each Component

1. **Watch App (`watch-app/` → `agent.f3x`)**
   - Renders the AMOLED UI, dual T9/QWERTY keyboard, EaseInOut pulse animation, typewriter reveal, haptic patterns, and the `APPROVAL` overlay (`YES` / `NO` / `LATER`).
   - Sends compact ASCII queries (`FA1|q`) via firmware `send_reply(0xFFFFFFFC, ...)` on SAP service `7` without posting phone notifications.
   - Scans the Fit3 BT message heap (`[0x2011e2f4, 0x2011ee00)`) every 100 ms for inbound `FA1` frames written to SAP service `25`.
   - Parses `"APV#<1..9999>:<summary>"` alerts into an isolated `apv_txt` buffer so concurrent status alerts never overwrite a pending approval prompt.
   - Stores anti-replay sequence counters per message kind (`'r'`, `'p'`, `'k'`) in `/user/agent.sav`.

2. **Phone Bridge (`android-bridge/` → `agent-bridge.apk`)**
   - Maintains a **read-only / svc=25-only** parallel BLE GATT connection alongside Fit3-App or Galaxy Wearable.
   - Never calls `requestMtu()`, never answers SAP control frame `0x14`, never writes service `11` (settings) or `30` (OTA).
   - Relays allowlisted commands (`PING`, `BAT`, `STATUS`, `OPS`, `ASK:<1..44>`, `APPROVE:<1..9999>`, `DENY:<1..9999>`) over HTTP/HTTPS with Bearer auth.
   - Polls `/alerts?after=N` every `60 s` when idle and switches to **`3 s` fast polling** (main-thread-tracked `pendingJobs`, up to `180 s`) whenever `/cmd` returns `async: true`.
   - Delivers alerts, job replies, and approval requests via **both** a high-importance Android notification (separate notification ID ranges for alerts vs approvals) **and** a direct `FA1|p` frame on SAP service `25`.

3. **Companion Watch Host (`Fit3-App` or Galaxy Wearable)**
   - Owns MTU `517` negotiation, clock sync, health data, handshake `0x14`, and Android notification forwarding.
   - **Boot order rule:** after rebooting the phone or using Fit3 Toolkit, start Fit3-App (or Wearable) **first**, wait until connected, then start **Agent Bridge**.

4. **Backend Server (`server/agent_watch_server.py`)**
   - Configured through `config/config.json`; zero external Python dependencies (`ThreadingHTTPServer` + bounded `ThreadPoolExecutor`).
   - Dispatches `ASK:<text>` asynchronously via pluggable adapters (`webhook`, `cli`, `openai_chat`) and returns `JOB#N QUEUED` immediately.
   - Manages atomic job & wrist approval state (`JobStore`, IDs `1..9999`, optional `0600` persistence via `server.state_file`), rejecting late/duplicate results with `409` and preventing duplicate approval decisions.
   - Runs safe built-in checks for `OPS` presets (`tcp_probe`, `http_probe`, `cron_json`, `systemd_failed`, `git_status`, `static`) and optional thermal/battery/HTTP alerts.

## Implementation Notes

- **Watch app (`watch-app/`, `SM-R390` / `R390XXU0AZA3`):**
  - Freestanding Cortex-M4 Thumb-2 C (`arm-none-eabi-gcc`): zero globals except `APP_EXPORT(f3x_app)`, zero `.data`/`.bss`, zero libc/libgcc, ASCII-only watch-face fonts, and one `app_malloc(sizeof(AgentState))` block.
  - `.f3x` image cap is `32768 B` (multiple of 4; keep 8-byte aligned). `set_txt(lab, cache, text)` reads/writes up to `TXT_MAX` (28 bytes), so every cache array passed to `set_txt` must be `char[TXT_MAX]`.
  - Decorative LVGL objects clear `FL_CLICKABLE` so they do not swallow taps; T9 commit ticks rebuild the keyboard only when `kb_shift` changes.
  - Notice record offsets on `R390XXU0AZA3`: `+0x1b8` title, `+0x25a` text, `+0x47c` app name, `+0x524` Android package (`+0x128` is decimal app ID key).
  - Verified motor pattern IDs from `motor_pattern_table` (`0x2c2e8b74`): `1=[80]`, `4=[100,100,100]`, `5=[100,100,250]`, `8=[500]`.
- **Android bridge (`android-bridge/`):**
  - Requeues GATT writes on `rc == 201` (`ERROR_GATT_WRITE_REQUEST_BUSY`, up to 6 retries every `250 ms`).
  - Uses `private static final class GattCb` to avoid a `d8` NPE on inner callbacks.
  - Keep `OPS` command names synchronized across `watch-app/brand_config.h` (`FA_OP*_CMD`), `android-bridge/src/io/fit3agent/bridge/AgentProto.java` (`ALLOWLIST`), and `config/config.json` (`ops`).
