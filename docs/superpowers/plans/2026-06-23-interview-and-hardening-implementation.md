# TapeVision Interview Portfolio and Hardening Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn TapeVision EdgeCloud into a credible interview portfolio project while hardening the small set of runtime configuration issues most likely to be challenged in technical interviews.

**Architecture:** Keep the existing edge-node pipeline intact: video-frame capture simulation, bounded inference queue, TensorRT detector, storage queue, SeaweedFS upload, JuiceFS event index, and pending upload retry. Add documentation around the reproduction boundary, then make paper-tape detection parameters configurable through `AppConfig` without large refactoring.

**Tech Stack:** C++14, CUDA/TensorRT, OpenCV, cpp-httplib, SeaweedFS, JuiceFS, Bash infra scripts, Markdown docs.

---

## Execution Notes

- The current workspace is not a valid Git repository: `git status --short` returns `fatal: not a git repository (or any of the parent directories): .git`.
- Do not run `git init`, delete `.git`, or otherwise repair Git unless the user explicitly asks.
- Each task still includes a commit step. If Git remains unavailable, run `git status --short`, confirm the same fatal error, and record that the commit was skipped because the repository metadata is missing.
- Keep code changes narrow. Do not delete `third_party`, `edge_node/tensorrtx`, build outputs, or runtime data in this plan.

## File Structure

- Create `docs/reproduction-notes.md`: honest boundary between internship context and personal reproduction.
- Create `docs/interview-qa.md`: concise HR and technical interview answers in Chinese.
- Create `docs/architecture.md`: architecture and data-flow explanation.
- Create `docs/improvement-roadmap.md`: known gaps and future hardening path.
- Modify `README.md`: fix broken docs link and point readers to the new docs.
- Modify `edge_node/app_config.hpp`: add runtime fields and default constants.
- Modify `edge_node/app_config.cpp`: parse and log new numeric environment variables.
- Modify `edge_node/main_app.cpp`: consume the new config fields in capture, inference filtering, and queue setup.
- Modify `edge_node/tests/app_config_event_logger_test.cpp`: extend config tests for new fields and invalid fallback behavior.

---

### Task 1: Add Interview Documentation

**Files:**
- Create: `docs/reproduction-notes.md`
- Create: `docs/interview-qa.md`
- Create: `docs/architecture.md`
- Create: `docs/improvement-roadmap.md`
- Modify: `README.md`

- [ ] **Step 1: Create `docs/reproduction-notes.md`**

Use this exact file content:

```markdown
# 复现说明与边界

## 项目背景

TapeVision EdgeCloud 来源于 2024 年 5 月到 8 月实习期间接触的电子元器件包装材料外观缺陷检测场景。原始业务覆盖纸带、胶带、塑料载带、离型膜等材料，本仓库重点复现个人负责和最熟悉的纸带检测链路。

## 为什么使用视频帧

原始生产数据和相机环境没有包含在个人仓库中，原因包括：

- 生产图像属于公司数据，不适合也不应该放入个人项目。
- 原始相机、光源、产线触发和采集卡环境无法在个人机器上完整复刻。
- 秋招项目更适合展示可解释的工程链路，而不是依赖无法公开的数据来源。

当前版本使用视频文件中的连续帧模拟工业相机输入。它不能证明生产准确率，但可以复现边缘侧数据流：采集、预处理、TensorRT 推理、缺陷过滤、证据图保存、事件索引和失败重试。

## 当前复现了什么

- 视频帧模拟连续相机流。
- 固定容量对象池减少大图像反复分配。
- 有界推理队列提供背压，推理积压时丢弃最旧帧，优先保证延迟。
- TensorRT YOLOv8 engine 执行边缘侧推理。
- 当前复现版包含默认置信度阈值，并保留默认缺陷类别策略（`-1` 表示不限制类别）；本轮硬化会把阈值和类别策略暴露为运行时配置。
- 缺陷证据图上传 SeaweedFS。
- 轻量事件索引写入 JuiceFS 挂载目录下的 `defect_db.csv`。
- 上传失败时落盘到 `pending_defects/` 并后台重试。

## 没有声称什么

- 没有声称仓库中的样例视频或帧就是原始工业生产数据。
- 没有声称当前阈值已经由完整验证集校准。
- 没有声称 `defect_db.csv` 是生产级高并发数据库。
- 没有声称复现版等同于原公司的完整生产系统。

## 面试时的推荐表述

实习项目是真实的电子元器件包装材料外观缺陷检测，我个人重点做的是纸带方向。由于原始生产数据和相机环境无法保留，也不适合放在个人仓库里，所以这个仓库是个人复现版。当前用视频帧模拟连续相机输入，重点复现边缘侧工程链路：TensorRT 推理、有界队列和背压、证据图片存储、事件索引、失败持久化和部署脚本。
```

