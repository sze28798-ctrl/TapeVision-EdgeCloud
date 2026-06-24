# TapeVision Interview Portfolio and Engineering Hardening Design

> Historical pre-implementation design snapshot from 2026-06-23. It preserves the original rationale and problem assessment; several items described below are resolved in the current repository. Use `README.md` and the current files under `docs/` for HEAD behavior.

## Purpose

This project should become a credible campus-recruiting portfolio project for a 2024 internship reproduction. The positioning must stay honest: the internship scenario was real industrial defect inspection for electronic component packaging materials, the author's personal focus was paper tape, and this repository is a personal reproduction because the original production data and camera environment are unavailable.

The repository should be strong enough for two interview paths:

- HR or resume screening can quickly understand the business background, personal contribution, and reproduction boundary.
- Technical interviewers can inspect the code and see a coherent edge-side pipeline with configurable runtime behavior, tests, failure handling, and clear limits.

## Historical Problems at Design Time

The current code already has useful engineering content: a multi-threaded edge node, bounded queues, drop-oldest backpressure, an object pool for large frames, TensorRT inference, asynchronous evidence upload, local pending-event persistence, retry, runtime config, and tests for config/event logging/pending store behavior.

The weak points are mostly credibility and maintainability:

- `README.md` had a broken documentation link and the intended `docs/` content was missing.
- Several defaults contain machine-specific absolute paths under `/home/WD24301037/...`.
- The defect threshold and class filtering policy are hard-coded in `main_app.cpp`.
- Frame geometry, FPS, and queue sizes are hard-coded, so the runtime story is less convincing.
- `cuda_pipeline.cu` exists but the main inference path currently uses tensorrtx preprocessing, which needs either integration or explicit documentation as an experimental module.
- The repository contains large third-party/runtime directories, making the boundary between original work and dependencies unclear.
- The local `.git` directory is empty, so the workspace is not currently a normal Git repository.

## Recommended Approach

Use a documentation-first, small-code-hardening approach.

This avoids risky broad refactoring before interviews while removing the most visible weak points. The implementation should not pretend to recover the original internship data or claim production accuracy. Instead, it should make the reproduction boundary explicit and present the edge engineering work as the main contribution.

## Documentation Changes

Create a focused `docs/` set:

- `docs/reproduction-notes.md`: explain the real internship context, unavailable original data, video-frame camera simulation, and what parts are reproduced.
- `docs/interview-qa.md`: prepare answers for likely HR and technical questions, including data source, personal responsibility, threshold selection, model training limits, and production differences.
- `docs/architecture.md`: describe capture, queueing, inference, defect filtering, storage, retry, and deployment services.
- `docs/improvement-roadmap.md`: list credible future work such as validation-set calibration, camera SDK input, dataset versioning, alerting, retention policy, and database replacement.

Update `README.md` so the links match the new docs and the project can be understood from the root page.

## Code Hardening

Keep the code changes narrow:

- Extend `AppConfig` with configurable paper-tape detection parameters:
  - `TV_DEFECT_THRESHOLD`
  - `TV_DEFECT_CLASS_ID`
  - `TV_FRAME_WIDTH`
  - `TV_FRAME_HEIGHT`
  - `TV_FRAME_FPS`
  - `TV_FRAME_POOL_CAPACITY`
  - `TV_INFER_QUEUE_CAPACITY`
  - `TV_STORAGE_QUEUE_CAPACITY`
- Replace relevant hard-coded constants in `main_app.cpp` with values from `AppConfig`.
- Validate numeric environment variables and fall back to safe defaults with a warning.
- Keep default values compatible with the current demo.
- Improve startup config logging so run output can be used as evidence.
- Avoid broad refactoring of `main_app.cpp` in this pass; the goal is interview readiness without destabilizing the pipeline.

Default paths can remain as fallback values only if documented, but the README and docs should show environment-variable overrides as the normal run path.

## Architecture

The edge node remains a three-stage pipeline:

1. Capture thread reads video frames as a camera-stream simulation, normalizes channels and geometry, and pushes frames through an object pool into a bounded inference queue.
2. Inference thread runs TensorRT YOLOv8, filters detections by configurable threshold/class policy, and sends only defect frames to storage.
3. Storage thread draws evidence overlays, uploads images to SeaweedFS, and writes lightweight event rows to the JuiceFS-mounted index.

The retry thread keeps failed uploads durable by reading `pending_defects/` and backfilling events after object-store recovery.

## Data Flow

The input source is a video file in the reproduction version. The interview explanation should describe it as a substitute for the original line-scan/industrial camera stream, not as original production data.

The output path is:

- Evidence image bytes: SeaweedFS hot object storage.
- Event index: `defect_db.csv` under the configured JuiceFS mount or local fallback path.
- Failed upload cache: `pending_defects/images` and `pending_defects/meta`.

## Error Handling

Preserve current handling:

- Missing video or TensorRT engine causes a controlled shutdown.
- Non-mounted `TV_LAKE_PATH` is allowed but logged as a warning.
- SeaweedFS upload failure persists the evidence image and metadata locally.
- Retry attempts continue while the process is running and run one final pass during shutdown.
- Queue backpressure drops the oldest pending inference frame to bound latency.

Add only non-invasive validation:

- Invalid numeric config values log a warning and use defaults.
- Invalid capacities or geometry values should never produce zero-capacity queues or invalid frame sizes.

## Testing

Keep the existing native test executable and expand it to cover:

- New integer/float config parsing.
- Invalid config fallback behavior.
- Existing CSV escaping and pending-defect retry metadata behavior.

Verification commands:

- `cmake --build edge_node/build`
- `./edge_node/build/tapevision_edge_node_tests`

The full edge binary still requires the configured CUDA/TensorRT/OpenCV/storage environment.

## Interview Positioning

The recommended wording is:

> The internship project was real industrial defect inspection for electronic component packaging materials. I focused on the paper-tape path. Because the original production data and camera environment are unavailable and not suitable to include in a personal repository, this repo is a reproduction. It uses video frames to simulate continuous camera input and focuses on the edge-side engineering pipeline: TensorRT inference, latency-bounded queues, evidence storage, event indexing, failure persistence, and deployment scripts.

This is more defensible than implying that the sample frames are original production images.

## Non-Goals

This pass will not:

- Remove all third-party directories or restructure the dependency layout.
- Replace `defect_db.csv` with a production database.
- Build a full model-training pipeline.
- Claim validated production accuracy.
- Fully refactor `main_app.cpp` into many smaller classes.
- Integrate `cuda_pipeline.cu` unless it can be done safely without changing detector behavior.

## Historical Risk (Resolved)

At design time, the workspace was not a normal Git repository because `.git` was empty, so commits were blocked. This is resolved in HEAD: the root repository is valid and changes are committed normally.
