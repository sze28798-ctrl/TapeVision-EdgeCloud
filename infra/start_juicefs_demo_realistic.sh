#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JFS="$ROOT_DIR/third_party/juicefs"
MOUNT_POINT="$ROOT_DIR/central_cloud/mount_point"
LOG_FILE="$ROOT_DIR/central_cloud/juicefs_meta/juicefs-demo.log"
META_URL="${JUICEFS_META_URL:-redis://127.0.0.1:6379/1}"
BUCKET="${JUICEFS_BUCKET:-http://127.0.0.1:9000/tapevision-juicefs}"
ACCESS_KEY="${JUICEFS_ACCESS_KEY:-tapevision}"
SECRET_KEY="${JUICEFS_SECRET_KEY:-tapevision123}"

mkdir -p "$ROOT_DIR/central_cloud/juicefs_meta" "$MOUNT_POINT"

if mountpoint -q "$MOUNT_POINT"; then
  echo "JuiceFS is already mounted at $MOUNT_POINT"
  exit 0
fi

if [[ -f "$MOUNT_POINT/defect_db.csv" ]]; then
  mkdir -p "$ROOT_DIR/central_cloud/backup"
  cp -n "$MOUNT_POINT/defect_db.csv" "$ROOT_DIR/central_cloud/backup/defect_db_before_juicefs.csv"
fi

if ! curl -fsS http://127.0.0.1:9000/minio/health/live >/dev/null 2>&1; then
  echo "MinIO is not reachable at http://127.0.0.1:9000."
  echo "Run ./infra/start_demo_services.sh first."
  exit 1
fi

if ! docker exec tapevision-redis redis-cli ping >/dev/null 2>&1; then
  echo "Redis container tapevision-redis is not reachable."
  echo "Run ./infra/start_demo_services.sh first."
  exit 1
fi

if docker image inspect minio/mc >/dev/null 2>&1; then
  docker run --rm --network host \
    -e MC_HOST_tapevision="http://$ACCESS_KEY:$SECRET_KEY@127.0.0.1:9000" \
    minio/mc mb --ignore-existing tapevision/tapevision-juicefs
else
  echo "MinIO client image 'minio/mc' is not available locally."
  echo "Create bucket 'tapevision-juicefs' in MinIO console http://127.0.0.1:9001, then rerun."
  exit 1
fi

if ! ACCESS_KEY="$ACCESS_KEY" SECRET_KEY="$SECRET_KEY" "$JFS" status "$META_URL" >/dev/null 2>&1; then
  ACCESS_KEY="$ACCESS_KEY" SECRET_KEY="$SECRET_KEY" "$JFS" format "$META_URL" tapevision-demo \
    --storage s3 \
    --bucket "$BUCKET" \
    --trash-days 0 \
    --no-update
fi

ACCESS_KEY="$ACCESS_KEY" SECRET_KEY="$SECRET_KEY" "$JFS" mount "$META_URL" "$MOUNT_POINT" \
  -d \
  -o nonempty \
  --no-usage-report \
  --log "$LOG_FILE"

mountpoint "$MOUNT_POINT"
echo "Mounted demo-realistic JuiceFS at $MOUNT_POINT"