- [ ] **Step 2: Create `docs/interview-qa.md`**

Use this exact file content:

```markdown
# 面试问答准备

## HR 可能会问

### 这个项目是真实实习项目吗？

实习场景是真实的，做的是电子元器件包装材料外观缺陷检测。我个人重点负责纸带方向。这个仓库不是公司原始代码和数据，而是我为了秋招复盘做的个人复现版。

### 为什么仓库里用视频，不是工业相机图片？

原始生产数据和相机环境不能放进个人仓库。视频帧在这里用来模拟连续相机流，目的是展示边缘侧处理链路，而不是伪装成原始生产数据。

### 你个人主要做了什么？

可以重点讲三块：

- 纸带缺陷检测链路的边缘侧推理流程。
- 推理和存储解耦，包括有界队列、背压、异步上传。
- 缺陷证据和事件索引的保存，以及上传失败后的本地持久化和重试。

## 技术面可能会问

### 阈值为什么是 0.80？

当前 `0.80` 是复现版演示默认值，用于减少演示中的低置信度误报。生产项目里不应该拍脑袋定阈值，而应该基于验证集按漏检率、误检率和产线复判成本做校准。本轮硬化会把阈值接到 `TV_DEFECT_THRESHOLD`；在此之前它仍是代码中的演示默认值，后续可按验证集调整。

### 为什么推理队列满了要丢最旧帧？

产线边缘检测更关注实时性。如果推理跟不上采集，继续堆积旧帧会让报警越来越滞后。丢弃最旧待推理帧可以让系统尽快处理较新的画面，把延迟控制在上界内。代价是极端过载时会牺牲完整性，所以生产版还需要监控丢帧率并触发告警。

### SeaweedFS 和 JuiceFS 分别用来做什么？

SeaweedFS 存证据图片这类高频对象数据，适合边缘侧热数据写入。JuiceFS 提供类 POSIX 的共享挂载目录，当前用于保存轻量事件索引和 pending 缺陷恢复数据。运行配置来自环境变量，`defect_db.csv` 中只保存图片引用，不保存图片二进制。

### 为什么不用数据库？

当前复现版为了降低部署复杂度，用 CSV 表示轻量事件索引。生产环境中，如果有多设备并发写、查询、复判流转和权限管理，应该替换为 PostgreSQL、ClickHouse 或时序/日志系统。

### `cuda_pipeline.cu` 为什么没有在主流程使用？

它是自定义 CUDA 预处理实验模块，当前主链路使用 tensorrtx 的预处理以保持和 YOLOv8 TensorRT 示例路径一致。本轮不强行接入，避免在没有完整回归验证的情况下改变推理输入行为。

### 这个项目最大的不足是什么？

主要不足是缺少原始数据和完整验证集，所以不能证明生产准确率。当前项目重点展示工程链路。后续最应该补的是数据集版本管理、标注规范、阈值校准报告、误检漏检分析和真实相机 SDK 输入。
```

- [ ] **Step 3: Create `docs/architecture.md`**

Use this exact file content:

````markdown
# 架构说明

## 总体链路

```mermaid
flowchart LR
    A[视频帧输入<br/>模拟相机流] --> B[ObjectPoolBuffer<br/>复用 cv::Mat]
    B --> C[有界推理队列<br/>满时丢最旧帧]
    C --> D[TensorRT YOLOv8 推理]
    D --> E{是否缺陷}
    E -- 否 --> F[只更新指标]
    E -- 是 --> G[有界存储队列]
    G --> H[绘制证据图]
    H --> I[SeaweedFS]
    I --> J[JuiceFS 中的 defect_db.csv]
    H --> K[上传失败 pending_defects]
    K --> L[后台重试]
    L --> I
```

