#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
COMPOSE_FILE="$ROOT_DIR/infra/docker-compose.yml"

mkdir -p "$ROOT_DIR/central_cloud/demo_data/redis" "$ROOT_DIR/central_cloud/demo_data/minio"

if docker compose version >/dev/null 2>&1; then
  docker compose -f "$COMPOSE_FILE" up -d
elif command -v docker-compose >/dev/null 2>&1; then
  docker-compose -f "$COMPOSE_FILE" up -d
else
  echo "Neither 'docker compose' nor 'docker-compose' is installed."
  echo "Install Docker Compose, then rerun this script."
  exit 1
fi

echo "Waiting for Redis and MinIO..."
for _ in $(seq 1 30); do
  if docker exec tapevision-redis redis-cli ping >/dev/null 2>&1 &&
     curl -fsS http://127.0.0.1:9000/minio/health/live >/dev/null 2>&1; then
    echo "Redis and MinIO are ready."
    exit 0
  fi
  sleep 1
done

echo "Timed out waiting for Redis/MinIO."
exit 1
