# TapeVision EdgeCloud

TapeVision EdgeCloud is a reproduction of an internship project for electronic component packaging material defect inspection. The original 2024 internship scenario covered paper tape, adhesive tape, plastic carrier tape and release film; this repository focuses the explainable implementation on the paper-tape edge inspection path.

The original production data and camera environment are not included. The current edge node reads frames from a video file to simulate a continuous industrial image stream, then runs the same kind of downstream pipeline expected in an edge deployment: TensorRT inference, defect filtering, evidence image upload and lightweight event indexing.

## Interview Scope

Use this positioning in interviews:

- **Real internship context:** external defect inspection for electronic component packaging materials.
- **Personal focus:** paper tape defect inspection and edge-side inference workflow.
- **Repository scope:** a personal reproduction of the engineering pipeline, not a dump of company data or production code.
- **Current input source:** video frames used to simulate camera frames because the original data is unavailable.

## Architecture

```mermaid
flowchart LR
    A[Video frame source<br/>camera simulation] --> B[Frame pool<br/>ObjectPoolBuffer]
    B --> C[Inference queue<br/>drop-oldest backpressure]
    C --> D[TensorRT YOLOv8 detector]
    D --> E{Defect?}
    E -- no --> F[Metrics only]
    E -- yes --> G[Storage queue]
    G --> H[Draw evidence overlay]
    H --> I[SeaweedFS hot object store]
    I --> J[defect_db.csv in JuiceFS mount]
```

## Key Modules

- `edge_node/main_app.cpp`: orchestration for capture, inference, storage threads, queues, metrics and graceful shutdown.
- `edge_node/app_config.hpp` / `edge_node/app_config.cpp`: environment-driven runtime configuration.
- `edge_node/event_logger.hpp` / `edge_node/event_logger.cpp`: timestamp generation, mount-point detection and defect event CSV writing.
- `edge_node/object_pool_buffer.hpp`: fixed-capacity frame object pool to reduce large `cv::Mat` allocation churn.
- `edge_node/pipeline_runtime.hpp`: tested threshold, frame-validation, pacing and bounded-queue policies used by the pipeline.
- `edge_node/stream_uploader.cpp`: asynchronous SeaweedFS upload worker.
- `edge_node/watchdog_handler.cpp`: thread liveness monitoring.
- `infra/`: local and production-style service scripts for JuiceFS, Redis, MinIO and SeaweedFS.

## Runtime Data Flow

1. The capture thread reads video frames, converts them to BGR and resizes them to the configured frame geometry (`1920x1080` by default).
2. Frames are acquired from a fixed object pool and submitted to a bounded inference queue.
3. When inference falls behind, the queue drops the oldest pending frame to keep latency bounded.
4. The inference thread runs a TensorRT YOLOv8 engine and filters detections by the configured confidence threshold and optional defect class.
5. Defect frames are sent to the storage thread; normal frames only update metrics.
6. The storage thread draws detection overlays, uploads evidence images to SeaweedFS and writes a lightweight event row to `defect_db.csv`.
7. If SeaweedFS is unavailable, the evidence image and metadata are persisted under `pending_defects/` for retry.
8. A retry thread periodically backfills pending events and removes local pending files after successful upload.
9. JuiceFS is used as the POSIX-style shared mount for logs and indexes; image bytes remain in SeaweedFS after upload.

## Build and Test

From the repository root:

```bash
cmake --build edge_node/build
./edge_node/build/tapevision_edge_node_tests
```

The test target covers configuration, event logging, pending-event persistence and the runtime threshold, frame-validation, pacing and queue-policy helpers. The full edge node binary requires the configured TensorRT engine, CUDA runtime, OpenCV and local storage services.

## Run Locally

Development-only JuiceFS mode:

```bash
./infra/start_juicefs_dev_local.sh
```

More realistic demo mode with Redis and MinIO:

```bash
./infra/start_demo_services.sh
./infra/start_juicefs_demo_realistic.sh
```

Then run the edge binary:

```bash
./edge_node/build/tapevision_edge_node
```

Runtime environment variables:

| Variable | Purpose | Default |
| --- | --- | --- |
| `TV_VIDEO_PATH` | Input video used to simulate the camera stream | Sample video path from `app_config.cpp` |
| `TV_ENGINE_PATH` | Serialized TensorRT engine | YOLOv8 engine path from `app_config.cpp` |
| `TV_LAKE_PATH` | JuiceFS mount or local fallback path | `central_cloud/mount_point` path from `app_config.cpp` |
| `TV_SEAWEED_MASTER_HOST` | SeaweedFS master host | `127.0.0.1` |
| `TV_SEAWEED_MASTER_PORT` | SeaweedFS master port | `9333` |
| `TV_LOOP_VIDEO` | Rewind the video at end of stream | `false` |
| `TV_DEFECT_THRESHOLD` | Confidence cutoff; only greater values pass | `0.80` |
| `TV_DEFECT_CLASS_ID` | Defect class filter; `-1` accepts every class | `-1` |
| `TV_FRAME_WIDTH` | Normalized frame width | `1920` |
| `TV_FRAME_HEIGHT` | Normalized frame height | `1080` |
| `TV_FRAME_FPS` | Capture-loop pacing target | `30` |
| `TV_FRAME_POOL_CAPACITY` | Eager frame-pool capacity | `16` |
| `TV_INFER_QUEUE_CAPACITY` | Bounded inference queue capacity | `4` |
| `TV_STORAGE_QUEUE_CAPACITY` | Bounded storage queue capacity | `8` |

The threshold and class filter are configurable demonstration defaults, not calibrated production policy. A deployment still needs validation-set calibration against its false-negative, false-positive and review-cost targets. Detection confidence must be strictly greater than `TV_DEFECT_THRESHOLD`.

## Evidence and Reproduction Notes

This repository is a personal reproduction, not a copy of company data or production code. Use these docs for interview preparation and technical review:

- [Reproduction notes](docs/reproduction-notes.md)
- [Architecture](docs/architecture.md)
- [Interview Q&A](docs/interview-qa.md)
- [Improvement roadmap](docs/improvement-roadmap.md)

## Known Gaps

- The repository does not include the original internship dataset.
- The video input is a simulation of the production camera stream.
- The confidence threshold and defect class policy are demo defaults and need validation-set calibration for production.
- Failed SeaweedFS uploads are persisted locally and retried, but production still needs retention limits, alerting and richer retry policy controls.
- `defect_db.csv` is a lightweight reproduction index, not a high-concurrency production database.
- The TensorRT inference path currently uses batch-style APIs with one frame per inference call.
