# fit3-agent-bridge (Español)

Puente bidireccional entre un **Samsung Galaxy Fit3 (`SM-R390`, firmware `R390XXU0AZA3`)** y **cualquier agente o LLM compatible con OpenAI** (Ollama, LM Studio, OpenRouter, vLLM o tu propio gateway), construido sobre [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit).

> **English documentation:** [README.md](README.md).  
> **Guía paso a paso:** [docs/setup.md](docs/setup.md).

## ¿Por qué van las dos apps juntas?

El Galaxy Fit3 **no tiene Wi-Fi ni stack IP propio**; solo Bluetooth Low Energy (BLE GATT) y RFCOMM. Por eso la solución se compone de dos apps complementarias más un servidor ligero en tu PC o homelab:

1. **App del reloj (`watch-app/` → `agent.f3x`)** — app nativa C/LVGL para el Fit3:
   - Emblema geométrico procedural propio (sin arte con copyright; puedes usar tu PNG local con `--src`).
   - Splash animado, barra pulsante *EaseInOut* mientras espera la respuesta de la IA, revelado *typewriter* y destello al pulsar teclas.
   - Teclado dual **T9 multi-tap** (por defecto, teclas `80x50 px` cómodas para el pulgar) + **QWERTY** (`<= 44` caracteres ASCII por consulta).
   - Vibraciones diferenciadas no bloqueantes (`tap`, `ack`, `send`, `reply`, `ai`, `error`, `alert`).
   - Visor de notificaciones locales (`NOTIS`), lector completo (`MSG`) y botones `OPS` personalizables.
2. **App de celular (`android-bridge/` → `agent-bridge.apk`)** — puente Android en segundo plano (`io.fit3agent.bridge`):
   - Se conecta en paralelo al Fit3 (`svc=7` notify, `svc=25` write) **sin tocar `requestMtu()`**, para no interferir con **Fit3-App** ni **Galaxy Wearable**.
   - Implementa la cabecera real SAP de **4 bytes** del SM-R390 (`[Lhi, Llo, hdrCrcHi, hdrCrcLo]`, CRC16-ARC BE) y reintenta automáticamente en `rc=201` (`ERROR_GATT_WRITE_REQUEST_BUSY`).
   - Consulta alertas del servidor y las entrega por **doble ruta**: notificación Android de alta importancia (para que Fit3-App o Wearable avisen con el reloj dormido) + trama directa `FA1|p` si la app del reloj está abierta.
   - MAC del reloj, URL del servidor y token Bearer se configuran directamente desde la interfaz del teléfono.
3. **Servidor (`server/` → `agent_watch_server.py`)** — Python estándar sin dependencias externas:
   - Configurable en un único archivo: `config/config.json` (copiado desde `config/config.example.json`).
   - Conecta `ASK:<texto>` con cualquier endpoint OpenAI-compatible (`/v1/chat/completions`), con límites de tasa y timeout.
   - Presets `OPS` seguros (`tcp_probe`, `http_probe`, `cron_json`, `systemd_failed`, `git_status`, `static`): **sin ejecución arbitraria de comandos shell**.
   - Monitor opcional de temperatura, batería y servicios HTTP.

## Inicio rápido

1. **Configura y arranca el servidor:**
   ```bash
   cp config/config.example.json config/config.json
   # Edita config/config.json (LLM, modelos, allowed_cidrs, ops)
   python3 server/agent_watch_server.py --config config/config.json
   ```
   Al primer inicio se crea un token aleatorio en `~/.config/fit3-agent/token` (`chmod 600`).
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
4. **Orden de arranque recomendado (clave para las notificaciones):**
   Tras instalar un `.f3x` o reiniciar el teléfono, cierra Fit3 Toolkit, abre **primero Fit3-App** (o Galaxy Wearable) para que negocie MTU `517`, y **después** pulsa **START** en **Agent Bridge**.

## Seguridad y licencia

- **Sin sandbox en `.f3x`:** el código del reloj corre con acceso total al firmware. Revisa `watch-app/` antes de compilar o instalar.
- **Sin firmware Samsung ni assets protegidos:** cada usuario aporta su propia copia del firmware stock en `fit3-toolkit`.
- Detalles completos en [docs/security.md](docs/security.md), [docs/protocol.md](docs/protocol.md) y [docs/architecture.md](docs/architecture.md).
- Licencia: [Apache-2.0](LICENSE).
