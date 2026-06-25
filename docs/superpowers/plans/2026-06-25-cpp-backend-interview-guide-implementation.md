# C++ Backend Interview Guide Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Create a 25-question Chinese C++ backend interview guide grounded in the real TapeVision EdgeCloud implementation.

**Architecture:** Keep the existing short `docs/interview-qa.md` unchanged and add a separate long-form guide. Organize the guide into five fixed modules, use one consistent six-part template per question, and link the guide from README so it is easy to find.

**Tech Stack:** Markdown, Bash verification commands, Git.

---

## File Structure

- Create `docs/cpp-backend-interview-guide.md`: the complete 25-question guide.
- Modify `README.md`: add the guide to the existing evidence and interview-document list.
- Reference, without modifying, the relevant C++ sources under `edge_node/`.

### Task 1: Establish the Source-of-Truth Map

**Files:**
- Read: `edge_node/object_pool_buffer.hpp`
- Read: `edge_node/pipeline_runtime.hpp`
- Read: `edge_node/stream_uploader.hpp`
- Read: `edge_node/stream_uploader.cpp`
- Read: `edge_node/pending_defect_store.hpp`
- Read: `edge_node/pending_defect_store.cpp`
- Read: `edge_node/event_logger.hpp`
- Read: `edge_node/event_logger.cpp`
- Read: `edge_node/watchdog_handler.hpp`
- Read: `edge_node/watchdog_handler.cpp`
- Read: `edge_node/main_app.cpp`

- [ ] **Step 1: Verify the symbols used by the guide exist**

Run:

```bash
rg -n \
  "class ObjectPoolBuffer|class BlockingQueue|enum class QueuePopResult|class StreamUploader|class PendingDefectStore|class EventLogger|class WatchdogHandler|future\\.get|push_drop_oldest|mark_uploaded|retry_pending_uploads" \
  edge_node \
  -g '*.{cpp,hpp}'
```

Expected:

- Matches exist for every named class or behavior.
- `future.get()` appears in the storage path.
- `push_drop_oldest` appears in the inference path.
- pending retry and cleanup behavior is visible in `main_app.cpp` and `pending_defect_store.cpp`.

- [ ] **Step 2: Record the facts the guide must preserve**

Use these facts when writing every answer:

```text
Input is video-frame simulation, not retained company production data.
ObjectPoolBuffer eagerly owns a fixed number of reusable objects.
Its unique_ptr custom deleter returns an object to the pool.
BlockingQueue supports close-aware waiting and distinct pop outcomes.
The inference queue may drop the oldest item to bound latency.
The storage queue does not intentionally drop accepted defect evidence.
StreamUploader has a worker thread, but the storage thread waits on future.get().
Normal evidence objects go to SeaweedFS.
Event rows and pending recovery files live under TV_LAKE_PATH.
Pending recovery is at-least-once and may create duplicates at failure boundaries.
CSV is a reproduction-level event index, not a production concurrent database.
The repository contains no defensible production accuracy or throughput numbers.
```

### Task 2: Write Questions 1-15

**Files:**
- Create: `docs/cpp-backend-interview-guide.md`

- [ ] **Step 1: Add the document introduction and usage guidance**

Start the file with:

```markdown
# TapeVision C++ 后端面试题库

本文面向 C++ 后端、Linux 后端、边缘计算和基础架构方向的校招面试。答案基于当前仓库的真实实现，不包含未经验证的准确率、吞吐量或延迟数据。

## 使用方法

- 先练习“参考回答”，把每题控制在 1 至 2 分钟。
- 再阅读“答案解析”，理解原理和技术取舍。
- 使用“常见追问”检查自己能否继续展开。
- 严格遵守“回答边界”，不要把个人复现版包装成公司生产系统。
```

- [ ] **Step 2: Add module one with exactly four questions**

Use these numbered titles:

```markdown
## 一、项目与个人贡献

### 1. [基础] 请用两分钟介绍这个项目，并说明你个人负责什么
### 2. [进阶] 这个仓库与实习期间的真实项目是什么关系
### 3. [进阶] 这个项目最值得体现 C++ 后端能力的部分是什么
### 4. [高压追问] 如果面试官认为这只是“调用模型加上传图片”，你怎么回应
```

For each question, include these exact subsection headings:

```markdown
**参考回答**

**答案解析**

**结合项目**

**常见追问**

**回答边界**
```

The answers must distinguish internship context from personal reproduction and must not claim the video is original production data.

- [ ] **Step 3: Add module two with exactly five questions**

Use these numbered titles:

