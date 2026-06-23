#!/usr/bin/env bash
set -euo pipefail

docker pull redis:7-alpine
docker pull minio/minio:RELEASE.2024-02-17T01-15-57Z
docker pull minio/mc

docker images --format '{{.Repository}}:{{.Tag}}' | sort | grep -E '^(redis:7-alpine|minio/minio:RELEASE.2024-02-17T01-15-57Z|minio/mc:)'