## 边缘节点线程

- `mock_camera`：读取视频帧，模拟工业相机连续输入，完成通道和尺寸归一化。
- `trt_inference`：执行 TensorRT 推理，按当前默认置信度阈值和类别策略过滤结果；本轮硬化会把这两个值接到运行时配置。
- `async_storage`：绘制证据图，上传 SeaweedFS，写事件索引。
- `pending_retry_thread`：周期性重试本地 pending 缺陷事件。
- `WatchdogHandler`：监控关键线程是否长时间没有心跳。

## 背压策略

推理队列容量有限。当采集速度高于推理速度时，系统丢弃最旧的待推理帧，而不是无限排队。这样做的目标是保证边缘报警的实时性。生产环境需要把丢帧数纳入监控。

## 存储策略

- 图片二进制写入 SeaweedFS。
- `defect_db.csv` 只记录时间、帧号、状态、类别、置信度、图片 URL 和对象名。
- SeaweedFS 上传失败时，证据图和元数据写入 `pending_defects/`，后台线程恢复后补传。

## 配置入口

当前已实现的运行时环境变量：

- `TV_VIDEO_PATH`
- `TV_ENGINE_PATH`
- `TV_LAKE_PATH`
- `TV_SEAWEED_MASTER_HOST`
- `TV_SEAWEED_MASTER_PORT`
- `TV_LOOP_VIDEO`

本轮硬化计划接入的运行时环境变量：

- `TV_DEFECT_THRESHOLD`
- `TV_DEFECT_CLASS_ID`
- `TV_FRAME_WIDTH`
- `TV_FRAME_HEIGHT`
- `TV_FRAME_FPS`
- `TV_FRAME_POOL_CAPACITY`
- `TV_INFER_QUEUE_CAPACITY`
- `TV_STORAGE_QUEUE_CAPACITY`
````

- [ ] **Step 4: Create `docs/improvement-roadmap.md`**

Use this exact file content:

```markdown
# 后续改进路线

## 数据和模型

- 建立纸带缺陷类别定义，例如破损、脏污、毛边、孔位异常、压痕等。
- 补充数据集版本管理，区分训练集、验证集、测试集和困难样本集。
- 用验证集校准 `TV_DEFECT_THRESHOLD`，输出误检率、漏检率和 PR 曲线。
- 保存模型转换链路：训练权重、ONNX、TensorRT engine、输入尺寸、类别表。

## 输入源

- 增加真实工业相机 SDK 输入适配层。
- 记录曝光、光源、触发模式、线速和帧率。
- 支持视频、图片目录、相机三种输入源切换。

## 边缘稳定性

- 将丢帧率、推理延迟、上传失败数、pending 队列长度暴露为监控指标。
- 为 pending 缺陷增加保留时间和磁盘上限。
- 增加告警：连续上传失败、推理超时、队列长期满载、挂载点异常。

## 存储和查询

- 将 `defect_db.csv` 替换为 PostgreSQL、ClickHouse 或日志系统。
- 增加复判状态、班次、设备 ID、材料批次和缺陷类别名称。
- 为证据图片增加生命周期策略，区分热数据和归档数据。

## 代码结构

- 将 `main_app.cpp` 拆分为 capture、inference、storage、metrics 四个模块。
- 把 `BlockingQueue` 提取成可测试的通用组件。
- 明确 `cuda_pipeline.cu` 的定位：接入主链路或移动到实验目录。
```

- [ ] **Step 5: Update `README.md` docs section**

Replace the current `Evidence and Reproduction Notes` section with:

```markdown
## Evidence and Reproduction Notes

This repository is a personal reproduction, not a copy of company data or production code. Use these docs for interview preparation and technical review:

- [Reproduction notes](docs/reproduction-notes.md)
- [Architecture](docs/architecture.md)
- [Interview Q&A](docs/interview-qa.md)
- [Improvement roadmap](docs/improvement-roadmap.md)
```

