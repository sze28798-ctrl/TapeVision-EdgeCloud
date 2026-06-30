# TapeVision Infra Modes

This project uses two JuiceFS modes.

## dev-local

Use this for quick local testing without external services.

- Metadata: SQLite
- JuiceFS object storage: local file directory
- Mount point: `central_cloud/mount_point`

Run:

```bash
./infra/start_juicefs_dev_local.sh
```

This proves the C++ code writes through a real FUSE-mounted JuiceFS path, but it is still single-machine infrastructure.

## demo-realistic

Use this for interview demos and architecture discussion.

- Metadata: Redis
- JuiceFS object storage: MinIO S3-compatible bucket
- Mount point: `central_cloud/mount_point`

Run:

```bash
./infra/start_demo_services.sh
./infra/start_juicefs_demo_realistic.sh
```

If `minio/mc` is not already available locally, create bucket `tapevision-juicefs` from the MinIO console:

- URL: `http://127.0.0.1:9001`
- User: `tapevision`
- Password: `tapevision123`

Then rerun:

```bash
./infra/start_juicefs_demo_realistic.sh
```

## Stop JuiceFS

```bash
./infra/stop_juicefs.sh
```

## Interview Positioning

The production-facing story should be:

- The C++ edge node writes evidence images to `TV_LAKE_PATH/evidence/`.
- The C++ edge node writes the lightweight index to `TV_LAKE_PATH/defect_db.csv`.
- JuiceFS provides the POSIX mount that makes those paths look like normal files.
- Redis stores JuiceFS metadata.
- MinIO/S3 stores JuiceFS file blocks.
- `defect_db.csv` stores `image_ref` relative paths such as `evidence/defect_frame_42.jpg`, not image bytes.

SQLite plus local file storage is only a development fallback.

## Production Template

See `PRODUCTION.md` for the systemd-based deployment template and `install_production_systemd.sh` for a sudo installer. The C++ binary reads runtime settings from environment variables such as:

- `TV_VIDEO_PATH`
- `TV_ENGINE_PATH`
- `TV_LAKE_PATH`
- `TV_LOOP_VIDEO`

This lets production switch paths and service addresses without recompiling.
