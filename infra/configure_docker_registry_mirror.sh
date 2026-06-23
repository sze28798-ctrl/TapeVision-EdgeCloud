#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "Run as root: sudo $0 <registry-mirror-url>"
  echo "Example: sudo $0 https://your-registry-mirror.example.com"
  exit 1
fi

MIRROR="${1:-}"
if [[ -z "$MIRROR" ]]; then
  echo "Usage: sudo $0 <registry-mirror-url>"
  exit 1
fi

DAEMON_JSON="/etc/docker/daemon.json"
BACKUP="/etc/docker/daemon.json.bak.$(date +%Y%m%d_%H%M%S)"

mkdir -p /etc/docker
if [[ -f "$DAEMON_JSON" ]]; then
  cp "$DAEMON_JSON" "$BACKUP"
  echo "Backed up $DAEMON_JSON to $BACKUP"
else
  echo "{}" > "$DAEMON_JSON"
  cp "$DAEMON_JSON" "$BACKUP"
fi

python3 - "$DAEMON_JSON" "$MIRROR" <<'PY'
import json
import sys

path, mirror = sys.argv[1], sys.argv[2]
with open(path, "r", encoding="utf-8") as f:
    data = json.load(f)

mirrors = data.get("registry-mirrors", [])
if mirror not in mirrors:
    mirrors.insert(0, mirror)
data["registry-mirrors"] = mirrors

with open(path, "w", encoding="utf-8") as f:
    json.dump(data, f, indent=4)
    f.write("\n")
PY

systemctl daemon-reload
systemctl restart docker

echo "Docker registry mirrors:"
docker info 2>/dev/null | sed -n '/Registry Mirrors:/,/Live Restore Enabled:/p'
