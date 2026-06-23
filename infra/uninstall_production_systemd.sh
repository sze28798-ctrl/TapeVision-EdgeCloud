#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "Run as root: sudo $0"
  exit 1
fi

systemctl stop tapevision-edge-node tapevision-juicefs tapevision-seaweed tapevision-minio tapevision-redis 2>/dev/null || true
systemctl disable tapevision-edge-node tapevision-juicefs tapevision-seaweed tapevision-minio tapevision-redis 2>/dev/null || true
rm -f /etc/systemd/system/tapevision-edge-node.service \
      /etc/systemd/system/tapevision-juicefs.service \
      /etc/systemd/system/tapevision-seaweed.service \
      /etc/systemd/system/tapevision-minio.service \
      /etc/systemd/system/tapevision-redis.service
systemctl daemon-reload
echo "Removed TapeVision systemd units. /etc/tapevision/tapevision.env was left in place."
