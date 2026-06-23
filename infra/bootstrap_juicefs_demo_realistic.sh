#!/usr/bin/env bash
set -euo pipefail

ENV_FILE="${1:-/etc/tapevision/tapevision.env}"
if [[ ! -f "$ENV_FILE" ]]; then
  echo "Missing env file: $ENV_FILE"
  exit 1
fi

set -a
# shellcheck disable=SC1090
source "$ENV_FILE"
set +a

: "${TV_ROOT:?TV_ROOT is required}"
: "${JUICEFS_META_URL:?JUICEFS_META_URL is required}"
: "${JUICEFS_BUCKET:?JUICEFS_BUCKET is required}"
: "${JUICEFS_ACCESS_KEY:?JUICEFS_ACCESS_KEY is required}"
: "${JUICEFS_SECRET_KEY:?JUICEFS_SECRET_KEY is required}"

JFS="$TV_ROOT/third_party/juicefs"
BUCKET_NAME="${JUICEFS_BUCKET##*/}"

http_ok() {
  local url="$1"
  if command -v curl >/dev/null 2>&1; then
    curl -fsS "$url" >/dev/null 2>&1
    return $?
  fi

  python3 - "$url" <<'PY'
import sys
import urllib.request

try:
    with urllib.request.urlopen(sys.argv[1], timeout=2) as response:
        raise SystemExit(0 if 200 <= response.status < 300 else 1)
except Exception:
    raise SystemExit(1)
PY
}

echo "Waiting for Redis..."
for _ in $(seq 1 30); do
  if docker exec tapevision-redis redis-cli ping >/dev/null 2>&1; then
    break
  fi
  sleep 1
done
docker exec tapevision-redis redis-cli ping >/dev/null

echo "Waiting for MinIO..."
for _ in $(seq 1 30); do
  if http_ok http://127.0.0.1:9000/minio/health/live; then
    break
  fi
  sleep 1
done
http_ok http://127.0.0.1:9000/minio/health/live

echo "Creating MinIO bucket: $BUCKET_NAME"
docker run --rm --network host \
  -e MC_HOST_tapevision="http://$JUICEFS_ACCESS_KEY:$JUICEFS_SECRET_KEY@127.0.0.1:9000" \
  minio/mc mb --ignore-existing "tapevision/$BUCKET_NAME"

echo "Formatting JuiceFS volume if needed..."
if ! ACCESS_KEY="$JUICEFS_ACCESS_KEY" SECRET_KEY="$JUICEFS_SECRET_KEY" "$JFS" status "$JUICEFS_META_URL" >/dev/null 2>&1; then
  ACCESS_KEY="$JUICEFS_ACCESS_KEY" SECRET_KEY="$JUICEFS_SECRET_KEY" "$JFS" format "$JUICEFS_META_URL" tapevision-prod \
    --storage s3 \
    --bucket "$JUICEFS_BUCKET" \
    --trash-days 0 \
    --no-update
fi

echo "JuiceFS backend is ready."
