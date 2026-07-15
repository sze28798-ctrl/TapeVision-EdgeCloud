# Edge Node Readable Rewrite Implementation Plan

> Historical note: this plan captured the 2026-06-30 readable-rewrite checkpoint.
> The current storage architecture has since moved to MinIO/S3 evidence objects,
> MySQL event indexes, Redis event notifications and local pending spool.
> Use `docs/architecture.md`, `docs/reproduction-notes.md` and
> `docs/cpp-backend-interview-guide.md` as the current source of truth.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rewrite the self-owned edge-node layer into readable modules that follow `frame source -> preprocess -> detector -> defect filter -> storage service -> pending recovery`.

**Architecture:** Keep TensorRT/yolov8 third-party code intact. Move self-owned logic out of `main_app.cpp` into small modules with direct names and focused tests. Preserve the current Redis + MinIO via JuiceFS storage model where C++ writes ordinary files under `TV_LAKE_PATH`.

**Tech Stack:** C++14, CMake, OpenCV, pthreads, CUDA/TensorRT for the full edge-node target, Markdown docs, Bash infra scripts.

---

## Current Workspace Notes

The worktree already contains the previous storage simplification changes:

- `edge_node/stream_uploader.*` is deleted.
- `edge_node/evidence_store.*` exists.
- SeaweedFS config and systemd files are removed.
- Docs describe Redis + MinIO via JuiceFS.

Do not revert those changes. The rewrite should build on them.

## Target File Responsibilities

- `edge_node/main_app.cpp`: composition root only.
- `edge_node/domain.hpp`: shared domain structs and enums.
- `edge_node/frame_source.*`: video source that simulates camera input.
- `edge_node/frame_preprocessor.*`: BGR/size/type normalization.
- `edge_node/defect_filter.*`: strict threshold and class-policy logic.
- `edge_node/trt_detector.*`: TensorRT/CUDA/YOLOv8 wrapper moved out of `main_app.cpp`.
- `edge_node/storage_service.*`: evidence drawing, evidence write, CSV write, pending fallback, pending retry.
- `edge_node/pipeline_app.*`: queues, object pool, threads, watchdog, shutdown.
- Existing `app_config.*`, `pipeline_runtime.hpp`, `object_pool_buffer.hpp`, `event_logger.*`, `evidence_store.*`, `pending_defect_store.*`, `watchdog_handler.*`: keep focused and adapt as needed.

## Baseline Commands

Run these before implementation and after major tasks:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
```

Run them from:

```bash
edge_node/build
```

Expected:

- `app_config_event_logger_test passed`
- `[100%] Built target tapevision_edge_node`

---

### Task 1: Introduce Domain Types and Defect Filter

**Files:**
- Create: `edge_node/domain.hpp`
- Create: `edge_node/defect_filter.hpp`
- Create: `edge_node/defect_filter.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`

- [ ] **Step 1: Add failing tests for defect policy**

Add these includes near the top of `edge_node/tests/app_config_event_logger_test.cpp`:

```cpp
#include "defect_filter.hpp"
#include "domain.hpp"
```

Add this test function:

```cpp
void test_defect_filter_uses_strict_threshold_and_class_policy() {
    std::vector<DetectionBox> detections;
    detections.push_back(DetectionBox(0, 0.80f, cv::Rect(1, 2, 3, 4)));
    detections.push_back(DetectionBox(2, 0.79f, cv::Rect(5, 6, 7, 8)));

    const DefectDecision equal_threshold =
        decide_defect(detections, 0.80f, -1);
    expect_true(!equal_threshold.has_defect,
                "confidence equal to threshold is rejected");

    detections.push_back(DetectionBox(2, 0.81f, cv::Rect(9, 10, 11, 12)));
    const DefectDecision any_class =
        decide_defect(detections, 0.80f, -1);
    expect_true(any_class.has_defect, "confidence above threshold is accepted");
    expect_true(any_class.best_class_id == 2, "best accepted class is reported");
    expect_true(nearly_equal(any_class.best_confidence, 0.81f),
                "best accepted confidence is reported");

    const DefectDecision wrong_class =
        decide_defect(detections, 0.80f, 3);
    expect_true(!wrong_class.has_defect,
                "detections from other classes are rejected");
}
```

Call it from `main()` after `test_detection_confidence_must_be_strictly_above_threshold();`:

```cpp
    test_defect_filter_uses_strict_threshold_and_class_policy();
