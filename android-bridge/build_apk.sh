#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"

if [ -z "${JAVA_HOME:-}" ]; then
  if [ -d /usr/lib/jvm/java-21-openjdk-amd64 ]; then
    export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
  elif command -v javac >/dev/null 2>&1; then
    export JAVA_HOME="$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")"
  fi
fi
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"

SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/.local/opt/android-sdk-min}}"
ANDROID_JAR="${ANDROID_JAR:-$SDK/platforms/android-13/android.jar}"
if [ ! -f "$ANDROID_JAR" ] && [ -f "$SDK/platforms/android-33/android.jar" ]; then
  ANDROID_JAR="$SDK/platforms/android-33/android.jar"
fi
BT="${ANDROID_BUILD_TOOLS:-$SDK/build-tools/android-13}"
if [ ! -x "$BT/aapt2" ] && [ -d "$SDK/build-tools" ]; then
  BT="$(find "$SDK/build-tools" -maxdepth 1 -mindepth 1 -type d | sort -V | tail -n 1)"
fi

BUILD="$ROOT/build"
KS="${KEYSTORE_PATH:-$ROOT/debug.keystore}"
KS_PASS="${KEYSTORE_PASS:-android}"
KS_ALIAS="${KEYSTORE_ALIAS:-fit3agentbridge}"
OUT_APK="$ROOT/agent-bridge.apk"

rm -rf "$BUILD"
mkdir -p "$BUILD/gen" "$BUILD/classes" "$BUILD/host" "$BUILD/dex" "$BUILD/res-compiled"

echo "=== 1. HOST JAVA PROTO TESTS ==="
javac --release 11 -Xlint:all -Werror -d "$BUILD/host" \
  "$ROOT/src/io/fit3agent/bridge/AgentProto.java" \
  "$ROOT/tests/TestAgentProto.java"
java -cp "$BUILD/host" TestAgentProto

if [ ! -f "$ANDROID_JAR" ] || [ ! -x "$BT/aapt2" ]; then
  echo "SKIP APK packaging: set ANDROID_SDK_ROOT (need API 33 android.jar + build-tools)"
  exit 0
fi

echo "=== 2. AAPT2 COMPILE & LINK ==="
"$BT/aapt2" compile --dir "$ROOT/res" -o "$BUILD/res-compiled/res.zip"
"$BT/aapt2" link \
  -I "$ANDROID_JAR" \
  --manifest "$ROOT/AndroidManifest.xml" \
  --java "$BUILD/gen" \
  -o "$BUILD/base.apk" \
  "$BUILD/res-compiled/res.zip"

echo "=== 3. JAVAC (ANDROID API 33) ==="
javac --release 11 -Xlint:all,-deprecation -Werror \
  -cp "$ANDROID_JAR" \
  -d "$BUILD/classes" \
  $(find "$ROOT/src" "$BUILD/gen" -name '*.java')

echo "=== 4. D8 DEX ==="
"$BT/d8" --min-api 29 --lib "$ANDROID_JAR" --output "$BUILD/dex" \
  $(find "$BUILD/classes" -name '*.class')

echo "=== 5. PACKAGE, ZIPALIGN & SIGN ==="
cp "$BUILD/base.apk" "$BUILD/unsigned.apk"
(cd "$BUILD/dex" && zip -q -j "$BUILD/unsigned.apk" classes.dex)
"$BT/zipalign" -f -p 4 "$BUILD/unsigned.apk" "$BUILD/aligned.apk"

if [ ! -f "$KS" ]; then
  keytool -genkeypair -v -keystore "$KS" -storepass "$KS_PASS" -alias "$KS_ALIAS" \
    -keypass "$KS_PASS" -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=Fit3AgentBridge,O=OpenSource,C=US" >/dev/null 2>&1
fi

"$BT/apksigner" sign --ks "$KS" --ks-pass "pass:$KS_PASS" --key-pass "pass:$KS_PASS" \
  --out "$OUT_APK" "$BUILD/aligned.apk"
"$BT/apksigner" verify --print-certs "$OUT_APK" | head -n 6
ls -lh "$OUT_APK"
sha256sum "$OUT_APK"
echo "AGENT_BRIDGE_APK_OK"