```markdown
## 二、C++ 资源管理与对象池

### 5. [基础] 这个项目为什么使用 RAII 和智能指针
### 6. [进阶] ObjectPoolBuffer 中 unique_ptr 的自定义删除器是怎么工作的
### 7. [进阶] 为什么 FrameContext 设计成可移动对象，不能简单复制
### 8. [高压追问] 对象池析构时如果仍有对象被外部持有，会有什么风险
### 9. [进阶] 如何估算图像对象池的内存占用，为什么启动时要做容量校验
```

Required technical points:

```text
RAII binds cleanup to object lifetime.
The custom deleter returns the raw object to the owning pool instead of deleting it.
Moving FrameContext transfers unique ownership of the pooled frame.
The pool must outlive every checked-out pointer because the deleter refers back to the pool.
Approximate BGR frame memory is width * height * 3 bytes per frame, multiplied by pool capacity.
```

- [ ] **Step 4: Add module three with exactly six questions**

Use these numbered titles:

```markdown
## 三、多线程、队列与背压

### 10. [基础] BlockingQueue 为什么需要 mutex 和 condition_variable
### 11. [进阶] 条件变量为什么要使用谓词等待，什么是虚假唤醒
### 12. [进阶] 队列 close 后如何保证消费者不会永久阻塞
### 13. [进阶] 为什么推理队列满时丢最旧帧，而不是阻塞采集线程
### 14. [高压追问] 为什么存储队列不能照搬“丢最旧任务”的策略
### 15. [高压追问] atomic 能不能完全替代 mutex，项目中的指标为什么适合用 atomic
```

Required technical points:

```text
The mutex protects queue state and its invariants.
The condition variable avoids busy waiting.
The wait predicate must include data availability or closed state.
Close must notify blocked consumers.
Dropping old inference work bounds freshness latency but sacrifices completeness under overload.
Accepted defect evidence has stronger durability requirements than raw candidate frames.
Atomics fit independent counters; compound invariants still need a lock or another synchronization design.
```

- [ ] **Step 5: Run a structural check for questions 1-15**

Run:

```bash
test "$(rg -c '^### ([1-9]|1[0-5])\\. ' docs/cpp-backend-interview-guide.md)" -eq 15
test "$(rg -c '^\\*\\*参考回答\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 15
test "$(rg -c '^\\*\\*答案解析\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 15
test "$(rg -c '^\\*\\*结合项目\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 15
test "$(rg -c '^\\*\\*常见追问\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 15
test "$(rg -c '^\\*\\*回答边界\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 15
```

Expected: all commands exit 0.

- [ ] **Step 6: Commit questions 1-15**

```bash
git add docs/cpp-backend-interview-guide.md
git commit -m "docs: add core cpp backend interview questions"
```

### Task 3: Write Questions 16-25

**Files:**
- Modify: `docs/cpp-backend-interview-guide.md`

- [ ] **Step 1: Add module four with exactly five questions**

Use these numbered titles:

```markdown
## 四、文件存储与故障恢复

### 16. [进阶] 为什么上传失败后要先把证据图和元数据写入 pending 目录
### 17. [进阶] 写元数据时为什么采用临时文件再 rename 的方式
### 18. [高压追问] 为什么当前恢复语义是 at-least-once，而不是 exactly-once
### 19. [高压追问] 上传、写 CSV 和清理 pending 三个阶段分别崩溃会怎样
### 20. [高压追问] 如果要减少重复对象和重复事件，你会如何设计幂等机制
```

Required technical points:

```text
Pending persistence separates transient remote failure from evidence loss.
Writing and flushing a temporary metadata file before rename avoids exposing partial metadata as complete work.
At-least-once retries preserve evidence but allow duplicate side effects.
Failure windows must be analyzed separately for object upload, event append and local cleanup.
An idempotency key can be based on device, frame or capture identity and model version.
Database unique constraints, upserts and explicit state transitions can provide business-level deduplication.
```

- [ ] **Step 2: Add module five with exactly five questions**

Use these numbered titles:

```markdown
## 五、网络、性能与系统设计

### 21. [基础] SeaweedFS 和 JuiceFS 在项目中分别解决什么问题
### 22. [进阶] StreamUploader 有 worker 线程，为什么仍不能说上传完全异步
### 23. [进阶] HTTP 上传应该如何设置超时、重试和退避策略
### 24. [高压追问] 如何定位整个流水线的性能瓶颈并设计监控指标
### 25. [高压追问] 如果把当前程序改造成生产级 C++ 后端系统，你会如何拆分和演进
```

Required technical points:

```text
SeaweedFS stores evidence objects; TV_LAKE_PATH carries CSV and pending files and may be a JuiceFS mount.
future.get() blocks the storage consumer until the submitted upload completes.
Retries need bounded attempts, timeouts, backoff and idempotency awareness.
Measure stage latency, throughput, queue depth, drops, upload failures, pending depth and recovery age.
Production evolution should separate capture, inference, durable event ingestion, object storage and query/review concerns.
CSV should evolve to a transactional or analytical store according to access patterns.
```

- [ ] **Step 3: Add a final rapid-review section**

Append:

```markdown
## 面试前快速检查

- 能否在两分钟内讲清项目背景、个人贡献和复现边界。
- 能否画出采集、推理、存储和重试的数据流。
- 能否解释 RAII、移动语义、条件变量和有界队列。
- 能否分析任意一个崩溃时刻的数据状态。
- 能否明确说出当前实现的不足，而不是回避问题。
- 遇到性能数字追问时，先说明缺少正式压测，再给出测试方案。
- 遇到模型效果追问时，先说明缺少原始验证集，再说明应如何校准。
```

- [ ] **Step 4: Verify all 25 questions and templates**

Run:

```bash
test "$(rg -c '^### ([1-9]|1[0-9]|2[0-5])\\. ' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^\\*\\*参考回答\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^\\*\\*答案解析\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^\\*\\*结合项目\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^\\*\\*常见追问\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^\\*\\*回答边界\\*\\*$' docs/cpp-backend-interview-guide.md)" -eq 25
test "$(rg -c '^## 一、项目与个人贡献$' docs/cpp-backend-interview-guide.md)" -eq 1
test "$(rg -c '^## 二、C\\+\\+ 资源管理与对象池$' docs/cpp-backend-interview-guide.md)" -eq 1
test "$(rg -c '^## 三、多线程、队列与背压$' docs/cpp-backend-interview-guide.md)" -eq 1
test "$(rg -c '^## 四、文件存储与故障恢复$' docs/cpp-backend-interview-guide.md)" -eq 1
test "$(rg -c '^## 五、网络、性能与系统设计$' docs/cpp-backend-interview-guide.md)" -eq 1
```

Expected: all commands exit 0.

- [ ] **Step 5: Commit questions 16-25**

```bash
git add docs/cpp-backend-interview-guide.md
git commit -m "docs: complete cpp backend interview guide"
```

### Task 4: Add the Entry Point and Perform Final Review

**Files:**
- Modify: `README.md`
- Verify: `docs/cpp-backend-interview-guide.md`

- [ ] **Step 1: Add the guide to README**

In `README.md`, under `## Evidence and Reproduction Notes`, add:

```markdown
- [C++ backend interview guide](docs/cpp-backend-interview-guide.md)
```

Place it after the existing `Interview Q&A` link.

- [ ] **Step 2: Check accuracy-sensitive wording**

Run:

```bash
rg -n \
  "生产准确率|生产吞吐|零丢失|完全异步|exactly-once|恰好一次|原始工业数据" \
  docs/cpp-backend-interview-guide.md
```

Expected:

- Any occurrence appears only in a denial, limitation, comparison or proposed future improvement.
- The guide does not claim measured production performance, complete asynchronous upload, exactly-once recovery or original company data.

- [ ] **Step 3: Verify project references**

Run:

```bash
for symbol in \
  ObjectPoolBuffer \
  BlockingQueue \
  StreamUploader \
  PendingDefectStore \
  EventLogger \
  WatchdogHandler; do
  rg -q "$symbol" docs/cpp-backend-interview-guide.md
  rg -q "$symbol" edge_node -g '*.{cpp,hpp}'
done
```

Expected: all commands exit 0.

- [ ] **Step 4: Run final formatting and repository checks**

Run:

```bash
git diff --check
test "$(rg -c '^### ([1-9]|1[0-9]|2[0-5])\\. ' docs/cpp-backend-interview-guide.md)" -eq 25
rg -Fq "(docs/cpp-backend-interview-guide.md)" README.md
git status --short
```

Expected:

- `git diff --check` exits 0.
- The question count is 25.
- README contains the guide link.
- Only the intended documentation changes are shown.

- [ ] **Step 5: Commit the entry point**

```bash
git add README.md
git commit -m "docs: link cpp backend interview guide"
```

- [ ] **Step 6: Verify the final history and clean tree**

Run:

```bash
git status --short --branch
git log --oneline -4
```

Expected:

- The worktree is clean.
- The latest commits include the guide content and README entry.
