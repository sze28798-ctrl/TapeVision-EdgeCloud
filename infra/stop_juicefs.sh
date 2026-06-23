#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JFS="$ROOT_DIR/third_party/juicefs"
MOUNT_POINT="${1:-$ROOT_DIR/central_cloud/mount_point}"

if mountpoint -q "$MOUNT_POINT"; then
  "$JFS" umount "$MOUNT_POINT"
  echo "Unmounted $MOUNT_POINT"
else
  echo "$MOUNT_POINT is not mounted"
fi
