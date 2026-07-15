# TapeVision Infra

This directory provides a local demo stack and production-style systemd templates for the storage path used by the edge node.

## Storage Roles

The edge node separates storage by responsibility:

- MinIO/S3 stores evidence images.
- MySQL stores structured defect event indexes.
- Redis stores event notifications or hot cache entries.
- Local pending spool stores failed evidence tasks until retry succeeds.

The default C++ adapters are dependency-light replay implementations so the project can build without linking SDKs:

- MinIO writes are represented as S3-shaped files under `TV_MINIO_OBJECT_ROOT/TV_MINIO_BUCKET`.
- MySQL writes are represented as SQL replay lines under `TV_MYSQL_EVENT_LOG_PATH`.
- Redis writes are represented as stream command replay lines under `TV_REDIS_EVENT_LOG_PATH`.

For real clients, configure CMake with `-DTAPEVISION_USE_REAL_STORAGE_CLIENTS=ON`. That mode compiles `storage_backends_sdk.cpp` and uses:

- AWS SDK for C++ S3Client against MinIO/S3.
- MySQL Connector/C++ with `INSERT ... ON DUPLICATE KEY UPDATE`.
- hiredis with Redis `XADD`.

The edge pipeline code still calls the same storage interfaces.

## Local Demo Services

Run:

```bash
./infra/start_demo_services.sh
```

This starts Redis, MinIO and MySQL with Docker Compose.

Useful defaults:

- MinIO console: `http://127.0.0.1:9001`
- MinIO user: `tapevision`
- MinIO password: `tapevision123`
- MySQL DSN: `mysql://tapevision:tapevision123@127.0.0.1:3306/tapevision`
- Redis URL: `redis://127.0.0.1:6379/0`

Then run the edge binary:

```bash
./edge_node/build/tapevision_edge_node
```

## Runtime Environment

The C++ binary reads runtime settings from environment variables such as:

- `TV_VIDEO_PATH`
- `TV_ENGINE_PATH`
- `TV_PENDING_SPOOL_PATH`
- `TV_MINIO_OBJECT_ROOT`
- `TV_MINIO_BUCKET`
- `TV_MYSQL_EVENT_LOG_PATH`
- `TV_REDIS_EVENT_LOG_PATH`
- `MINIO_ENDPOINT`
- `MINIO_ACCESS_KEY`
- `MINIO_SECRET_KEY`
- `MYSQL_DSN`
- `REDIS_URL`
- `TV_LOOP_VIDEO`

See `production.env.example` for a complete template.

## Production Template

See `PRODUCTION.md` for the systemd-based deployment template and `install_production_systemd.sh` for a sudo installer.