```

- [ ] **Step 2: Verify RED**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests
```

Expected: compilation fails because `defect_filter.hpp` or `DetectionBox` is not defined.

- [ ] **Step 3: Add `domain.hpp`**

Create `edge_node/domain.hpp`:

```cpp
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

enum class FrameState {
    Normal,
    HasDefect
};

struct DetectionBox {
    DetectionBox()
        : class_id(-1),
          confidence(0.0f),
          box() {}

    DetectionBox(int class_id_value, float confidence_value, const cv::Rect& box_value)
        : class_id(class_id_value),
          confidence(confidence_value),
          box(box_value) {}

    int class_id;
    float confidence;
    cv::Rect box;
};

struct DefectDecision {
    DefectDecision()
        : has_defect(false),
          best_class_id(-1),
          best_confidence(0.0f) {}

    bool has_defect;
    int best_class_id;
    float best_confidence;
    std::vector<DetectionBox> accepted_detections;
};
```

- [ ] **Step 4: Add `defect_filter`**

Create `edge_node/defect_filter.hpp`:

```cpp
#pragma once

#include <vector>

#include "domain.hpp"

DefectDecision decide_defect(const std::vector<DetectionBox>& detections,
                             float threshold,
                             int required_class_id);
```

Create `edge_node/defect_filter.cpp`:

```cpp
#include "defect_filter.hpp"

DefectDecision decide_defect(const std::vector<DetectionBox>& detections,
                             float threshold,
                             int required_class_id) {
    DefectDecision decision;
    for (std::size_t i = 0; i < detections.size(); ++i) {
        const DetectionBox& detection = detections[i];
        if (detection.confidence <= threshold) {
            continue;
        }
        if (required_class_id >= 0 && detection.class_id != required_class_id) {
            continue;
        }

        decision.accepted_detections.push_back(detection);
        if (!decision.has_defect || detection.confidence > decision.best_confidence) {
            decision.has_defect = true;
            decision.best_class_id = detection.class_id;
            decision.best_confidence = detection.confidence;
        }
    }
    return decision;
}
```

- [ ] **Step 5: Wire CMake**

Add `defect_filter.cpp` to `tapevision_edge_node_tests` and `tapevision_edge_node` in `edge_node/CMakeLists.txt`.

- [ ] **Step 6: Verify GREEN**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
```

Expected: tests pass.

- [ ] **Step 7: Commit**

```bash
git add edge_node/domain.hpp edge_node/defect_filter.hpp edge_node/defect_filter.cpp edge_node/CMakeLists.txt edge_node/tests/app_config_event_logger_test.cpp
git commit -m "refactor: add domain types and defect filter"
```

---

### Task 2: Extract Frame Preprocessor

**Files:**
- Create: `edge_node/frame_preprocessor.hpp`
- Create: `edge_node/frame_preprocessor.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`

- [ ] **Step 1: Add failing tests**

Add include:

```cpp
#include "frame_preprocessor.hpp"
```

Add tests:

```cpp
void test_frame_preprocessor_converts_gray_to_bgr_and_resizes() {
    cv::Mat gray(4, 5, CV_8UC1, cv::Scalar(120));
    std::string error;

    const bool ok = normalize_frame(gray, 8, 6, &error);

    expect_true(ok, "gray frame normalizes successfully: " + error);
    expect_true(gray.cols == 8 && gray.rows == 6, "gray frame is resized");
    expect_true(gray.type() == CV_8UC3, "gray frame becomes BGR");
}

void test_frame_preprocessor_converts_bgra_to_bgr() {
    cv::Mat bgra(3, 4, CV_8UC4, cv::Scalar(10, 20, 30, 255));
    std::string error;

    const bool ok = normalize_frame(bgra, 4, 3, &error);

    expect_true(ok, "BGRA frame normalizes successfully: " + error);
    expect_true(bgra.cols == 4 && bgra.rows == 3, "BGRA frame keeps configured size");
    expect_true(bgra.type() == CV_8UC3, "BGRA frame becomes BGR");
}

