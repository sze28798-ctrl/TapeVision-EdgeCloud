# Edge Node Readable Rewrite Design

> Historical note: this design captured the 2026-06-30 readable-rewrite checkpoint.
> The current storage architecture has since moved to MinIO/S3 evidence objects,
> MySQL event indexes, Redis event notifications and local pending spool.
> Use `docs/architecture.md`, `docs/reproduction-notes.md` and
> `docs/cpp-backend-interview-guide.md` as the current source of truth.

## Goal

Rewrite the self-owned edge-node layer so the project reads from first principles:

```text
input frame -> normalize frame -> infer -> decide defect -> store evidence -> write index -> recover failures
```

The rewrite should make the code easier to read, easier to explain in interviews, and less redundant, while preserving the current behavior of the reproduction pipeline.

## Scope

In scope:

- Rewrite and split self-owned C++ code under `edge_node/`.
- Keep the current TensorRT YOLOv8 integration working.
- Keep evidence storage under `TV_LAKE_PATH/evidence/`.
- Keep event rows in `TV_LAKE_PATH/defect_db.csv`.
- Keep failed storage recovery under `TV_LAKE_PATH/pending_defects/`.
- Keep infra and docs aligned with the Redis + MinIO via JuiceFS story.
- Add or update focused tests around the new module boundaries.
- Run an adversarial review after implementation.

Out of scope:

- Rewriting `edge_node/tensorrtx/`.
- Changing model weights, TensorRT engine format, or detection model behavior.
- Turning the project into microservices.
- Replacing CSV with a database in this rewrite.
- Claiming production accuracy or production readiness.

## Design Principle

Prefer a small number of plain modules with direct names over abstract frameworks.

Every module should answer three questions without reading the whole program:

- What input does it receive?
- What output or side effect does it produce?
- What failure does it report?

The program should not hide the main flow behind unnecessary inheritance, plugin registries, or callback-heavy control flow. The current project is a reproduction and interview artifact; clarity is more valuable than making it look like a large platform.

## Target File Structure

```text
edge_node/
  main_app.cpp
  domain.hpp

  app_config.hpp
  app_config.cpp

  frame_source.hpp
  frame_source.cpp
  frame_preprocessor.hpp
  frame_preprocessor.cpp

  trt_detector.hpp
  trt_detector.cpp
  defect_filter.hpp
  defect_filter.cpp

  evidence_store.hpp
  evidence_store.cpp
  event_logger.hpp
  event_logger.cpp
  pending_defect_store.hpp
  pending_defect_store.cpp
  storage_service.hpp
  storage_service.cpp

  pipeline_runtime.hpp
  pipeline_app.hpp
  pipeline_app.cpp
  watchdog_handler.hpp
  watchdog_handler.cpp

  tests/
    app_config_event_logger_test.cpp
```

The final file list may be slightly adjusted during implementation if C++14 build constraints make a split awkward, but the module responsibilities should stay intact.

## Module Responsibilities

### `main_app.cpp`

`main_app.cpp` should be small. It should:

- install signal handlers,
- load config,
- build the application object,
- run it,
- return the exit code.

It should not contain TensorRT internals, queue loops, storage recovery logic, or detailed image-processing code.

### `domain.hpp`

`domain.hpp` should contain simple business data structures:

- frame state,
- detection box,
- frame job,
- defect event,
- storage result.

These structures should have obvious names and minimal methods. They exist so modules can communicate without each defining its own ad hoc vocabulary.

### `frame_source`

`frame_source` should own video-frame reading. It simulates camera input by reading from `TV_VIDEO_PATH`.

It should expose a small operation such as:

```cpp
FrameReadResult read_next(cv::Mat& output);
```

It should handle:

- open failure,
- end of video,
- optional loop mode,
- decode failure.

It should not resize, run inference, or write storage.

### `frame_preprocessor`

`frame_preprocessor` should normalize a frame into the configured input contract:

- BGR channel layout,
- configured width and height,
- `CV_8UC3` image type.

It should not read video, run TensorRT, or decide whether a frame has a defect.

### `trt_detector`

`trt_detector` should isolate TensorRT and YOLOv8 details:

- runtime creation,
- engine deserialization,
- CUDA buffers,
- CUDA stream,
- preprocessing call into tensorrtx,
- postprocessing output into `DetectionBox` values.

It should keep RAII cleanup local to the detector class. The rest of the pipeline should not know about TensorRT bindings or CUDA buffers.

### `defect_filter`

`defect_filter` should answer one question:

```text
Do these detections count as a defect event under the configured threshold and class policy?
```

It should be easy to test without CUDA. It should preserve the current strict threshold rule: confidence must be greater than `TV_DEFECT_THRESHOLD`, not equal to it.

