#!/bin/sh
# Xiaomi AI Speaker (S12A / LX06) - One-Click Dual-Engine Client Installer
set -e

TARGET_DIR="/data/gemini"
mkdir -p "$TARGET_DIR"

echo "Installing Xiaomi AI Speaker Dual-Engine Client (Gemini + Doubao) to $TARGET_DIR..."
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
cp -f "$SCRIPT_DIR/bridge" "$SCRIPT_DIR/doubao_client" "$SCRIPT_DIR/client.conf" "$SCRIPT_DIR/service.sh" "$TARGET_DIR/"
if [ -f /data/etc/diracmobile.config ] && [ -f "$SCRIPT_DIR/libdirac_fix.so" ]; then
    cp -f "$SCRIPT_DIR/libdirac_fix.so" "$TARGET_DIR/"
fi
chmod +x "$TARGET_DIR/bridge" "$TARGET_DIR/doubao_client" "$TARGET_DIR/service.sh"

# Enable persistent autostart and SSH
"$TARGET_DIR/service.sh" enable-autostart

echo "Starting Dual-Engine Bridge service..."
"$TARGET_DIR/service.sh" restart

echo "Installation completed successfully! Current status:"
"$TARGET_DIR/service.sh" status