- [ ] **Step 6: Verify documentation links**

Run:

```bash
test -f docs/reproduction-notes.md
test -f docs/interview-qa.md
test -f docs/architecture.md
test -f docs/improvement-roadmap.md
rg -n "docs/复现说明与运行证据" README.md docs/reproduction-notes.md docs/interview-qa.md docs/architecture.md docs/improvement-roadmap.md
```

Expected:

- The four `test -f` commands exit with status 0.
- `rg` exits with status 1 and prints no matches.

- [ ] **Step 7: Commit or record Git blockage**

Run:

```bash
git status --short
```

Expected in the current workspace:

```text
fatal: not a git repository (or any of the parent directories): .git
```

Do not commit if this fatal error appears. Record in the final implementation summary that the documentation task could not be committed because Git metadata is missing.

---

### Task 2: Extend AppConfig Tests First

**Files:**
- Modify: `edge_node/tests/app_config_event_logger_test.cpp`
- Later implementation files: `edge_node/app_config.hpp`, `edge_node/app_config.cpp`

- [ ] **Step 1: Add `<cmath>` include and float helper**

In `edge_node/tests/app_config_event_logger_test.cpp`, add this include with the other standard includes:

```cpp
#include <cmath>
```

Add this helper inside the anonymous namespace:

```cpp
bool nearly_equal(float lhs, float rhs) {
    return std::fabs(lhs - rhs) < 0.0001f;
}
```

- [ ] **Step 2: Replace config test with expanded expectations**

Replace `test_load_config_reads_environment_and_falls_back_on_invalid_values()` with:

```cpp
void test_load_config_reads_environment_and_falls_back_on_invalid_values() {
    setenv("TV_VIDEO_PATH", "/tmp/tapevision/video.mp4", 1);
    setenv("TV_ENGINE_PATH", "/tmp/tapevision/model.engine", 1);
    setenv("TV_LAKE_PATH", "/tmp/tapevision/lake", 1);
    setenv("TV_SEAWEED_MASTER_HOST", "10.0.0.7", 1);
    setenv("TV_SEAWEED_MASTER_PORT", "not-a-port", 1);
    setenv("TV_LOOP_VIDEO", "yes", 1);
    setenv("TV_DEFECT_THRESHOLD", "0.73", 1);
    setenv("TV_DEFECT_CLASS_ID", "2", 1);
    setenv("TV_FRAME_WIDTH", "1280", 1);
    setenv("TV_FRAME_HEIGHT", "720", 1);
    setenv("TV_FRAME_FPS", "25", 1);
    setenv("TV_FRAME_POOL_CAPACITY", "9", 1);
    setenv("TV_INFER_QUEUE_CAPACITY", "3", 1);
    setenv("TV_STORAGE_QUEUE_CAPACITY", "5", 1);

    const AppConfig config = load_config();

    expect_true(config.video_path == "/tmp/tapevision/video.mp4", "video path comes from environment");
    expect_true(config.engine_path == "/tmp/tapevision/model.engine", "engine path comes from environment");
    expect_true(config.lake_path == "/tmp/tapevision/lake", "lake path comes from environment");
    expect_true(config.seaweed_master_host == "10.0.0.7", "SeaweedFS host comes from environment");
    expect_true(config.seaweed_master_port == kSeaweedMasterPort, "invalid port falls back to default");
    expect_true(config.loop_video_input, "yes parses as true");
    expect_true(nearly_equal(config.defect_threshold, 0.73f), "defect threshold comes from environment");
    expect_true(config.defect_class_id == 2, "defect class id comes from environment");
    expect_true(config.frame_width == 1280, "frame width comes from environment");
    expect_true(config.frame_height == 720, "frame height comes from environment");
    expect_true(config.frame_fps == 25, "frame fps comes from environment");
    expect_true(config.frame_pool_capacity == 9U, "frame pool capacity comes from environment");
    expect_true(config.infer_queue_capacity == 3U, "infer queue capacity comes from environment");
    expect_true(config.storage_queue_capacity == 5U, "storage queue capacity comes from environment");

    setenv("TV_DEFECT_THRESHOLD", "bad-threshold", 1);
    setenv("TV_DEFECT_CLASS_ID", "bad-class", 1);
    setenv("TV_FRAME_WIDTH", "0", 1);
    setenv("TV_FRAME_HEIGHT", "-1", 1);
    setenv("TV_FRAME_FPS", "0", 1);
    setenv("TV_FRAME_POOL_CAPACITY", "0", 1);
    setenv("TV_INFER_QUEUE_CAPACITY", "0", 1);
    setenv("TV_STORAGE_QUEUE_CAPACITY", "0", 1);

    const AppConfig fallback = load_config();
    expect_true(nearly_equal(fallback.defect_threshold, kDefectThreshold),
                "invalid defect threshold falls back to default");
    expect_true(fallback.defect_class_id == kDefectClassId, "invalid defect class id falls back to default");
    expect_true(fallback.frame_width == kFrameWidth, "invalid frame width falls back to default");
    expect_true(fallback.frame_height == kFrameHeight, "invalid frame height falls back to default");
    expect_true(fallback.frame_fps == kFrameFps, "invalid frame fps falls back to default");
    expect_true(fallback.frame_pool_capacity == kFramePoolCapacity,
                "invalid frame pool capacity falls back to default");
    expect_true(fallback.infer_queue_capacity == kInferQueueCapacity,
                "invalid infer queue capacity falls back to default");
    expect_true(fallback.storage_queue_capacity == kStorageQueueCapacity,
                "invalid storage queue capacity falls back to default");

    unsetenv("TV_VIDEO_PATH");
    unsetenv("TV_ENGINE_PATH");
    unsetenv("TV_LAKE_PATH");
    unsetenv("TV_SEAWEED_MASTER_HOST");
    unsetenv("TV_SEAWEED_MASTER_PORT");
    unsetenv("TV_LOOP_VIDEO");
    unsetenv("TV_DEFECT_THRESHOLD");
    unsetenv("TV_DEFECT_CLASS_ID");
    unsetenv("TV_FRAME_WIDTH");
    unsetenv("TV_FRAME_HEIGHT");
    unsetenv("TV_FRAME_FPS");
    unsetenv("TV_FRAME_POOL_CAPACITY");
    unsetenv("TV_INFER_QUEUE_CAPACITY");
    unsetenv("TV_STORAGE_QUEUE_CAPACITY");
}
```