void test_frame_preprocessor_rejects_empty_frame() {
    cv::Mat empty;
    std::string error;

    const bool ok = normalize_frame(empty, 4, 3, &error);

    expect_true(!ok, "empty frame is rejected");
    expect_true(contains(error, "empty"), "empty frame error explains failure");
}
```

Call them from `main()` near frame validation tests.

- [ ] **Step 2: Verify RED**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests
```

Expected: compilation fails because `frame_preprocessor.hpp` does not exist.

- [ ] **Step 3: Add preprocessor implementation**

Create `edge_node/frame_preprocessor.hpp`:

```cpp
#pragma once

#include <string>

#include <opencv2/core.hpp>

bool normalize_frame(cv::Mat& frame,
                     int target_width,
                     int target_height,
                     std::string* error);
```

Create `edge_node/frame_preprocessor.cpp`:

```cpp
#include "frame_preprocessor.hpp"

#include <opencv2/imgproc.hpp>

bool normalize_frame(cv::Mat& frame,
                     int target_width,
                     int target_height,
                     std::string* error) {
    if (frame.empty()) {
        if (error) {
            *error = "cannot normalize empty frame";
        }
        return false;
    }
    if (target_width <= 0 || target_height <= 0) {
        if (error) {
            *error = "target frame size must be positive";
        }
        return false;
    }

    if (frame.channels() == 1) {
        cv::cvtColor(frame, frame, cv::COLOR_GRAY2BGR);
    } else if (frame.channels() == 4) {
        cv::cvtColor(frame, frame, cv::COLOR_BGRA2BGR);
    } else if (frame.channels() != 3) {
        if (error) {
            *error = "unsupported frame channel count";
        }
        return false;
    }

    if (frame.cols != target_width || frame.rows != target_height || frame.type() != CV_8UC3) {
        cv::resize(frame, frame, cv::Size(target_width, target_height));
    }
    if (frame.type() != CV_8UC3) {
        frame.convertTo(frame, CV_8UC3);
    }
    return true;
}
```

- [ ] **Step 4: Wire CMake**

Add `frame_preprocessor.cpp` to the test target and full edge target.

- [ ] **Step 5: Verify GREEN**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
```

Expected: tests pass.

- [ ] **Step 6: Commit**

```bash
git add edge_node/frame_preprocessor.hpp edge_node/frame_preprocessor.cpp edge_node/CMakeLists.txt edge_node/tests/app_config_event_logger_test.cpp
git commit -m "refactor: extract frame preprocessor"
```

---

### Task 3: Extract Storage Service

**Files:**
- Create: `edge_node/storage_service.hpp`
- Create: `edge_node/storage_service.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`
- Modify: `edge_node/main_app.cpp`

- [ ] **Step 1: Add failing tests for storage service**

Add include:

```cpp
#include "storage_service.hpp"
```

Add tests:

```cpp
void test_storage_service_writes_evidence_and_event_log() {
    char dir_template[] = "/tmp/tapevision-storage-service-ok-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates storage-service directory");

    StorageService storage(dir);
    StorageRequest request;
    request.frame_id = 11;
    request.confidence = 0.91f;
    request.class_id = 2;
    request.object_name = "defect frame 11.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(80, 90, 100));
    request.detections.push_back(DetectionBox(2, 0.91f, cv::Rect(1, 1, 4, 4)));

    const StorageResult result = storage.store_defect(request);

    expect_true(result.ok, "storage service stores defect successfully: " + result.error);
    expect_true(!result.pending_saved, "successful storage does not create pending event");
    expect_true(result.image_ref == "evidence/defect_frame_11.jpg",
                "storage returns evidence image ref");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) + "/defect_db.csv").c_str())),
                "storage writes defect_db.csv");
    expect_true(storage.pending_count(10) == 0U, "no pending events remain after success");
}

