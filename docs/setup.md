# Step-by-Step Setup Guide

## What You Need

1. **Samsung Galaxy Fit3 (`SM-R390`)** on firmware **`R390XXU0AZA3`**, already prepared with [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit) Application Hub (`--hub`).
2. **Android phone** (Android 10+ / API 29+, tested on Android 13 / API 33) running either **Fit3-App** (`io.github.yuriyurin.fit3companion`) or **Galaxy Wearable**.
3. **Computer / Homelab** (Linux recommended) running Python 3.10+ and an OpenAI-compatible LLM endpoint (Ollama, LM Studio, OpenRouter, vLLM, etc.).
4. **Build tools** (if compiling from source):
   - Watch app: `arm-none-eabi-gcc`, `python3` with `numpy` and `Pillow`, and a local clone of `yksen/fit3-toolkit`.
   - Android bridge: JDK 17/21 and Android SDK command-line tools (API 33 `android.jar` + `build-tools`).

---

## Step 1: Configure & Start the Server

```bash
cd fit3-agent-bridge
cp config/config.example.json config/config.json
```

Edit `config/config.json`:
- **`llm.chat_url`**: point to your OpenAI-compatible endpoint (e.g., `http://127.0.0.1:11434/v1/chat/completions` for Ollama).
- **`llm.models`**: ordered list of model names (falls back automatically if the first fails or times out).
- **`llm.api_key_env`**: name of an environment variable holding your API key (optional for local Ollama; never paste raw keys in JSON).
- **`server.allowed_cidrs`**: networks allowed to reach the server (e.g. `["127.0.0.0/8", "192.168.1.0/24"]`).
- **`ops`**: customize what the watch's `HOST`, `CRON`, and `CUSTOM` buttons check.

Start the server:
```bash
python3 server/agent_watch_server.py --config config/config.json
```

On first launch, a Bearer token is generated at `~/.config/fit3-agent/token` (`chmod 600`). View it locally with:
```bash
cat ~/.config/fit3-agent/token
```

Optional systemd user service: copy `server/agent-watch.service.example` to `~/.config/systemd/user/agent-watch.service`, edit paths, and run:
```bash
systemctl --user enable --now agent-watch.service
```

For access outside your home Wi-Fi, put the loopback server (`127.0.0.1:18765`) behind **HTTPS** (Cloudflare Tunnel, Tailscale Serve, Caddy, or Nginx).

---

## Step 2: Customize & Build the Watch App (`agent.f3x`)

*(Optional)* Edit `watch-app/brand_config.h` to change:
- App name on the watch (`FA_APP_NAME`), splash text (`FA_SPLASH_TITLE`), and colors (`C_FA_*`).
- Labels and command strings for the 3 configurable `OPS` buttons (`FA_OP1_*`, `FA_OP2_*`, `FA_OP3_*`).
  > If you rename a command string (e.g. `HOST` → `NAS`), update the same name in `android-bridge/src/io/fit3agent/bridge/AgentProto.java` (`ALLOWLIST`) and `config/config.json` (`ops`).

*(Optional)* Generate a custom icon/sprite from your own local PNG instead of the default procedural radar emblem:
```bash
python3 watch-app/make_assets.py --src /path/to/your_icon.png
```

Build and verify `agent.f3x`:
```bash
FIT3_TOOLKIT_DIR=/path/to/fit3-toolkit bash watch-app/build.sh
```

Copy `watch-app/agent.f3x` to your phone's `Download/` folder.
Close Fit3-App / Wearable and Agent Bridge temporarily, open **Fit3 Toolkit → Apps**, and sideload `agent.f3x`.

---

## Step 3: Build & Install the Android Bridge (`agent-bridge.apk`)

If using HTTP on a local LAN IP without TLS (for testing only), add that single IP inside `android-bridge/res/xml/network_security_config.xml`. For production, use **HTTPS**.

Build the APK:
```bash
ANDROID_SDK_ROOT=/path/to/android-sdk bash android-bridge/build_apk.sh
```

Install on your phone:
```bash
adb install -r android-bridge/agent-bridge.apk
```

---

## Step 4: Configure & Start (Important Boot Order!)

1. Close **Fit3 Toolkit** after installing `agent.f3x`.
2. Open **Fit3-App** (or **Galaxy Wearable**) **first** and wait until it shows **Connected** (this negotiates MTU `517` cleanly).
   - In Fit3-App, make sure notification forwarding is **enabled** and **Agent Bridge** is allowed in the forwarded apps list so alerts wake your watch even when `agent.f3x` is closed.
3. Open **Agent Bridge**, grant Bluetooth + Notification permissions, and fill in:
   - **Fit3 MAC**: your watch's Bluetooth address (`AA:BB:CC:DD:EE:FF`).
   - **Server URL**: e.g. `https://agent.example.com` (or `http://192.168.x.x:18765` if added to `network_security_config.xml`).
   - **Bearer Token**: the token from `~/.config/fit3-agent/token`.
4. Tap **SAVE**, **TEST SERVER** (expect `HTTP 200`), then **START** (expect `READY: parallel notify active (no MTU touch)`).
5. Tap **TEST ALERT** to verify you receive the alert both when the watch screen is asleep and inside `agent.f3x`.
6. Open **Application Hub → Agent** on your Fit3 and test `STATUS`, `PING`, `BAT`, and `ASK` (T9/QWERTY).

---

## Troubleshooting

- **`Fit3-App` stuck in `Reconnecting in 60s...`**: Force-stop both Fit3-App and Agent Bridge, start **Fit3-App first**, wait for `Connected`, then start **Agent Bridge**. (Cause: if Agent Bridge holds the ACL open while Fit3-App reconnects, the watch rejects a second `Exchange MTU` with ATT Error `0x04`.)
- **`No ACK. Check bridge.` on watch**: Confirm Agent Bridge shows `CONNECTED`, check `RESET SEQ` if you reinstalled the watch app (resets anti-replay sequence counters), and ensure the server token matches.
- **`SERVER OFFLINE` or `HTTP 401/403`**: Verify `TEST SERVER` works, check `config/config.json -> server.allowed_cidrs`, and confirm HTTPS is configured when cleartext HTTP is blocked.
- **No `ASK:` answer**: Check `llm.chat_url` and `llm.models` in `config/config.json` and inspect server stderr logs.
- **Watch app fails to open**: Confirm exact firmware `R390XXU0AZA3`, and note `agent.f3x` is ~17 KB (within the 32 KB spec cap). Keep a smaller fallback `.f3x` handy if testing heavy custom sprites.