- [ ] **Step 3: Run tests to verify this fails before implementation**

Run:

```bash
cmake --build edge_node/build
```

Expected before implementation:

- Build fails because `AppConfig` has no new fields and default constants such as `kDefectThreshold` are not declared in `app_config.hpp`.

- [ ] **Step 4: Commit or record Git blockage**

Run:

```bash
git status --short
```

Expected in the current workspace:

```text
fatal: not a git repository (or any of the parent directories): .git
```

Do not commit if this fatal error appears.

---

### Task 3: Implement Config Parsing

**Files:**
- Modify: `edge_node/app_config.hpp`
- Modify: `edge_node/app_config.cpp`
- Test: `edge_node/tests/app_config_event_logger_test.cpp`

- [ ] **Step 1: Update `edge_node/app_config.hpp`**

Replace the file content with:

```cpp
#pragma once

#include <cstddef>
#include <string>

extern const char* const kVideoPath;
extern const char* const kYoloV8EnginePath;
extern const char* const kLakePath;
extern const char* const kSeaweedMasterHost;
extern const int kSeaweedMasterPort;
extern const bool kLoopVideoInput;
extern const float kDefectThreshold;
extern const int kDefectClassId;
extern const int kFrameWidth;
extern const int kFrameHeight;
extern const int kFrameFps;
extern const std::size_t kFramePoolCapacity;
extern const std::size_t kInferQueueCapacity;
extern const std::size_t kStorageQueueCapacity;

struct AppConfig {
    std::string video_path;
    std::string engine_path;
    std::string lake_path;
    std::string seaweed_master_host;
    int seaweed_master_port;
    bool loop_video_input;
    float defect_threshold;
    int defect_class_id;
    int frame_width;
    int frame_height;
    int frame_fps;
    std::size_t frame_pool_capacity;
    std::size_t infer_queue_capacity;
    std::size_t storage_queue_capacity;
};

AppConfig load_config();
void log_config(const AppConfig& config);
```