void test_storage_service_persists_pending_when_evidence_write_fails() {
    char file_template[] = "/tmp/tapevision-storage-service-file-XXXXXX";
    int fd = mkstemp(file_template);
    expect_true(fd >= 0, "mkstemp creates file path");
    close(fd);

    StorageService storage(file_template);
    StorageRequest request;
    request.frame_id = 12;
    request.confidence = 0.92f;
    request.class_id = 3;
    request.object_name = "defect_frame_12.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(20, 30, 40));

    const StorageResult result = storage.store_defect(request);

    expect_true(!result.ok, "storage reports evidence write failure");
    expect_true(!result.pending_saved,
                "pending cannot be saved when lake root is a file");
    expect_true(contains(result.error, "evidence"),
                "storage result names evidence step");
}

void test_storage_service_persists_pending_when_csv_write_fails() {
    char dir_template[] = "/tmp/tapevision-storage-service-csv-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates CSV-failure directory");
    expect_true(mkdir((std::string(dir) + "/defect_db.csv").c_str(), 0755) == 0,
                "directory at defect_db.csv path forces CSV write failure");

    StorageService storage(dir);
    StorageRequest request;
    request.frame_id = 13;
    request.confidence = 0.93f;
    request.class_id = 4;
    request.object_name = "defect_frame_13.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(40, 50, 60));

    const StorageResult result = storage.store_defect(request);

    expect_true(!result.ok, "storage reports CSV write failure");
    expect_true(result.pending_saved, "CSV failure saves pending event");
    expect_true(storage.pending_count(10) == 1U, "one pending event is discoverable");
}
```

Call these from `main()` after evidence-store tests.

- [ ] **Step 2: Verify RED**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests
```

Expected: compilation fails because `storage_service.hpp` does not exist.

- [ ] **Step 3: Add storage service interface**

Create `edge_node/storage_service.hpp`:

```cpp
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "domain.hpp"

struct StorageRequest {
    StorageRequest()
        : frame_id(0),
          confidence(0.0f),
          class_id(-1) {}

    uint64_t frame_id;
    float confidence;
    int class_id;
    std::string object_name;
    cv::Mat evidence;
    std::vector<DetectionBox> detections;
};

struct StorageResult {
    StorageResult()
        : ok(false),
          pending_saved(false) {}

    bool ok;
    bool pending_saved;
    std::string image_ref;
    std::string error;
};

struct PendingRecoveryResult {
    PendingRecoveryResult()
        : attempted(0),
          recovered(0),
          still_pending(0) {}

    std::size_t attempted;
    std::size_t recovered;
    std::size_t still_pending;
};

class StorageService {
public:
    explicit StorageService(const std::string& lake_path);

    StorageResult store_defect(const StorageRequest& request);
    PendingRecoveryResult retry_pending(std::size_t max_events);
    std::size_t pending_count(std::size_t max_events) const;

private:
    std::string lake_path_;
};
```

- [ ] **Step 4: Add storage service implementation**

Create `edge_node/storage_service.cpp`:

