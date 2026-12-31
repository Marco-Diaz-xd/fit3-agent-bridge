#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

echo "=== 1. SERVER TESTS ==="
python3 "$ROOT/server/test_agent_watch_server.py"

echo "=== 2. WATCH APP TESTS & OPTIONAL .f3x BUILD ==="
bash "$ROOT/watch-app/build.sh"

echo "=== 3. ANDROID BRIDGE TESTS & OPTIONAL APK BUILD ==="
bash "$ROOT/android-bridge/build_apk.sh"

echo "=== 4. BASIC SECRET / CONFIG HYGIENE CHECK ==="
if grep -rnE \
  --exclude-dir=build --exclude-dir=.git --exclude-dir=__pycache__ \
  --exclude='*.f3x' --exclude='*.apk' --exclude='*.png' --exclude='*.keystore' \
  '(BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY|ghp_[A-Za-z0-9]{20,}|sk-[A-Za-z0-9]{20,}|[0-9]{8,10}:[A-Za-z0-9_-]{35})' \
  "$ROOT"; then
  echo "FAIL: possible secret pattern detected"
  exit 1
fi

echo "=== 5. VALIDATE EXAMPLE CONFIG JSON ==="
python3 - <<PY
import json
cfg = json.load(open("$ROOT/config/config.example.json", encoding="utf-8"))
assert cfg["server"]["host"] not in ("0.0.0.0", "::"), "wildcard host in example config"
assert "ops" in cfg and "agent" in cfg and "alerts" in cfg
assert cfg["agent"]["adapter"] in ("webhook", "cli", "openai_chat")
print("CONFIG_EXAMPLE_OK")
PY

echo "ALL CHECKS PASSED"
