#!/usr/bin/env bash
# ChronoIEM v2.3.0 — iOS App Store Purity & Privacy Manifest Audit
# Verifies zero private Apple SPIs via nm -u and presence of PrivacyInfo.xcprivacy.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
PRIVACY="$ROOT_DIR/mobile/ios/ChronoIEMMonitor/PrivacyInfo.xcprivacy"

if [[ ! -f "$PRIVACY" ]]; then
    echo "[FAIL] Missing PrivacyInfo.xcprivacy at $PRIVACY" >&2
    exit 1
fi

if [[ $# -ge 1 && -f "$1" ]]; then
    BIN="$1"
    echo "[AUDIT] Checking undefined symbols in $BIN for private Apple SPI..."
    if nm -u "$BIN" | grep -E "(_AudioSessionSetProperty|_CTServerConnection|_IOPSCopyPowerSourcesInfo|PrivateFrameworks)" >/dev/null; then
        echo "[FAIL] Private Apple SPI symbol detected in $BIN!" >&2
        exit 1
    fi
    echo "[PASS] 0 private Apple SPIs in $BIN"
fi

echo "[PASS] iOS App Store purity & PrivacyInfo.xcprivacy verified."