- [ ] **Step 2: Add default constants in `edge_node/app_config.cpp`**

After the existing `kLoopVideoInput` constant, add:

```cpp
const float kDefectThreshold = 0.80f;
const int kDefectClassId = -1;
const int kFrameWidth = 1920;
const int kFrameHeight = 1080;
const int kFrameFps = 30;
const std::size_t kFramePoolCapacity = 16;
const std::size_t kInferQueueCapacity = 4;
const std::size_t kStorageQueueCapacity = 8;
```

- [ ] **Step 3: Add bounded parsing helpers in `edge_node/app_config.cpp`**

Add `#include <cerrno>` and `#include <cstddef>` with the existing includes.

Replace `env_int_or_default` with:

```cpp
int env_int_or_default(const char* name, int default_value, int min_value, int max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < min_value || parsed > max_value) {
        std::cerr << "[Config] invalid integer for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return static_cast<int>(parsed);
}
```

Add these helpers after `env_int_or_default`:

```cpp
std::size_t env_size_or_default(const char* name,
                                std::size_t default_value,
                                std::size_t min_value,
                                std::size_t max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < min_value || parsed > max_value) {
        std::cerr << "[Config] invalid size for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return static_cast<std::size_t>(parsed);
}

float env_float_or_default(const char* name, float default_value, float min_value, float max_value) {
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') {
        return default_value;
    }

    errno = 0;
    char* end = nullptr;
    const float parsed = std::strtof(value, &end);
    if (errno != 0 || end == value || *end != '\0' || parsed < min_value || parsed > max_value) {
        std::cerr << "[Config] invalid float for " << name << ": " << value
                  << ", using " << default_value << std::endl;
        return default_value;
    }
    return parsed;
}
```

- [ ] **Step 4: Update `load_config()`**

Replace the body of `load_config()` with:

```cpp
AppConfig load_config() {
    AppConfig config;
    config.video_path = env_or_default("TV_VIDEO_PATH", kVideoPath);
    config.engine_path = env_or_default("TV_ENGINE_PATH", kYoloV8EnginePath);
    config.lake_path = env_or_default("TV_LAKE_PATH", kLakePath);
    config.seaweed_master_host = env_or_default("TV_SEAWEED_MASTER_HOST", kSeaweedMasterHost);
    config.seaweed_master_port = env_int_or_default("TV_SEAWEED_MASTER_PORT", kSeaweedMasterPort, 1, 65535);
    config.loop_video_input = env_bool_or_default("TV_LOOP_VIDEO", kLoopVideoInput);
    config.defect_threshold = env_float_or_default("TV_DEFECT_THRESHOLD", kDefectThreshold, 0.0f, 1.0f);
    config.defect_class_id = env_int_or_default("TV_DEFECT_CLASS_ID", kDefectClassId, -1, 10000);
    config.frame_width = env_int_or_default("TV_FRAME_WIDTH", kFrameWidth, 1, 16384);
    config.frame_height = env_int_or_default("TV_FRAME_HEIGHT", kFrameHeight, 1, 16384);
    config.frame_fps = env_int_or_default("TV_FRAME_FPS", kFrameFps, 1, 240);
    config.frame_pool_capacity =
        env_size_or_default("TV_FRAME_POOL_CAPACITY", kFramePoolCapacity, 1, 1024);
    config.infer_queue_capacity =
        env_size_or_default("TV_INFER_QUEUE_CAPACITY", kInferQueueCapacity, 1, 1024);
    config.storage_queue_capacity =
        env_size_or_default("TV_STORAGE_QUEUE_CAPACITY", kStorageQueueCapacity, 1, 1024);
    return config;
}
```

- [ ] **Step 5: Update `log_config()`**

Append these lines before the closing brace of `log_config()`:

