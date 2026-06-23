#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JFS="$ROOT_DIR/third_party/juicefs"
MOUNT_POINT="$ROOT_DIR/central_cloud/mount_point"
META_DB="$ROOT_DIR/central_cloud/juicefs_meta/tapevision-local.db"
META_URL="sqlite3://$META_DB"
OBJECT_DIR="$ROOT_DIR/third_party/juicefs_objects"
LOG_FILE="$ROOT_DIR/central_cloud/juicefs_meta/juicefs-local.log"

mkdir -p "$ROOT_DIR/central_cloud/juicefs_meta" "$OBJECT_DIR" "$MOUNT_POINT"

if mountpoint -q "$MOUNT_POINT"; then
  echo "JuiceFS is already mounted at $MOUNT_POINT"
  exit 0
fi

if [[ -f "$MOUNT_POINT/defect_db.csv" ]]; then
  mkdir -p "$ROOT_DIR/central_cloud/backup"
  cp -n "$MOUNT_POINT/defect_db.csv" "$ROOT_DIR/central_cloud/backup/defect_db_before_juicefs.csv"
fi

if ! "$JFS" status "$META_URL" >/dev/null 2>&1; then
  "$JFS" format "$META_URL" tapevision-local \
    --storage file \
    --bucket "$OBJECT_DIR" \
    --trash-days 0 \
    --no-update
fi

"$JFS" mount "$META_URL" "$MOUNT_POINT" \
  -d \
  -o nonempty \
  --no-usage-report \
  --log "$LOG_FILE"

mountpoint "$MOUNT_POINT"
echo "Mounted dev-local JuiceFS at $MOUNT_POINT"
