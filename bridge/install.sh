#!/bin/sh
# Xiaomi AI Speaker (S12A / LX06) - One-Click Client Installer
set -e

TARGET_DIR="/data/gemini"
mkdir -p "$TARGET_DIR"

echo "Installing Xiaomi AI Speaker Gemini Live Client to $TARGET_DIR..."
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
cp -f "$SCRIPT_DIR/bridge" "$SCRIPT_DIR/client.conf" "$SCRIPT_DIR/libdirac_fix.so" "$SCRIPT_DIR/service.sh" "$TARGET_DIR/"
chmod +x "$TARGET_DIR/bridge" "$TARGET_DIR/service.sh"

# Enable persistent autostart and SSH
"$TARGET_DIR/service.sh" enable-autostart

# Create local backup
cp -r "$TARGET_DIR" "/data/gemini.backup"

echo "Starting Gemini Bridge service..."
"$TARGET_DIR/service.sh" restart

echo "Installation completed successfully! Current status:"
"$TARGET_DIR/service.sh" status
