# Step-by-Step Setup Guide

## What You Need

1. **Samsung Galaxy Fit3 (`SM-R390`)** on firmware **`R390XXU0AZA3`**, already prepared with [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit) Application Hub (`--hub`).
2. **Android phone** (Android 10+ / API 29+, tested on Android 13 / API 33) running either **Fit3-App** (`io.github.yuriyurin.fit3companion`) or **Galaxy Wearable**.
3. **Computer / Homelab** (Linux recommended) running Python 3.10+ and the AI agent or LLM you want to connect.
4. **Build tools** (if compiling from source):
   - Watch app: `arm-none-eabi-gcc`, `python3` with `numpy` and `Pillow`, and a local clone of `yksen/fit3-toolkit`.
   - Android bridge: JDK 17/21 and Android SDK command-line tools (API 33 `android.jar` + `build-tools`).

---

## Step 1: Configure & Start the Server

```bash
cd fit3-agent-bridge
cp config/config.example.json config/config.json
```

Choose **`agent.adapter`** in `config/config.json`:

### Option A: `webhook` (recommended for any external agent)
Connects to any HTTP endpoint (n8n, Home Assistant, LangGraph, custom gateway):
```json
"agent": {
  "adapter": "webhook",
  "callback_base_url": "http://127.0.0.1:18765",
  "callback_token_env": "FIT3_AGENT_CALLBACK_TOKEN",
  "webhook": {
    "url": "http://127.0.0.1:8080/agent",
    "decision_url": "",
    "api_key_env": "FIT3_AGENT_WEBHOOK_KEY",
    "timeout_sec": 20.0
  }
}
```
The server sends:
```json
{
  "job_id": 1,
  "prompt": "check deploy status",
  "source": "fit3",
  "max_chars": 120,
  "callback_url": "http://127.0.0.1:18765/jobs/1/result",
  "alerts_url": "http://127.0.0.1:18765/alerts"
}
```
Your agent can reply:
- **`200 {"reply": "Deploy OK"}`** — sent directly to the watch.
- **`200 {"approval": {"summary": "Deploy v2?", "ttl_sec": 300}}`** — opens `APPROVAL` (`YES`/`NO`) on the watch; when decided, the server posts `{"type": "approval_decision", "approval_id": 1, "job_id": 1, "decision": "approved", ...}` to `decision_url` (or `webhook.url`, same origin enforced).
- **`202`** — accepted async; when finished, your agent posts `{"reply": "..."}` (or `{"approval": {...}}`) to `callback_url` using `Authorization: Bearer <token>`.

### Option B: `cli` (local CLI agent on your PC)
```json
"agent": {
  "adapter": "cli",
  "cli": {
    "argv": ["your-agent-cli", "--non-interactive-flag"],
    "prompt_mode": "stdin",
    "cwd": "",
    "timeout_sec": 120.0
  }
}
```
- Runs strictly with `shell=False`.
- `prompt_mode: "stdin"` (default) avoids CLI flag injection. If you set `"arg"`, include `"{prompt}"` in `argv` (prompts starting with `-` are blocked unless `"--"` appears before `"{prompt}"`).
- If the last non-empty line printed to stdout is `APPROVE:<summary>`, the server creates a wrist approval request.

### Option C: `openai_chat` (LLM-only mode)
```json
"agent": {
  "adapter": "openai_chat",
  "openai_chat": {
    "enabled": true,
    "chat_url": "http://127.0.0.1:11434/v1/chat/completions",
    "api_key_env": "FIT3_AGENT_LLM_API_KEY",
    "models": ["llama3.2:3b"]
  }
}
```