```cpp
#include "storage_service.hpp"

#include <iostream>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "evidence_store.hpp"
#include "event_logger.hpp"
#include "pending_defect_store.hpp"

namespace {

int best_class_id(const std::vector<DetectionBox>& detections, int fallback_class_id) {
    int class_id = fallback_class_id;
    float confidence = -1.0f;
    for (std::size_t i = 0; i < detections.size(); ++i) {
        if (detections[i].confidence > confidence) {
            confidence = detections[i].confidence;
            class_id = detections[i].class_id;
        }
    }
    return class_id;
}

void draw_evidence_overlay(cv::Mat& image, const std::vector<DetectionBox>& detections) {
    for (std::size_t i = 0; i < detections.size(); ++i) {
        const DetectionBox& detection = detections[i];
        cv::rectangle(image, detection.box, cv::Scalar(0, 0, 255), 2);
    }
}

bool save_pending(PendingDefectStore& pending_store,
                  const StorageRequest& request,
                  const cv::Mat& evidence,
                  std::string* error) {
    return pending_store.enqueue_failed_storage(request.frame_id,
                                                request.confidence,
                                                request.class_id,
                                                request.object_name,
                                                evidence,
                                                error);
}

}  // namespace

StorageService::StorageService(const std::string& lake_path)
    : lake_path_(lake_path) {}

StorageResult StorageService::store_defect(const StorageRequest& request) {
    StorageResult result;
    if (request.evidence.empty()) {
        result.error = "storage request has empty evidence image";
        return result;
    }

    cv::Mat evidence = request.evidence.clone();
    draw_evidence_overlay(evidence, request.detections);

    EvidenceStore evidence_store(lake_path_);
    std::string error;
    const EvidenceWriteResult stored =
        evidence_store.write_evidence_image(request.object_name, evidence, &error);
    if (!stored.ok) {
        result.error = "evidence write failed: " + error;
        PendingDefectStore pending_store(lake_path_);
        result.pending_saved = save_pending(pending_store, request, evidence, &error);
        if (!result.pending_saved && !error.empty()) {
            result.error += "; pending save failed: " + error;
        }
        return result;
    }

    const int class_id = best_class_id(request.detections, request.class_id);
    if (!write_defect_log(request.frame_id,
                          request.confidence,
                          class_id,
                          stored.image_ref,
                          request.object_name,
                          lake_path_)) {
        result.error = "event log write failed";
        PendingDefectStore pending_store(lake_path_);
        result.pending_saved = save_pending(pending_store, request, evidence, &error);
        if (!result.pending_saved && !error.empty()) {
            result.error += "; pending save failed: " + error;
        }
        return result;
    }

    result.ok = true;
    result.image_ref = stored.image_ref;
    return result;
}

PendingRecoveryResult StorageService::retry_pending(std::size_t max_events) {
    PendingRecoveryResult result;
    PendingDefectStore pending_store(lake_path_);
    EvidenceStore evidence_store(lake_path_);

    const std::vector<PendingDefectEvent> pending = pending_store.load_pending(max_events);
    result.attempted = pending.size();
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const PendingDefectEvent& event = pending[i];
        cv::Mat image = cv::imread(event.image_path, cv::IMREAD_COLOR);
        if (image.empty()) {
            ++result.still_pending;
            continue;
        }

        std::string error;
        const EvidenceWriteResult stored =
            evidence_store.write_evidence_image(event.object_name, image, &error);
        if (!stored.ok) {
            ++result.still_pending;
            continue;
        }

        if (!write_defect_log(event.frame_id,
                              event.confidence,
                              event.class_id,
                              stored.image_ref,
                              event.object_name,
                              lake_path_)) {
            ++result.still_pending;
            continue;
        }

        if (!pending_store.mark_recovered(event, &error)) {
            ++result.still_pending;
            continue;
        }
        ++result.recovered;
    }
    return result;
}

std::size_t StorageService::pending_count(std::size_t max_events) const {
    PendingDefectStore pending_store(lake_path_);
    return pending_store.load_pending(max_events).size();
}
```

- [ ] **Step 5: Wire CMake and remove duplicated main storage helpers**

Add `storage_service.cpp` to both targets.

In `main_app.cpp`, replace direct `EvidenceStore`, `PendingDefectStore`, and `write_defect_log` calls inside storage and retry loops with `StorageService`.

Keep behavior equivalent:

```cpp
StorageService storage_service(config.lake_path);
```

Storage thread should build a `StorageRequest` and call:

```cpp
const StorageResult stored = storage_service.store_defect(request);
```

Pending retry thread should call:

```cpp
const PendingRecoveryResult recovered = storage_service.retry_pending(8);
```

- [ ] **Step 6: Verify GREEN**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
```

Expected: tests pass and full target builds.

- [ ] **Step 7: Commit**

```bash
git add edge_node/storage_service.hpp edge_node/storage_service.cpp edge_node/CMakeLists.txt edge_node/tests/app_config_event_logger_test.cpp edge_node/main_app.cpp
git commit -m "refactor: centralize defect storage rules"
```

---

### Task 4: Extract Frame Source

**Files:**
- Create: `edge_node/frame_source.hpp`
- Create: `edge_node/frame_source.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`
- Modify: `edge_node/main_app.cpp`

- [ ] **Step 1: Add failing open-failure test**

Add include:

```cpp
#include "frame_source.hpp"
```

Add test:

```cpp
void test_video_frame_source_reports_open_failure() {
    VideoFrameSource source("/tmp/tapevision-missing-video-file.mp4", false);
    cv::Mat frame;
    std::string error;

    const FrameReadResult result = source.read_next(frame, &error);

    expect_true(result == FrameReadResult::OpenFailed,
                "missing video reports open failure");
    expect_true(contains(error, "open video"), "open failure error is specific");
}
```

Call it from `main()`.

- [ ] **Step 2: Verify RED**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests
```

