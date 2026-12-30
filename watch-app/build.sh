#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
TOOLKIT="${FIT3_TOOLKIT_DIR:-$ROOT/../fit3-toolkit}"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "=== 1. HOST C UNIT TESTS (-Wall -Wextra -Werror -O2) ==="
gcc -Wall -Wextra -Werror -O2 "$HERE/tests/test_agent_proto.c" -o "$TMP_DIR/test_agent_proto"
"$TMP_DIR/test_agent_proto"
gcc -Wall -Wextra -Werror -O2 "$HERE/tests/test_agent_ui.c" -o "$TMP_DIR/test_agent_ui"
"$TMP_DIR/test_agent_ui"

if [ ! -f "$HERE/agent_sprites.h" ] || [ ! -f "$HERE/agent_icon.png" ]; then
  echo "=== 2. GENERATE DEFAULT PROCEDURAL ASSETS ==="
  python3 "$HERE/make_assets.py"
fi

if [ ! -f "$TOOLKIT/src/f3x/build_f3x.py" ]; then
  echo "SKIP .f3x package build: set FIT3_TOOLKIT_DIR=/path/to/fit3-toolkit"
  exit 0
fi

echo "=== 3. PACKAGE & VERIFY agent.f3x ==="
# Do NOT use python3 -I: isolated mode drops site-packages and Pillow imports fail.
python3 "$TOOLKIT/src/f3x/build_f3x.py" "$HERE/agent.c" "$HERE/agent.f3x" --name "Agent" --icon "$HERE/agent_icon.png"
python3 "$TOOLKIT/src/f3x/build_f3x.py" --check "$HERE/agent.f3x"

echo "=== 4. INTEGRATION TEST (CAP / ICON / SELF-MARKER / SAP RESYNC) ==="
FIT3_TOOLKIT_DIR="$TOOLKIT" python3 "$HERE/tests/test_agent_bridge.py"
sha256sum "$HERE/agent.f3x" "$HERE/agent_icon.png"
