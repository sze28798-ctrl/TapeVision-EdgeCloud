# Production Deployment Notes

This directory contains templates for a production-style deployment. The important difference from the local demo is lifecycle management, explicit service dependencies and externalized configuration.

## Services

- `tapevision-redis.service`: Redis event stream or hot cache service.
- `tapevision-minio.service`: S3-compatible evidence image object storage.
- `tapevision-mysql.service`: structured defect event index service.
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
- `tapevision-mysql.service`
- `tapevision-edge-node.service`

Review the environment file before starting services:

```bash
sudo editor /etc/tapevision/tapevision.env
```

Then start everything:

```bash
sudo systemctl start tapevision-redis tapevision-minio tapevision-mysql tapevision-edge-node
```

If you want the installer to start services immediately:

```bash
sudo ./infra/install_production_systemd.sh --start
```

The first run may pull Docker images:

- `redis:7-alpine`
- `minio/minio:RELEASE.2024-02-17T01-15-57Z`
- `mysql:8.4`

If Docker Hub is unreachable, configure a Docker registry mirror or proxy first, then retry:

```bash
sudo systemctl stop tapevision-redis tapevision-minio tapevision-mysql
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

- `MINIO_ENDPOINT`, `MINIO_ACCESS_KEY`, `MINIO_SECRET_KEY` to object storage credentials.
- `MYSQL_DSN` to the event-index database.
- `REDIS_URL` to the Redis deployment.
- `TV_PENDING_SPOOL_PATH` to a dedicated local disk path with retention policy.
- `TV_MINIO_BUCKET` to the evidence image bucket.
- `TV_DEFECT_THRESHOLD` and `TV_DEFECT_CLASS_ID` to validation-set-calibrated detection policy.
- `TV_FRAME_WIDTH`, `TV_FRAME_HEIGHT` and `TV_FRAME_FPS` to the deployed input contract.
- `TV_FRAME_POOL_CAPACITY`, `TV_INFER_QUEUE_CAPACITY` and `TV_STORAGE_QUEUE_CAPACITY` to memory and latency budgets.

By default, the C++ adapters write local replay files for buildability. For real storage clients, build with:

```bash
sudo apt-get install -y libmysqlcppconn-dev libhiredis-dev

cmake -S edge_node -B edge_node/build-sdk \
  -DTAPEVISION_USE_REAL_STORAGE_CLIENTS=ON \
  -DBUILD_SHARED_LIBS=ON \
  -DCMAKE_PREFIX_PATH=/home/WD24301037/TapeVision-EdgeCloud/third_party/aws-sdk-cpp-install \
  -DTENSORRT_ROOT=/path/to/TensorRT
cmake --build edge_node/build-sdk
```

That mode links AWS SDK for C++ S3Client, MySQL Connector/C++ and hiredis while keeping the `StorageService` flow unchanged.
On this machine, AWS SDK for C++ is installed under `third_party/aws-sdk-cpp-install`, which is ignored by git together with other `third_party/` build artifacts.

## Install systemd Units Manually

```bash
sudo cp infra/systemd/*.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable tapevision-redis tapevision-minio tapevision-mysql tapevision-edge-node
```

## Start

```bash
sudo systemctl start tapevision-redis tapevision-minio tapevision-mysql tapevision-edge-node
```

## Check

```bash
systemctl status tapevision-redis tapevision-minio tapevision-mysql tapevision-edge-node
journalctl -u tapevision-edge-node -f
```

## Stop

```bash
sudo systemctl stop tapevision-edge-node tapevision-mysql tapevision-minio tapevision-redis
```

## Uninstall Units

```bash
sudo ./infra/uninstall_production_systemd.sh
```

## Data Placement

In production, use dedicated disks and retention policies:

- Evidence images: MinIO/S3 bucket, for example `tapevision-evidence`.
- Event index: MySQL table with an idempotency key such as `event_id`.
- Notifications and hot cache: Redis stream or keyed cache entries.
- Edge failure cache: local pending spool on the edge machine.

Normal evidence images are written to MinIO/S3 and referenced from MySQL by URI. If evidence, index or Redis notification persistence fails, evidence images and metadata are temporarily stored under the local pending spool.

The retry worker removes a pending event only after MinIO, MySQL and Redis writes all succeed. Recovery is at least once rather than exactly once, so production should add stable event IDs, unique constraints or upsert semantics, and idempotent Redis publication.