### `storage_service`

`storage_service` should own the rule:

```text
draw evidence -> write evidence image -> write CSV event -> if either fails, persist pending
```

This module should combine:

- `EvidenceStore`,
- `EventLogger`,
- `PendingDefectStore`.

The caller should not need to remember which failure path gets pending. The caller should submit a defect frame and receive a clear status.

### `pipeline_app`

`pipeline_app` should own thread orchestration:

- camera thread,
- inference thread,
- storage thread,
- pending retry thread,
- queue shutdown,
- object pool shutdown,
- watchdog kicks.

It should make the pipeline shape visible. The implementation can still use the existing `BlockingQueue` and `ObjectPoolBuffer`, but the loops should be split into named private methods such as:

- `run_camera_loop()`,
- `run_inference_loop()`,
- `run_storage_loop()`,
- `run_pending_retry_loop()`.

### `pipeline_runtime.hpp`

Keep shared runtime primitives here:

- blocking queue,
- drop-oldest queue behavior,
- object-pool release behavior,
- frame interval calculation,
- frame configuration validation.

Do not turn this file into a miscellaneous dumping ground. If a helper only belongs to storage or detection, place it with that module.

## Storage Model

The rewritten code should keep the current storage model:

```text
TV_LAKE_PATH/
  evidence/
    defect_*.jpg
  defect_db.csv
  pending_defects/
    images/
    meta/
```

When `TV_LAKE_PATH` is a JuiceFS mount, Redis stores JuiceFS metadata and MinIO/S3 stores file blocks. The C++ code should not call MinIO directly. It writes ordinary files.

CSV rows should store an `image_ref` such as:

```text
evidence/defect_20260630_120000_frame_42.jpg
```

CSV rows should not store image bytes.

## Error Handling

The rewrite should keep the current reliability policy:

- Candidate frames may be dropped before inference when the inference queue is full.
- Confirmed defect events should not be dropped intentionally.
- Evidence-write failure should create a pending event.
- CSV-write failure after evidence-write success should still create a pending event.
- Pending recovery removes local pending files only after evidence and CSV are both written.
- Recovery remains at-least-once, not exactly-once.

The code should use clear result types or booleans with error strings. It should not bury important failures behind logs only.

## Testing Strategy

Update or add tests for the new module boundaries:

- `defect_filter`: strict threshold, class filtering, best confidence/class selection.
- `frame_preprocessor`: grayscale to BGR, BGRA to BGR, resize to configured dimensions.
- `evidence_store`: writes under `TV_LAKE_PATH/evidence/`, returns stable relative `image_ref`.
- `storage_service`: evidence-write failure persists pending; CSV-write failure persists pending; success does not persist pending.
- `pending_defect_store`: `.pending` publication and `.recovered` cleanup behavior.
- `pipeline_runtime`: keep existing queue, object-pool, pacing, and frame-validation tests.
- `app_config`: keep environment parsing and invalid fallback tests.

GPU/TensorRT integration can remain covered by build verification rather than unit tests, because it depends on local engine and CUDA runtime availability.

## Documentation Updates

Update these docs after implementation:

- `README.md`
- `docs/architecture.md`
- `docs/reproduction-notes.md`
- `docs/interview-qa.md`
- `docs/cpp-backend-interview-guide.md`
- `infra/README.md`
- `infra/PRODUCTION.md`

The docs should explain the rewritten flow in the same order as the code:

```text
frame source -> preprocess -> detector -> defect filter -> storage service -> pending recovery
```

The interview guide should link to the new focused modules rather than pointing mostly at `main_app.cpp`.

## Adversarial Review Checklist

After implementation and tests, review the rewrite against these questions:

- Did `main_app.cpp` become a small composition root, or does it still contain business logic?
- Did any new abstraction make the code harder to read?
- Are there interfaces or classes that have only one implementation and no real reason to exist?
- Can a beginner follow the storage path without reading TensorRT code?
- Does every confirmed defect either reach evidence + CSV or enter pending?
- Are error messages specific enough to locate the failed step?
- Do docs and interview answers match the actual code?
- Are line links in interview docs still valid?
- Do tests cover failure paths, not just happy paths?
- Does the project still build with the existing CMake setup?

## Acceptance Criteria

The rewrite is acceptable when:

- `main_app.cpp` is reduced to program entry and component assembly.
- Self-owned modules have clear names and single responsibilities.
- Existing runtime behavior is preserved unless this spec explicitly changes it.
- SeaweedFS and direct object-upload concepts are absent from active project code and docs, except third-party files.
- CPU tests pass.
- Full edge-node target builds in the current environment.
- The adversarial review is completed and any serious findings are fixed or explicitly documented.