Expected: compilation fails because `frame_source.hpp` does not exist.

- [ ] **Step 3: Add frame source implementation**

Create `edge_node/frame_source.hpp`:

```cpp
#pragma once

#include <string>

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

enum class FrameReadResult {
    Frame,
    EndOfStream,
    OpenFailed,
    DecodeFailed
};

class VideoFrameSource {
public:
    VideoFrameSource(const std::string& video_path, bool loop_video);

    FrameReadResult read_next(cv::Mat& output, std::string* error);

private:
    std::string video_path_;
    bool loop_video_;
    cv::VideoCapture capture_;
    bool open_attempted_;

    bool ensure_open(std::string* error);
};
```

Create `edge_node/frame_source.cpp`:

```cpp
#include "frame_source.hpp"

VideoFrameSource::VideoFrameSource(const std::string& video_path, bool loop_video)
    : video_path_(video_path),
      loop_video_(loop_video),
      capture_(),
      open_attempted_(false) {}

bool VideoFrameSource::ensure_open(std::string* error) {
    if (capture_.isOpened()) {
        return true;
    }
    if (!open_attempted_) {
        open_attempted_ = true;
        capture_.open(video_path_);
    }
    if (!capture_.isOpened()) {
        if (error) {
            *error = "failed to open video: " + video_path_;
        }
        return false;
    }
    return true;
}

FrameReadResult VideoFrameSource::read_next(cv::Mat& output, std::string* error) {
    if (!ensure_open(error)) {
        return FrameReadResult::OpenFailed;
    }

    if (capture_.read(output) && !output.empty()) {
        return FrameReadResult::Frame;
    }

    if (!loop_video_) {
        return FrameReadResult::EndOfStream;
    }

    capture_.set(cv::CAP_PROP_POS_FRAMES, 0);
    if (capture_.read(output) && !output.empty()) {
        return FrameReadResult::Frame;
    }
    if (error) {
        *error = "failed to decode frame after rewind: " + video_path_;
    }
    return FrameReadResult::DecodeFailed;
}
```

- [ ] **Step 4: Wire CMake and main**

Add `frame_source.cpp` to both targets.

In `main_app.cpp`, replace direct `cv::VideoCapture` open/read/rewind logic with `VideoFrameSource`.

- [ ] **Step 5: Verify GREEN**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
```

Expected: tests pass and full target builds.

- [ ] **Step 6: Commit**

```bash
git add edge_node/frame_source.hpp edge_node/frame_source.cpp edge_node/CMakeLists.txt edge_node/tests/app_config_event_logger_test.cpp edge_node/main_app.cpp
git commit -m "refactor: extract video frame source"
```

---

### Task 5: Extract TensorRT Detector

**Files:**
- Create: `edge_node/trt_detector.hpp`
- Create: `edge_node/trt_detector.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/main_app.cpp`

- [ ] **Step 1: Move detector interface**

Create `edge_node/trt_detector.hpp`:

```cpp
#pragma once

#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "domain.hpp"

class TensorRTDefectDetector {
public:
    TensorRTDefectDetector(const std::string& engine_path,
                           float defect_threshold,
                           int defect_class_id);
    ~TensorRTDefectDetector();

    TensorRTDefectDetector(const TensorRTDefectDetector&) = delete;
    TensorRTDefectDetector& operator=(const TensorRTDefectDetector&) = delete;

