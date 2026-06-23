#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "Run as root: sudo $0 [--start]"
  exit 1
fi

START_SERVICES=false
if [[ "${1:-}" == "--start" ]]; then
  START_SERVICES=true
fi

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTALL_USER="${SUDO_USER:-WD24301037}"
INSTALL_GROUP="$(id -gn "$INSTALL_USER")"

mkdir -p /etc/tapevision

if [[ ! -f /etc/tapevision/tapevision.env ]]; then
  cp "$ROOT_DIR/infra/production.env.example" /etc/tapevision/tapevision.env
  chown root:root /etc/tapevision/tapevision.env
  chmod 0640 /etc/tapevision/tapevision.env
  echo "Created /etc/tapevision/tapevision.env"
else
  echo "Keeping existing /etc/tapevision/tapevision.env"
fi

cp "$ROOT_DIR"/infra/systemd/*.service /etc/systemd/system/
sed -i "s/User=WD24301037/User=$INSTALL_USER/g; s/Group=WD24301037/Group=$INSTALL_GROUP/g" /etc/systemd/system/tapevision-*.service

chmod +x "$ROOT_DIR"/infra/*.sh
systemctl daemon-reload

systemctl enable tapevision-redis tapevision-minio tapevision-seaweed tapevision-juicefs tapevision-edge-node

echo "Installed TapeVision systemd units."
echo "Review /etc/tapevision/tapevision.env before starting services."

if [[ "$START_SERVICES" == "true" ]]; then
  echo "Pulling required Docker images..."
  if ! docker image inspect redis:7-alpine >/dev/null 2>&1; then
    docker pull redis:7-alpine
  fi
  if ! docker image inspect minio/minio:RELEASE.2024-02-17T01-15-57Z >/dev/null 2>&1; then
    docker pull minio/minio:RELEASE.2024-02-17T01-15-57Z
  fi
  if ! docker image inspect minio/mc:latest >/dev/null 2>&1; then
    docker pull minio/mc
  fi

  systemctl start tapevision-redis tapevision-minio
  "$ROOT_DIR/infra/bootstrap_juicefs_demo_realistic.sh" /etc/tapevision/tapevision.env
  systemctl start tapevision-seaweed
  systemctl start tapevision-juicefs
  systemctl start tapevision-edge-node
  systemctl status --no-pager tapevision-redis tapevision-minio tapevision-seaweed tapevision-juicefs tapevision-edge-node
fi