### Start the Server
```bash
python3 server/agent_watch_server.py --config config/config.json
```
- First start creates a primary Bearer token at `~/.config/fit3-agent/token` (`chmod 600`).
- For least privilege, set `FIT3_AGENT_CALLBACK_TOKEN` (`>= 24` chars) in the environment for external agents: that token works on `/alerts`, `/jobs/*`, and `/approvals/*`, and is rejected (`401`) on `/cmd` and `/alerts/test`.
- Set `"server.state_file": "~/.config/fit3-agent/state.json"` if you want job/approval counters and pending approvals to survive restarts.
- Optional systemd user service: copy `server/agent-watch.service.example` to `~/.config/systemd/user/agent-watch.service`, edit paths, and run `systemctl --user enable --now agent-watch.service`. For the `cli` adapter, keep `Environment="HOME=%h"` and `PATH` (plus any agent-specific home dir via a `chmod 600` `EnvironmentFile=`), and raise `agent.cli.timeout_sec` if the CLI performs database integrity checks or migrations on startup.
- Put loopback (`127.0.0.1:18765`) behind **HTTPS** (Cloudflare Tunnel, Tailscale Serve, Caddy, or Nginx) before exposing outside your LAN.

---

## Step 2: Customize & Build the Watch App (`agent.f3x`)

*(Optional)* Edit `watch-app/brand_config.h` for app name, splash text, palette, and `OPS` button labels/commands (keep `OPS` names synced with `AgentProto.java ALLOWLIST` and `config/config.json -> ops`).

*(Optional)* Use your own local PNG instead of the default procedural radar emblem:
```bash
python3 watch-app/make_assets.py --src /path/to/your_icon.png
```

Build and verify:
```bash
FIT3_TOOLKIT_DIR=/path/to/fit3-toolkit bash watch-app/build.sh
```
Copy `watch-app/agent.f3x` to your phone's `Download/` folder, close Fit3-App / Wearable and Agent Bridge temporarily, open **Fit3 Toolkit → Apps**, and sideload `agent.f3x`.

---

## Step 3: Build & Install the Android Bridge (`agent-bridge.apk`)

```bash
ANDROID_SDK_ROOT=/path/to/android-sdk bash android-bridge/build_apk.sh
adb install -r android-bridge/agent-bridge.apk
```
*(HTTP without TLS is blocked except `127.0.0.1`/`localhost`; for LAN HTTP testing only, add that single IP to `android-bridge/res/xml/network_security_config.xml`.)*

---

## Step 4: Configure & Start (Important Boot Order!)

1. Close **Fit3 Toolkit** after installing `agent.f3x`.
2. Open **Fit3-App** (or **Galaxy Wearable**) **first** and wait until **Connected** (negotiates MTU `517` requested / `512` negotiated, `status=0`). Enable notification forwarding and allow **Agent Bridge**.
3. Disable battery optimization (**Unrestricted** / Doze whitelist) for **both** **Fit3-App** (or Galaxy Wearable) **and** **Agent Bridge** so Android does not kill notification forwarding in the background. Via ADB: `adb shell dumpsys deviceidle whitelist +io.github.yuriyurin.fit3companion` and `adb shell dumpsys deviceidle whitelist +io.fit3agent.bridge`.
4. Open **Agent Bridge**, grant Bluetooth + Notification permissions, and enter **Fit3 MAC**, **Server URL**, and **Primary Bearer Token**.
5. Tap **SAVE**, **TEST SERVER** (`HTTP 200`), **START** (`READY`), then **TEST ALERT**.
6. Open **Application Hub → Agent** on your Fit3 and test `STATUS`, `BAT`, `OPS`, `NOTIS`, and `ASK`.

---

## Troubleshooting

- **`Fit3-App` stuck in `Reconnecting in 60s...` / notifications only show on the phone**: Force-stop both Fit3-App and Agent Bridge, start **Fit3-App first**, wait for `Connected`, then start **Agent Bridge** (avoids `onConfigureMTU status=4` / ATT Error `0x04` when the bridge connects first). Also confirm **both** apps are exempt from Android Doze/battery optimization.
- **`No ACK. Check bridge.`**: Verify Agent Bridge shows `CONNECTED`, tap `RESET SEQ` after reinstalling `.f3x`, and verify the token.
- **`JOB#N QUEUED` but no final reply**: Check `GET /jobs/N` with your Bearer token and inspect server stderr logs.
- **`AGENT BUSY` (HTTP 429)**: Active jobs hit `agent.max_pending_jobs` (default `8`). Wait for jobs to finish or raise the cap carefully.
- **`APV#N NOT FOUND` or `EXPIRED`**: Pending approvals expire after `approval_ttl_sec` (default `300 s`); enable `server.state_file` to persist pending approvals across restarts.