    bool ready() const;
    std::vector<DetectionBox> infer(cv::Mat& frame);

private:
    class Impl;
    Impl* impl_;
};
```

- [ ] **Step 2: Move implementation out of `main_app.cpp`**

Move the current anonymous `TensorRTDefectDetector` implementation from `main_app.cpp` into `trt_detector.cpp`.

Keep:

- `Logger gLogger`,
- TensorRT runtime/engine/context ownership,
- CUDA stream and buffers,
- input/output binding lookup,
- `infer()` behavior,
- RAII cleanup.

Use the public `DetectionBox` from `domain.hpp`.

- [ ] **Step 3: Wire CMake**

Add `trt_detector.cpp` only to the full `tapevision_edge_node` target, not to the CPU test target.

- [ ] **Step 4: Verify build**

Run:

```bash
cmake --build . --target tapevision_edge_node
```

Expected: full target builds. TensorRT deprecation warnings are acceptable if they match existing warnings.

- [ ] **Step 5: Commit**

```bash
git add edge_node/trt_detector.hpp edge_node/trt_detector.cpp edge_node/CMakeLists.txt edge_node/main_app.cpp
git commit -m "refactor: isolate TensorRT detector"
```

---

### Task 6: Extract Pipeline App and Reduce `main_app.cpp`

**Files:**
- Create: `edge_node/pipeline_app.hpp`
- Create: `edge_node/pipeline_app.cpp`
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/main_app.cpp`

- [ ] **Step 1: Add pipeline app interface**

Create `edge_node/pipeline_app.hpp`:

```cpp
#pragma once

#include <atomic>

#include "app_config.hpp"

class PipelineApp {
public:
    PipelineApp(const AppConfig& config, std::atomic<bool>& running);

    int run();

private:
    const AppConfig config_;
    std::atomic<bool>& running_;
};
```

- [ ] **Step 2: Move thread orchestration**

Create `edge_node/pipeline_app.cpp` and move these responsibilities from `main_app.cpp`:

- mount-point warning,
- frame configuration validation,
- frame interval calculation,
- object pool creation,
- inference queue and storage queue creation,
- metrics,
- watchdog registration/start/shutdown,
- detector construction,
- camera thread,
- inference thread,
- storage thread,
- pending retry thread,
- queue and pool shutdown,
- thread joins,
- final metrics logging.

Keep the implementation readable by splitting loops into file-local helper functions:

```cpp
void run_camera_loop(...);
void run_inference_loop(...);
void run_storage_loop(...);
void run_pending_retry_loop(...);
```

Use the modules extracted in earlier tasks:

- `VideoFrameSource`
- `normalize_frame`
- `TensorRTDefectDetector`
- `decide_defect`
- `StorageService`

- [ ] **Step 3: Reduce `main_app.cpp`**

After this task, `main_app.cpp` should contain only:

```cpp
#include "app_config.hpp"
#include "pipeline_app.hpp"

#include <atomic>
#include <csignal>

namespace {

std::atomic<bool> g_running(true);

void handle_signal(int) {
    g_running.store(false);
}

}  // namespace

int main() {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    const AppConfig config = load_config();
    log_config(config);

    PipelineApp app(config, g_running);
    return app.run();
}
```

- [ ] **Step 4: Wire CMake**

Add `pipeline_app.cpp` to full target only.

- [ ] **Step 5: Verify**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
wc -l edge_node/main_app.cpp
```

Expected:

- tests pass,
- full target builds,
- `main_app.cpp` is roughly 40 lines or less.

- [ ] **Step 6: Commit**

```bash
git add edge_node/pipeline_app.hpp edge_node/pipeline_app.cpp edge_node/CMakeLists.txt edge_node/main_app.cpp
git commit -m "refactor: move pipeline orchestration into PipelineApp"
```

---

### Task 7: Clean Tests and CMake Boundaries

**Files:**
- Modify: `edge_node/CMakeLists.txt`
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`

- [ ] **Step 1: Group test sections by module**

Reorder test functions in `app_config_event_logger_test.cpp` into this order:

```text
pipeline_runtime tests
defect_filter tests
frame_preprocessor tests
app_config tests
event_logger tests
evidence_store tests
storage_service tests
pending_defect_store tests
frame_source tests
```

