# TapeVision EdgeCloud

TapeVision EdgeCloud is a reproduction of an internship project for electronic component packaging material defect inspection. The original 2024 internship scenario covered paper tape, adhesive tape, plastic carrier tape and release film; this repository focuses the explainable implementation on the paper-tape edge inspection path.

The original production data and camera environment are not included. The current edge node reads frames from a video file to simulate a continuous industrial image stream, then runs the same kind of downstream pipeline expected in an edge deployment: TensorRT inference, defect filtering, evidence image persistence and lightweight event indexing.

## Interview Scope

Use this positioning in interviews:

- **Real internship context:** external defect inspection for electronic component packaging materials.
- **Personal focus:** paper tape defect inspection and edge-side inference workflow.
- **Repository scope:** a personal reproduction of the engineering pipeline, not a dump of company data or production code.
- **Current input source:** video frames used to simulate camera frames because the original data is unavailable.

## Architecture

```mermaid
flowchart LR
    A[frame_source<br/>video camera simulation] --> B[frame_preprocessor<br/>BGR + size contract]
    B --> C[Frame pool<br/>ObjectPoolBuffer]
    C --> D[Inference queue<br/>drop-oldest backpressure]
    D --> E[trt_detector<br/>TensorRT YOLOv8]
    E --> F[defect_filter<br/>threshold + class policy]
    F -- normal --> G[Metrics only]
    F -- defect --> H[storage_service<br/>overlay + durable write]
    H --> I[evidence/ under TV_LAKE_PATH]
    I --> J[defect_db.csv under TV_LAKE_PATH]
    J --> M[JuiceFS<br/>Redis metadata + MinIO object blocks]
    H --> K[pending recovery<br/>pending_defects under TV_LAKE_PATH]
    K --> H
```

## Key Modules

- `edge_node/main_app.cpp`: small program entry; loads config, installs signal handling and runs `PipelineApp`.
- `edge_node/pipeline_app.hpp` / `edge_node/pipeline_app.cpp`: owns queues, object pool, worker threads, watchdog, metrics and graceful shutdown.
- `edge_node/frame_source.hpp` / `edge_node/frame_source.cpp`: video-backed frame source used to simulate camera input.
- `edge_node/frame_preprocessor.hpp` / `edge_node/frame_preprocessor.cpp`: normalizes frames to the configured BGR size contract.
- `edge_node/trt_detector.hpp` / `edge_node/trt_detector.cpp`: TensorRT/CUDA/YOLOv8 detector wrapper.
- `edge_node/defect_filter.hpp` / `edge_node/defect_filter.cpp`: strict threshold and optional class filtering policy.
- `edge_node/storage_service.hpp` / `edge_node/storage_service.cpp`: draws overlays, writes evidence, appends CSV rows and falls back to pending storage.
- `edge_node/app_config.hpp` / `edge_node/app_config.cpp`: environment-driven runtime configuration.
- `edge_node/event_logger.hpp` / `edge_node/event_logger.cpp`: timestamp generation, mount-point detection and defect event CSV writing.
- `edge_node/evidence_store.hpp` / `edge_node/evidence_store.cpp`: writes evidence images under `TV_LAKE_PATH/evidence/`.
- `edge_node/object_pool_buffer.hpp`: fixed-capacity frame object pool to reduce large `cv::Mat` allocation churn.
- `edge_node/pipeline_runtime.hpp`: tested threshold, frame-validation, pacing and bounded-queue policies used by the pipeline.
- `edge_node/pending_defect_store.hpp` / `edge_node/pending_defect_store.cpp`: stores failed evidence events under `TV_LAKE_PATH/pending_defects/` for retry.
- `edge_node/watchdog_handler.cpp`: thread liveness monitoring.
- `infra/`: local and production-style service scripts for JuiceFS, Redis and MinIO.

## Runtime Data Flow

1. `frame_source` reads video frames to simulate camera input.
2. `frame_preprocessor` converts frames to BGR and resizes them to the configured geometry (`1920x1080` by default).
3. Frames are acquired from a fixed object pool and submitted to a bounded inference queue.
4. When inference falls behind, the queue drops the oldest pending frame to keep latency bounded.
5. `trt_detector` runs the TensorRT YOLOv8 engine.
6. `defect_filter` applies the configured confidence threshold and optional defect class.
7. Defect frames are sent to the storage thread; normal frames only update metrics.
8. `storage_service` draws detection overlays, writes the evidence image to `${TV_LAKE_PATH}/evidence/`, then appends a lightweight event row to `defect_db.csv`.
9. If evidence or event-log persistence fails, the evidence image and metadata are persisted under `${TV_LAKE_PATH}/pending_defects/`.
10. A retry thread backfills pending events and removes pending files only after both the evidence image and CSV row are written.
11. Recovery is at least once: a retry after a write or cleanup boundary can create duplicate evidence images or CSV rows.

## Build and Test

CPU-only tests require a C++14 compiler, CMake, OpenCV and pthreads, but not CUDA, TensorRT or the Git submodules. From a fresh clone:

```bash
cmake -S edge_node -B edge_node/build-cpu -DTAPEVISION_BUILD_EDGE_NODE=OFF
cmake --build edge_node/build-cpu
ctest --test-dir edge_node/build-cpu --output-on-failure
```

These tests cover selected configuration, frame source, frame preprocessing, defect filtering, evidence-store, event-log, storage-service, pending-store and runtime helper contracts, including strict threshold comparison, frame validation, pacing, pooled-frame release and drop-oldest queue behavior. They do not exercise integrated GPU inference end to end.

The full edge node is enabled by default. Initialize the source submodules, install OpenCV and a CUDA toolkit, provide a compatible TensorRT installation, and configure its root:

```bash
git submodule update --init
cmake -S edge_node -B edge_node/build \
  -DTENSORRT_ROOT=/path/to/TensorRT
cmake --build edge_node/build
ctest --test-dir edge_node/build --output-on-failure
```

The repository does not include the TensorRT engine, model weights, production data or a supported input video. Provide the engine and video separately, then set `TV_ENGINE_PATH` and `TV_VIDEO_PATH`.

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
- [C++ backend interview guide](docs/cpp-backend-interview-guide.md)
- [Improvement roadmap](docs/improvement-roadmap.md)

## Known Gaps

- The repository does not include the original internship dataset.
- Model weights, TensorRT engines and input videos are not distributed by the root repository.
- The video input is a simulation of the production camera stream.
- The confidence threshold and defect class policy are demo defaults and need validation-set calibration for production.
- Failed evidence or event-log writes are persisted under `TV_LAKE_PATH` and retried, but production still needs retention limits, alerting and richer retry policy controls.
- `defect_db.csv` is a lightweight reproduction index, not a high-concurrency production database.
- The TensorRT inference path currently uses batch-style APIs with one frame per inference call.
