# Production Deployment Notes

This directory contains templates for a production-style deployment. The important difference from the local demo is lifecycle management and externalized configuration.

## Services

- `tapevision-seaweed.service`: edge hot object store for evidence images.
- `tapevision-juicefs.service`: shared POSIX mount for indexes, logs and configuration.
- `tapevision-edge-node.service`: TensorRT inference pipeline.

## One-command Install on This Machine

Run from the repository root:

```bash
sudo ./infra/install_production_systemd.sh
```

This installs:

- `/etc/tapevision/tapevision.env`
- `tapevision-redis.service`
- `tapevision-minio.service`
- `tapevision-seaweed.service`
- `tapevision-juicefs.service`
- `tapevision-edge-node.service`

Review the environment file before starting services:

```bash
sudo editor /etc/tapevision/tapevision.env
```

Then start everything:

```bash
sudo systemctl start tapevision-redis tapevision-minio
sudo ./infra/bootstrap_juicefs_demo_realistic.sh /etc/tapevision/tapevision.env
sudo systemctl start tapevision-seaweed tapevision-juicefs tapevision-edge-node
```

If you want the installer to start services immediately:

```bash
sudo ./infra/install_production_systemd.sh --start
```

The first run may pull Docker images:

- `redis:7-alpine`
- `minio/minio:RELEASE.2024-02-17T01-15-57Z`
- `minio/mc`

If Docker Hub is unreachable, configure a Docker registry mirror or proxy first, then retry:

```bash
sudo systemctl stop tapevision-redis tapevision-minio
sudo ./infra/configure_docker_registry_mirror.sh https://YOUR_REGISTRY_MIRROR
./infra/pull_production_images.sh
sudo ./infra/install_production_systemd.sh --start
```

Use a mirror from your company, school or cloud vendor. Avoid relying on random public mirrors for a long-lived deployment.

## Configure Manually

Create a config directory and copy the example environment:

```bash
sudo mkdir -p /etc/tapevision
sudo cp infra/production.env.example /etc/tapevision/tapevision.env
sudo editor /etc/tapevision/tapevision.env
```

For a realistic deployment, set:

- `JUICEFS_META_URL` to Redis/Sentinel/Cluster.
- `JUICEFS_BUCKET` to MinIO/S3.
- `JUICEFS_ACCESS_KEY` and `JUICEFS_SECRET_KEY` to object storage credentials.
- `TV_SEAWEED_DATA_DIR` to a dedicated data disk, not the source tree.
- `TV_DEFECT_THRESHOLD` and `TV_DEFECT_CLASS_ID` to validation-set-calibrated detection policy.
- `TV_FRAME_WIDTH`, `TV_FRAME_HEIGHT` and `TV_FRAME_FPS` to the deployed input contract.
- `TV_FRAME_POOL_CAPACITY`, `TV_INFER_QUEUE_CAPACITY` and `TV_STORAGE_QUEUE_CAPACITY` to memory and latency budgets.

The local SQLite/file JuiceFS mode remains useful for development, but it is not the production story.

## Install systemd Units Manually

```bash
sudo cp infra/systemd/*.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable tapevision-redis tapevision-minio tapevision-seaweed tapevision-juicefs tapevision-edge-node
```

## Start

```bash
sudo systemctl start tapevision-redis tapevision-minio
sudo ./infra/bootstrap_juicefs_demo_realistic.sh /etc/tapevision/tapevision.env
sudo systemctl start tapevision-seaweed tapevision-juicefs tapevision-edge-node
```

## Check

```bash
systemctl status tapevision-redis tapevision-minio tapevision-seaweed tapevision-juicefs tapevision-edge-node
journalctl -u tapevision-edge-node -f
mountpoint /home/WD24301037/TapeVision-EdgeCloud/central_cloud/mount_point
curl -sS http://127.0.0.1:9333/dir/status | head
```

## Stop

```bash
sudo systemctl stop tapevision-edge-node tapevision-juicefs tapevision-seaweed tapevision-minio tapevision-redis
```

## Uninstall Units

```bash
sudo ./infra/uninstall_production_systemd.sh
```

## Data Placement

In production, use dedicated disks and retention policies:

- SeaweedFS hot data: `/data/tapevision/seaweedfs`
- JuiceFS mount: `/mnt/tapevision-lake`
- JuiceFS metadata: Redis
- JuiceFS data blocks: MinIO/S3

Normal evidence images are stored in SeaweedFS, while `defect_db.csv` is written under `TV_LAKE_PATH`. If upload or CSV persistence fails, evidence images and metadata are temporarily stored under `${TV_LAKE_PATH}/pending_defects/`; this is JuiceFS-backed when the path is mounted and a local fallback otherwise.

The retry worker removes a pending event only after both the object upload and CSV write succeed. Recovery is at least once rather than exactly once, so failures around upload, CSV append or cleanup can produce duplicate objects or event rows.