- [ ] **Step 2: Confirm CPU test target avoids CUDA/TensorRT**

In `edge_node/CMakeLists.txt`, ensure `tapevision_edge_node_tests` does not include:

```text
trt_detector.cpp
pipeline_app.cpp
cuda_pipeline.cu
tensorrtx/yolov8/*
```

- [ ] **Step 3: Verify**

Run:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
```

Expected: tests pass and full target builds.

- [ ] **Step 4: Commit**

```bash
git add edge_node/CMakeLists.txt edge_node/tests/app_config_event_logger_test.cpp
git commit -m "test: organize edge node module tests"
```

---

### Task 8: Update Docs for New Code Shape

**Files:**
- Modify: `README.md`
- Modify: `docs/architecture.md`
- Modify: `docs/reproduction-notes.md`
- Modify: `docs/interview-qa.md`
- Modify: `docs/cpp-backend-interview-guide.md`
- Modify: `infra/README.md`
- Modify: `infra/PRODUCTION.md`

- [ ] **Step 1: Update architecture wording**

Use this flow consistently:

```text
frame_source -> frame_preprocessor -> trt_detector -> defect_filter -> storage_service -> pending recovery
```

- [ ] **Step 2: Update interview guide links**

Replace links that point to old `main_app.cpp` internals with links to:

```text
frame_source.cpp
frame_preprocessor.cpp
trt_detector.cpp
defect_filter.cpp
storage_service.cpp
pipeline_app.cpp
evidence_store.cpp
pending_defect_store.cpp
event_logger.cpp
```

- [ ] **Step 3: Verify no stale concepts remain**

Run:

```bash
rg -n "Seaweed|seaweed|StreamUploader|stream_uploader|TV_SEAWEED|UploadResult|object_url|上传|future\\.get" README.md docs infra edge_node -S
```

Expected: matches only in third-party `edge_node/cpp-httplib` if the search includes it; active project docs and self-owned code should not mention the removed concepts.

- [ ] **Step 4: Commit**

```bash
git add README.md docs/architecture.md docs/reproduction-notes.md docs/interview-qa.md docs/cpp-backend-interview-guide.md infra/README.md infra/PRODUCTION.md
git commit -m "docs: align guide with readable edge node modules"
```

---

### Task 9: Adversarial Review and Final Verification

**Files:**
- Modify only files needed to fix review findings.

- [ ] **Step 1: Run full verification**

Run from `edge_node/build`:

```bash
cmake --build . --target tapevision_edge_node_tests && ./tapevision_edge_node_tests
cmake --build . --target tapevision_edge_node
```

Expected:

- `app_config_event_logger_test passed`
- `[100%] Built target tapevision_edge_node`

- [ ] **Step 2: Measure file sizes**

Run:

```bash
wc -l edge_node/main_app.cpp edge_node/pipeline_app.cpp edge_node/storage_service.cpp edge_node/trt_detector.cpp
```

Expected:

- `main_app.cpp` is small enough to read as a composition root.
- No extracted module is obviously carrying unrelated responsibilities.

- [ ] **Step 3: Run stale concept scan**

Run:

```bash
rg -n "Seaweed|seaweed|StreamUploader|stream_uploader|TV_SEAWEED|UploadResult|object_url|上传|future\\.get" README.md docs/architecture.md docs/reproduction-notes.md docs/interview-qa.md docs/cpp-backend-interview-guide.md infra edge_node -S
```

Expected:

- No matches in active self-owned code or docs.
- Matches in third-party `edge_node/cpp-httplib` are acceptable if the scan includes that directory.

- [ ] **Step 4: Review against adversarial checklist**

Create a short review note in the final response covering:

```text
main_app.cpp composition root: pass/fail
unnecessary abstractions introduced: pass/fail
storage path readable without TensorRT: pass/fail
confirmed defect persistence: pass/fail
docs match code: pass/fail
tests cover failure paths: pass/fail
```

Fix serious failures before reporting completion.

- [ ] **Step 5: Final commit**

If review fixes were needed:

```bash
git add <fixed files>
git commit -m "fix: address readable rewrite review findings"
```

If no review fixes were needed, do not create an empty commit.
