#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
COMPOSE_FILE="$ROOT_DIR/infra/docker-compose.yml"

mkdir -p "$ROOT_DIR/central_cloud/demo_data/redis" \
         "$ROOT_DIR/central_cloud/demo_data/minio" \
         "$ROOT_DIR/central_cloud/demo_data/mysql"

if docker compose version >/dev/null 2>&1; then
  docker compose -f "$COMPOSE_FILE" up -d
elif command -v docker-compose >/dev/null 2>&1; then
  docker-compose -f "$COMPOSE_FILE" up -d
else
  echo "Neither 'docker compose' nor 'docker-compose' is installed."
  echo "Install Docker Compose, then rerun this script."
  exit 1
fi

echo "Waiting for Redis, MinIO and MySQL..."
for _ in $(seq 1 60); do
  if docker exec tapevision-redis redis-cli ping >/dev/null 2>&1 &&
     curl -fsS http://127.0.0.1:9000/minio/health/live >/dev/null 2>&1 &&
     docker exec tapevision-mysql mysqladmin ping -utapevision -ptapevision123 --silent >/dev/null 2>&1; then
    echo "Redis, MinIO and MySQL are ready."
    exit 0
  fi
  sleep 1
done

echo "Timed out waiting for Redis/MinIO/MySQL."
exit 1