```cpp
    std::cerr << "[Config] defect_threshold=" << config.defect_threshold << std::endl;
    std::cerr << "[Config] defect_class_id=" << config.defect_class_id << std::endl;
    std::cerr << "[Config] frame_size=" << config.frame_width << "x" << config.frame_height << std::endl;
    std::cerr << "[Config] frame_fps=" << config.frame_fps << std::endl;
    std::cerr << "[Config] frame_pool_capacity=" << config.frame_pool_capacity << std::endl;
    std::cerr << "[Config] infer_queue_capacity=" << config.infer_queue_capacity << std::endl;
    std::cerr << "[Config] storage_queue_capacity=" << config.storage_queue_capacity << std::endl;
```

- [ ] **Step 6: Build and run config tests**

Run:

```bash
cmake --build edge_node/build
./edge_node/build/tapevision_edge_node_tests
```

Expected:

- Build succeeds.
- Test output ends with `app_config_event_logger_test passed`.

- [ ] **Step 7: Commit or record Git blockage**

Run:

```bash
git status --short
```

Expected in the current workspace:

```text
fatal: not a git repository (or any of the parent directories): .git
```

Do not commit if this fatal error appears.

---

### Task 4: Wire Config Into Main Pipeline

**Files:**
- Modify: `edge_node/main_app.cpp`
- Test: `edge_node/tests/app_config_event_logger_test.cpp`

- [ ] **Step 1: Remove now-configurable constants from `main_app.cpp`**

In the anonymous namespace, remove these constants:

```cpp
const int kFrameWidth = 1920;
const int kFrameHeight = 1080;
const int kFrameFps = 30;
const float kDefectThreshold = 0.80f;
const int kDefectClassId = -1;
const std::size_t kFramePoolCapacity = 16;
const std::size_t kInferQueueCapacity = 4;
const std::size_t kStorageQueueCapacity = 8;
```

Keep `kYoloV8OutputSize`.

- [ ] **Step 2: Add detector threshold fields**

Replace the `TensorRTDefectDetector` constructor declaration and initializer list with:

```cpp
    TensorRTDefectDetector(const std::string& engine_path, float defect_threshold, int defect_class_id)
        : runtime_(nullptr),
          engine_(nullptr),
          context_(nullptr),
          stream_(nullptr),
          output_buffer_host_(nullptr),
          model_bboxes_(0),
          defect_threshold_(defect_threshold),
          defect_class_id_(defect_class_id),
          initialized_(false) {
        device_buffers_[0] = nullptr;
        device_buffers_[1] = nullptr;
        initialized_ = initialize(engine_path);
    }
```

Add fields before `initialized_`:

```cpp
    float defect_threshold_;
    int defect_class_id_;
```

- [ ] **Step 3: Use detector threshold fields in inference filtering**

Inside `TensorRTDefectDetector::infer`, replace:

```cpp
            if (det.conf < kDefectThreshold) {
                continue;
            }
            if (kDefectClassId >= 0 && class_id != kDefectClassId) {
                continue;
            }
```

with:

```cpp
            if (det.conf < defect_threshold_) {
                continue;
            }
            if (defect_class_id_ >= 0 && class_id != defect_class_id_) {
                continue;
            }
```

- [ ] **Step 4: Use configured frame and queue sizes in `main()`**

Replace the pool and queue setup with:

```cpp
    ObjectPoolBuffer<cv::Mat> pool(config.frame_pool_capacity, [&config]() {
        return std::unique_ptr<cv::Mat>(new cv::Mat(config.frame_height, config.frame_width, CV_8UC3));
    });

    BlockingQueue<FrameContext> infer_queue(config.infer_queue_capacity);
    BlockingQueue<FrameContext> storage_queue(config.storage_queue_capacity);
```

Replace detector construction with:

```cpp
    TensorRTDefectDetector detector(config.engine_path, config.defect_threshold, config.defect_class_id);
```

- [ ] **Step 5: Use configured FPS and frame geometry in capture thread**

Inside the camera thread, replace:

```cpp
        const std::chrono::milliseconds frame_interval(1000 / kFrameFps);
```

with:

```cpp
        const std::chrono::milliseconds frame_interval(1000 / config.frame_fps);
```

