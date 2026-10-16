#!/bin/bash
set -euo pipefail

BACKUP_DIR="/root/work/agy-rea-mibox/backup"
mkdir -p "$BACKUP_DIR"

SSH_CMD="ssh -T -o StrictHostKeyChecking=no -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@192.168.123.76"

TARGET_BOOT1="$BACKUP_DIR/factory_1.76.54_boot1.img"
TARGET_SYS1="$BACKUP_DIR/factory_1.76.54_system1.squashfs"

EXPECTED_BOOT1_MD5="586083171abb89721fb47e84f85ad83e"
EXPECTED_SYS1_MD5="39858ce0e8e6980ef9c38bf69b96c7ad"

BOOT1_SIZE=4907008
SYS1_SIZE=31534531

echo "[$(date '+%Y-%m-%d %H:%M:%S')] [1/4] Checking boot1..."
if [ -f "$TARGET_BOOT1" ] && [ "$(stat -c%s "$TARGET_BOOT1" 2>/dev/null || echo 0)" -eq "$BOOT1_SIZE" ]; then
    BOOT1_MD5=$(md5sum "$TARGET_BOOT1" | awk '{print $1}')
    if [ "$BOOT1_MD5" = "$EXPECTED_BOOT1_MD5" ]; then
        echo "boot1 already downloaded and verified! MD5: $BOOT1_MD5"
    else
        echo "boot1 checksum mismatch, redownloading..."
        $SSH_CMD "head -c $BOOT1_SIZE /dev/mtd3" > "$TARGET_BOOT1"
    fi
else
    echo "Downloading boot1 (4.68 MB)..."
    $SSH_CMD "head -c $BOOT1_SIZE /dev/mtd3" > "$TARGET_BOOT1"
fi

echo "[$(date '+%Y-%m-%d %H:%M:%S')] [2/4] Verifying boot1 checksum..."
BOOT1_MD5=$(md5sum "$TARGET_BOOT1" | awk '{print $1}')
if [ "$BOOT1_MD5" != "$EXPECTED_BOOT1_MD5" ]; then
    echo "ERROR: boot1 MD5 mismatch ($BOOT1_MD5 != $EXPECTED_BOOT1_MD5)"
    exit 1
fi
echo "boot1 verified successfully: $BOOT1_MD5"

echo "[$(date '+%Y-%m-%d %H:%M:%S')] [3/4] Downloading system1 (30.07 MB / $SYS1_SIZE bytes)..."
$SSH_CMD "head -c $SYS1_SIZE /dev/mtdblock5" > "$TARGET_SYS1"

echo "[$(date '+%Y-%m-%d %H:%M:%S')] [4/4] Verifying system1 checksum..."
SYS1_MD5=$(md5sum "$TARGET_SYS1" | awk '{print $1}')
if [ "$SYS1_MD5" != "$EXPECTED_SYS1_MD5" ]; then
    echo "ERROR: system1 MD5 mismatch ($SYS1_MD5 != $EXPECTED_SYS1_MD5)"
    exit 1
fi
echo "system1 verified successfully: $SYS1_MD5"

cat <<EOF > "$BACKUP_DIR/factory_1.76.54_checksums.md5"
$EXPECTED_BOOT1_MD5  factory_1.76.54_boot1.img
$EXPECTED_SYS1_MD5  factory_1.76.54_system1.squashfs
EOF

echo "[$(date '+%Y-%m-%d %H:%M:%S')] All factory firmware components successfully extracted and verified!"
