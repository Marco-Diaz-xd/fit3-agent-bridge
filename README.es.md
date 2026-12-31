# fit3-agent-bridge (Español)

Puente bidireccional universal entre un **Samsung Galaxy Fit3 (`SM-R390`, firmware `R390XXU0AZA3`)** y **cualquier agente de IA** (vía webhook asíncrono, agente CLI local o endpoint LLM OpenAI-compatible), construido sobre [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit).

> **English documentation:** [README.md](README.md).  
> **Guía paso a paso:** [docs/setup.md](docs/setup.md).

## ¿Cómo se complementan las dos apps?

El Galaxy Fit3 **no tiene Wi-Fi ni stack IP propio**; solo Bluetooth Low Energy (BLE GATT) y RFCOMM:

1. **App del reloj (`watch-app/` → `agent.f3x`)** — app nativa C/LVGL para el Fit3:
   - Emblema geométrico procedural propio (sin arte con copyright; puedes usar tu PNG local con `--src`).
   - Splash animado, barra pulsante *EaseInOut*, revelado *typewriter* y destello al pulsar teclas.
   - Teclado dual **T9 multi-tap** (por defecto, teclas `80x50 px` cómodas para el pulgar) + **QWERTY** (`<= 44` caracteres ASCII por encargo/consulta).
   - Vibraciones diferenciadas no bloqueantes (`tap`, `ack`, `send`, `reply`, `ai`, `error`, `alert`).
   - Pantalla de **aprobación en muñeca** (`APPROVAL`: `YES` / `NO` / `LATER` → envía `APPROVE:<id>` o `DENY:<id>`, recuperable desde `OPS -> ALERT`).
   - Visor de notificaciones locales (`NOTIS`), lector completo (`MSG`) y botones `OPS` personalizables.
2. **App de celular (`android-bridge/` → `agent-bridge.apk`)** — puente Android en segundo plano (`io.fit3agent.bridge`):
   - Se conecta en paralelo al Fit3 (`svc=7` notify, `svc=25` write) **sin tocar `requestMtu()`**, para no interferir con **Fit3-App** ni **Galaxy Wearable**.
   - Implementa la cabecera real SAP de **4 bytes** del SM-R390 (`[Lhi, Llo, hdrCrcHi, hdrCrcLo]`, CRC16-ARC BE) y reintenta automáticamente en `rc=201` (`ERROR_GATT_WRITE_REQUEST_BUSY`).
   - **Sondeo adaptativo:** en reposo consulta `/alerts` cada `60 s`; cuando se encola una tarea asíncrona (`async: true`), acelera a `3 s` y entrega respuestas y aprobaciones por **doble ruta** (notificación Android de alta importancia + trama directa `FA1|p`).
   - MAC del reloj, URL del servidor y token Bearer se configuran directamente desde la interfaz del teléfono.
3. **Servidor (`server/` → `agent_watch_server.py`)** — Python estándar sin dependencias externas:
   - Todo configurable en `config/config.json` (copiado desde `config/config.example.json`).
   - Despacha `ASK:<texto>` de forma **asíncrona** (`JOB#N QUEUED` en `< 1 s`) con pool acotado y **3 adaptadores**:
     - **`webhook` (universal):** `POST` JSON a cualquier agente (n8n, Home Assistant, LangGraph, API propia). Acepta `200 {"reply": "..."}`, `200 {"approval": {...}}` o `202` con respuesta posterior en `POST /jobs/{id}/result`.
     - **`cli` (agentes locales):** ejecuta cualquier agente CLI vía `argv[]` con `shell=False` (prompt por `stdin` por defecto; en modo `arg` bloquea guión inicial salvo `--`). Si la última línea empieza por `APPROVE:`, dispara una aprobación en el reloj.
     - **`openai_chat` (modo LLM):** cualquier endpoint `/v1/chat/completions` (Ollama, LM Studio, OpenRouter, vLLM), también asíncrono para no cortar modelos lentos.
   - **`POST /alerts`** para alertas proactivas desde tu agente y **`POST /approvals`** para pedir permiso `YES`/`NO` en la muñeca.
   - Presets `OPS` seguros (`tcp_probe`, `http_probe`, `cron_json`, `systemd_failed`, `git_status`, `static`) y monitor opcional de temperatura/batería/HTTP.

## Inicio rápido

1. **Configura y arranca el servidor:**
   ```bash
   cp config/config.example.json config/config.json
   # Elige agent.adapter ("webhook", "cli" u "openai_chat") y allowed_cidrs
   python3 server/agent_watch_server.py --config config/config.json
   ```
   Al primer inicio se crea el token primario en `~/.config/fit3-agent/token` (`chmod 600`). Opcional: exporta `FIT3_AGENT_CALLBACK_TOKEN` (`>= 24` caracteres) para dar permisos mínimos al agente externo.
2. **Compila la app del reloj** (requiere `arm-none-eabi-gcc` y copia local de `yksen/fit3-toolkit`):
   ```bash
   FIT3_TOOLKIT_DIR=/ruta/a/fit3-toolkit bash watch-app/build.sh
   ```
   Instala `watch-app/agent.f3x` con **Fit3 Toolkit** (pestaña `Apps`).
3. **Compila e instala el puente Android** (requiere JDK 21 + Android SDK API 33):
   ```bash
   ANDROID_SDK_ROOT=/ruta/a/android-sdk bash android-bridge/build_apk.sh
   adb install -r android-bridge/agent-bridge.apk
   ```
4. **Orden de arranque y batería en Android (clave para las notificaciones):**
   Tras instalar un `.f3x` o reiniciar el teléfono, cierra Fit3 Toolkit, abre **primero Fit3-App** (o Galaxy Wearable) para que negocie MTU `517` (evitando `onConfigureMTU status=4` / ATT Error `0x04`), y **después** pulsa **START** en **Agent Bridge**. Añade **ambas** apps a la lista de exclusión de ahorro de batería / **Doze** para que Android no detenga el reenvío al reloj.

## Seguridad y licencia

- **Sin sandbox en `.f3x`:** revisa `watch-app/` antes de compilar o instalar.
- **Permisos del agente:** en `webhook`, `cli` o un backend `openai_chat` con herramientas habilitadas, conecta un perfil **restringido** (nunca root ni borrados destructivos sin aprobación).
- Detalles completos en [docs/security.md](docs/security.md), [docs/protocol.md](docs/protocol.md) y [docs/architecture.md](docs/architecture.md).
- Licencia: [Apache-2.0](LICENSE).