Replace:

```cpp
            if (frame->cols != kFrameWidth || frame->rows != kFrameHeight || frame->type() != CV_8UC3) {
                cv::resize(*frame, *frame, cv::Size(kFrameWidth, kFrameHeight));
            }
```

with:

```cpp
            if (frame->cols != config.frame_width || frame->rows != config.frame_height || frame->type() != CV_8UC3) {
                cv::resize(*frame, *frame, cv::Size(config.frame_width, config.frame_height));
            }
```

- [ ] **Step 6: Use configured threshold for frame state**

Inside the inference thread, replace:

```cpp
            if (ctx.confidence >= kDefectThreshold) {
                ctx.state = FrameState::HasDefect;
            }
```

with:

```cpp
            if (ctx.confidence >= config.defect_threshold) {
                ctx.state = FrameState::HasDefect;
            }
```

- [ ] **Step 7: Build and run tests**

Run:

```bash
cmake --build edge_node/build
./edge_node/build/tapevision_edge_node_tests
```

Expected:

- Build succeeds.
- Test output ends with `app_config_event_logger_test passed`.

- [ ] **Step 8: Check for removed hard-coded constants**

Run:

```bash
rg -n "kFrameWidth|kFrameHeight|kFrameFps|kDefectThreshold|kDefectClassId|kFramePoolCapacity|kInferQueueCapacity|kStorageQueueCapacity" edge_node/main_app.cpp
```

Expected:

- `rg` exits with status 1 and prints no matches.

- [ ] **Step 9: Commit or record Git blockage**

Run:

```bash
git status --short
```

Expected in the current workspace:

```text
fatal: not a git repository (or any of the parent directories): .git
```

Do not commit if this fatal error appears.

---

### Task 5: Final Verification and Summary

**Files:**
- Verify all modified files.

- [ ] **Step 1: Run full available verification**

Run:

```bash
cmake --build edge_node/build
./edge_node/build/tapevision_edge_node_tests
rg -n "docs/复现说明与运行证据" README.md docs/reproduction-notes.md docs/interview-qa.md docs/architecture.md docs/improvement-roadmap.md
rg -n "/home/WD24301037" README.md docs edge_node/app_config.cpp infra/production.env.example infra/PRODUCTION.md
```

Expected:

- Build succeeds.
- Tests print `app_config_event_logger_test passed`.
- The first `rg` prints no matches and exits with status 1.
- The second `rg` may still find existing default paths in `edge_node/app_config.cpp` and infra examples. That is acceptable for this pass because the docs now present env vars as the normal run path, and the design explicitly keeps path cleanup as a narrow fallback issue rather than a broad dependency relocation.

- [ ] **Step 2: Inspect implementation diff without Git**

If Git is unavailable, run:

```bash
find docs -maxdepth 3 -type f | sort
sed -n '1,220p' edge_node/app_config.hpp
sed -n '1,260p' edge_node/app_config.cpp
sed -n '1,720p' edge_node/main_app.cpp
sed -n '1,260p' edge_node/tests/app_config_event_logger_test.cpp
```

Expected:

- New docs exist under `docs/`.
- `AppConfig` contains the new fields.
- `main_app.cpp` uses `config.*` for threshold, class id, frame dimensions, FPS, and queue capacities.
- Tests cover valid new env values and invalid fallback behavior.

- [ ] **Step 3: Prepare final user summary**

Final summary must include:

- New documentation files created.
- Runtime parameters made configurable.
- Tests run and result.
- Git commit skipped because the workspace is not a valid Git repository, if still true.
- Any verification not run, with the reason.

---

## Self-Review Checklist

- Spec coverage: documentation, config hardening, tests, README link repair, and main pipeline wiring are each covered by a task.
- Placeholder scan: the plan contains no unresolved markers, no unspecified implementation steps, and no generic "handle edge cases" instructions.
- Type consistency: config field names are `defect_threshold`, `defect_class_id`, `frame_width`, `frame_height`, `frame_fps`, `frame_pool_capacity`, `infer_queue_capacity`, and `storage_queue_capacity` in tests, headers, implementation, and main pipeline.
