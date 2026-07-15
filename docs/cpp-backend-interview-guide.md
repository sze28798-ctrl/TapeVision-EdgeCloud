# TapeVision C++ 后端面试准备

这份文档按“你面试时最可能被问到什么”来组织，不按知识点难度堆术语。

建议用法：

1. 先把 **核心必背 12 题** 练熟。
2. 每题先看 **先用人话理解**，不要一上来背专业词。
3. 再练 **你可以这样答**，这是面试里能直接说出口的版本。
4. 最后点 **项目代码在哪里**，确认这不是空话。

回答边界：

- 这个仓库是个人复现，不是公司生产源码。
- 不要虚构真实产线数据、生产准确率、FPS、成本收益。
- 可以说“我当前复现版做到了什么”和“如果生产化我会怎么改”。

## 一、核心必背 12 题

### 1. 面试官可能问：你这个项目是做什么的？你主要做了什么？

**先用人话理解**

这题不是让你背技术栈，而是让你讲清楚：业务背景是什么、你复现了哪条链路、你个人主要做了哪些工程工作。

**你可以这样答**

这是一个电子元器件包装材料纸带缺陷检测的个人复现项目。真实实习场景是工业外观检测，但原始产线数据、相机环境和公司代码不能公开，所以我用视频连续帧模拟相机输入，复现边缘侧处理链路。

我主要做的是 C++ 边缘节点工程：采集线程持续读帧，推理线程接 TensorRT 做检测，存储线程把缺陷证据图写到 MinIO/S3，把事件索引写到 MySQL，再通过 Redis 发事件通知。如果图片、索引或通知写入失败，会把图片和元数据保存到本地 pending spool，后台线程后续重试。

**专业一点再补一句**

这个项目更偏 C++ 后端和边缘计算工程，不是模型训练项目。重点是并发流水线、资源管理、证据存储和失败恢复。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L162)：采集线程读取视频帧。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L227)：推理线程处理帧。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L289)：存储线程处理缺陷证据。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L265)：pending 重试线程。

**如果他继续追问**

- 问：你做的是算法吗？
- 答：不是重点做训练。我重点做的是模型接入后的工程链路，包括队列、线程、对象池、证据存储和失败恢复。

### 2. 面试官可能问：这个仓库和你实习的真实项目是什么关系？

**先用人话理解**

这题是在查真实性。你要主动说清楚：真实的是业务背景和参与方向，仓库是个人复现，不是公司源码。

**你可以这样答**

实习里的真实场景是电子元器件包装材料外观缺陷检测，我接触较多的是纸带方向。这个仓库是我后来为了复盘工程链路写的个人复现版。

原始图片、相机、光源、采集卡和生产代码都不能公开，所以我没有放进仓库。复现版保留的是我能解释和验证的工程问题，比如视频连续输入、TensorRT 推理接入、有界队列、对象池、证据图片存储、事件索引和失败重试。

**专业一点再补一句**

我不会用这个仓库声称生产准确率，只把它作为边缘侧工程链路的复现和面试展示材料。

**项目代码在哪里**

- [reproduction-notes.md](reproduction-notes.md#L1)：项目复现边界说明。
- [app_config.cpp](../edge_node/app_config.cpp#L9)：默认视频、engine、pending、MinIO、MySQL、Redis 等复现配置。

**如果他继续追问**

- 问：怎么证明你确实做过？
- 答：我会通过解释业务约束、工程取舍、失败边界和当前不足来证明，而不是依赖敏感数据。

### 3. 面试官可能问：这个项目最能体现你 C++ 后端能力的地方是什么？

**先用人话理解**

不要只说“我用了 TensorRT”。调用模型只是项目的一部分，真正像后端的是：连续输入来了，系统怎么不爆内存、不无限延迟、失败后不丢证据。

**你可以这样答**

我觉得最能体现 C++ 后端能力的不是单次模型调用，而是有限资源下的并发流水线和故障恢复。

视频帧是连续来的，图像对象又很大，所以我用对象池控制同时在系统里流转的图像数量；推理队列是有容量的，满了会丢最旧的待推理帧来限制延迟；已经识别为缺陷的帧进入存储队列后不能随便丢，写 MinIO 证据图、MySQL 索引或 Redis 通知失败时会先落 pending，再由后台线程恢复。

**专业一点再补一句**

这里涉及 RAII、移动语义、条件变量、有界队列、背压和 at-least-once 恢复语义，和 C++ 后端服务面对的问题比较接近。

**项目代码在哪里**

- [ObjectPoolBuffer](../edge_node/object_pool_buffer.hpp#L35)：对象池提前准备固定数量对象。
- [BlockingQueue](../edge_node/pipeline_runtime.hpp#L103)：有界阻塞队列。
- [push_drop_oldest](../edge_node/pipeline_runtime.hpp#L123)：推理队列满时丢最旧任务。
- [PendingDefectStore](../edge_node/pending_defect_store.cpp#L132)：失败证据落盘。

**如果他继续追问**

- 问：这不就是模型加保存图片吗？
- 答：单帧看起来是这样，但连续运行时要处理积压、内存、线程退出和失败恢复，这些是工程价值。

### 4. 面试官可能问：你为什么要用对象池？直接 new 图像不行吗？

**先用人话理解**

图像很大，连续来帧时频繁申请和释放大块内存会抖动，也不好控制内存上限。对象池就是提前准备一批图像缓冲，循环借用。

**你可以这样答**

可以直接创建图像，但这个项目是连续帧处理，一帧 1920 x 1080 的 BGR 图像大约 6MB。如果每帧都重新分配大块内存，可能带来内存抖动，也不容易控制同时在系统里的帧数量。

所以我用 `ObjectPoolBuffer<cv::Mat>` 提前创建固定数量的图像对象。采集线程从池里借一张图，读入视频帧后交给推理队列；后续处理结束，图像会自动归还对象池。

**专业一点再补一句**

对象池不一定让所有场景都更快，但它能减少大对象反复分配，并给在途帧数量一个明确上限。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L141)：创建 `ObjectPoolBuffer<cv::Mat>`。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L35)：对象池构造时预创建对象。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L65)：`acquire()` 借出对象。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L101)：`release()` 归还对象。

**如果他继续追问**

- 问：对象池越大越好吗？
- 答：不是。太小会阻塞，太大会占内存，并允许更多任务堆在系统里。

### 5. 面试官可能问：对象池借出去的图像，是怎么自动还回池子的？

**先用人话理解**

这里的关键是自定义删除器。普通 `unique_ptr` 析构会删除对象；你的 `unique_ptr` 析构时不是删除，而是调用 `release()` 还回池子。

**你可以这样答**

对象池内部真正拥有这些图像对象，保存在 `storage_` 里。外部调用 `acquire()` 时，只是从可用队列里拿一个指针出来，包装成 `unique_ptr<T, CustomDeleter>`。

这个自定义删除器保存了对象池指针。外部 `unique_ptr` 离开作用域时，删除器不会 `delete ptr`，而是调用 `pool_->release(ptr)`，把对象重新放回可用队列。

**专业一点再补一句**

所以这里的 `unique_ptr` 表达的是“临时独占使用权”，不是底层对象的真正所有权。真正所有权仍在对象池的 `storage_`。

**项目代码在哪里**

- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L18)：`CustomDeleter`。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L33)：`Ptr` 是带自定义删除器的 `unique_ptr`。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L73)：从可用队列拿对象。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L75)：返回带删除器的 `Ptr`。

**看代码时抓这几行**

```cpp
void operator()(T* ptr) const noexcept {
    if (pool_ && ptr) {
        pool_->release(ptr);
    }
}
```

**如果他继续追问**

- 问：这个设计有什么风险？
- 答：对象池必须比所有借出的 `Ptr` 活得更久，否则删除器里的池指针会悬空。

### 6. 面试官可能问：RAII 是什么？你项目里哪里用了？

**先用人话理解**

RAII 就是“资源交给对象管”。对象创建时拿资源，对象销毁时自动释放资源。这样不用每个失败分支都手写释放。

**你可以这样答**

RAII 的核心是把资源生命周期绑定到 C++ 对象生命周期。比如文件对象离开作用域会自动关闭，`unique_ptr` 离开作用域会自动释放或归还资源，类的析构函数可以统一释放 CUDA 和 TensorRT 资源。

在我的项目里，CUDA stream、CUDA 显存、TensorRT runtime、Watchdog 线程、池化图像和文件写入都有“拿了就要还”的需求。如果每个 `return false` 或 `continue` 分支都手动释放，很容易漏掉，所以我尽量用 RAII 管理。

**专业一点再补一句**

RAII 不是“用了智能指针”这么简单，它是一种把资源清理放进析构函数的资源管理方式。

**项目代码在哪里**

- [trt_detector.cpp](../edge_node/trt_detector.cpp#L52)：`TensorRTDefectDetector` 析构时释放 CUDA/TensorRT 资源。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L18)：池化对象通过自定义删除器归还。
- [watchdog_handler.cpp](../edge_node/watchdog_handler.cpp#L10)：Watchdog 析构时停止线程。

**如果他继续追问**

- 问：RAII 能保证绝对不泄漏吗？
- 答：不能。前提是资源真的被 RAII 对象接管，并且对象生命周期设计正确。

### 7. 面试官可能问：为什么 FrameContext 只能移动，不能复制？

**先用人话理解**

一帧图像在流水线里应该只有一个“当前拥有者”。采集交给推理，推理再交给存储。复制会让所有权变乱。

**你可以这样答**

`FrameContext` 持有池化图像的 `unique_ptr`，代表当前阶段对这一帧图像的独占使用权。采集线程构造任务后，通过 `std::move` 放入推理队列；推理后如果有缺陷，再移动到存储队列。

如果允许复制，就可能出现多个上下文指向同一张图，谁负责归还对象池、谁可以修改图像都会不清楚。而且图像很大，深拷贝成本也高。

**专业一点再补一句**

移动语义表达的是资源所有权转移，这和流水线任务传递很匹配。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L30)：`FrameContext` 持有 `MatPtr`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L41)：允许移动构造和移动赋值。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L44)：禁止复制。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L204)：采集线程移动图像到推理队列。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L258)：推理线程移动缺陷任务到存储队列。

**如果他继续追问**

- 问：为什么不直接传 `cv::Mat`？
- 答：`cv::Mat` 复制通常是浅拷贝，底层数据可能共享，生命周期和修改语义容易混乱。

### 8. 面试官可能问：为什么这个队列要用 mutex 和 condition_variable？

**先用人话理解**

`mutex` 负责“别同时改乱队列”，`condition_variable` 负责“没事做时睡觉，别空转烧 CPU”。

**你可以这样答**

队列是多个线程共享的，比如采集线程往推理队列放，推理线程从推理队列取；推理线程又往存储队列放，存储线程再取。队列里的容器、大小和关闭状态必须作为一个整体保护，否则会产生数据竞争。

条件变量用来让线程等待。队列空时消费者睡眠，等生产者放入数据后再被唤醒；队列满时生产者也可以等待消费者取走数据。这样不用一直循环查询，避免 CPU 空转。

**专业一点再补一句**

`mutex` 保护共享状态一致性，`condition_variable` 负责等待和唤醒。

**项目代码在哪里**

- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L112)：`push()` 等待队列非满。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L143)：`pop()` 等待队列非空。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L200)：队列、锁、条件变量和关闭状态。

**如果他继续追问**

- 问：为什么不用 atomic 保护队列？
- 答：队列操作涉及容器、大小和关闭状态，不是单个整数更新，atomic 不够。

### 9. 面试官可能问：为什么线程被唤醒后，还要再检查队列是不是空的？

**先用人话理解**

被唤醒不等于条件满足。条件变量只是“叫醒你”，不是“保证队列有东西”。

**你可以这样答**

条件变量的唤醒只表示线程应该重新检查条件，不保证条件已经满足。比如多个消费者同时被唤醒，可能其中一个先拿走了任务，另一个醒来时队列又空了。C++ 也允许虚假唤醒，也就是没有业务条件满足时 `wait` 也可能返回。

所以要使用带谓词的等待，比如“队列关闭或者队列非空”。醒来后如果条件不满足，`wait` 会继续睡；只有条件满足才继续执行。

**专业一点再补一句**

谓词等待本质上是把“能不能继续执行”的判断和条件变量绑定起来，避免醒来后错误访问空队列。

**项目代码在哪里**

- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L114)：生产者等待“关闭或队列非满”。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L145)：消费者等待“关闭或队列非空”。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L171)：超时等待也使用谓词。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L67)：对象池等待“shutdown 或有可用对象”。

**看代码时抓这几行**

```cpp
cv_not_empty_.wait(lock, [this]() {
    return closed_ || !queue_.empty();
});
```

**如果他继续追问**

- 问：醒了不就说明有数据了吗？
- 答：不是。醒了只说明要重新检查，真正条件还要看共享状态。

### 10. 面试官可能问：推理队列满了，为什么丢旧帧，而不是卡住采集？

**先用人话理解**

这是实时检测。旧帧越积越多，系统看到的画面会越来越落后。丢旧帧是为了控制延迟。

**你可以这样答**

视频输入是连续的。如果推理速度跟不上，还让采集线程一直阻塞，系统处理的画面会越来越旧，实时性会变差。对在线检测来说，处理最新帧通常比补处理很久以前的帧更有价值。

所以推理队列满时，我选择丢掉最旧的待推理帧，把新帧放进去。这是一个背压策略：不让队列无限增长，用少量丢帧换延迟上界。

**专业一点再补一句**

背压不是加速处理，而是在下游处理不过来时限制上游，防止内存和延迟失控。

**项目代码在哪里**

- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L123)：`push_drop_oldest()`。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L130)：队列满时 `queue_.pop()` 丢最旧。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L204)：采集线程使用丢最旧策略。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L207)：记录丢帧指标。

**如果他继续追问**

- 问：会不会丢掉有缺陷的帧？
- 答：会有风险。这是实时性和完整性的取舍。但这个策略只用于推理前的原始帧，已经识别为缺陷的任务不会这样丢。

### 11. 面试官可能问：已经识别出缺陷的图片，写入失败了怎么办？

**先用人话理解**

不能只打印日志。已经发现缺陷了，证据图要尽量保住，所以失败时先落 pending，后面再重试。

**你可以这样答**

对象存储、数据库、Redis 或本地磁盘都可能临时失败。如果失败后直接丢掉，已经识别出来的缺陷证据就没了。我的做法是把证据图和必要元数据写到本地 pending spool，变成一个可重试任务。

pending 元数据里保存 frame id、置信度、类别、对象名和图片路径。后台线程周期性扫描 pending，重新写入 MinIO 证据图、MySQL 事件索引和 Redis 通知。

**专业一点再补一句**

这是用持久化 pending 兜底存储故障，恢复语义更接近 at-least-once。

**项目代码在哪里**

- [storage_service.cpp](../edge_node/storage_service.cpp#L97)：证据图写入失败。
- [storage_service.cpp](../edge_node/storage_service.cpp#L99)：保存 pending。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L132)：pending 根目录。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L161)：写 pending 图片。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L176)：写 pending 元数据。

**如果他继续追问**

- 问：pending 会不会无限增长？
- 答：当前复现版还缺磁盘上限、保留时间和告警，这是生产化需要补的。

### 12. 面试官可能问：证据图片和索引到底存在哪里？

**先用人话理解**

三类数据分开存。图片很大，放对象存储；事件要查询，放数据库；通知和热点状态，放 Redis；失败恢复放边缘本地磁盘。

**你可以这样答**

正常路径下，缺陷证据图按 S3 对象语义写到 MinIO，事件索引写到 MySQL，Redis 负责发布新缺陷事件或保存热状态。MySQL 里只保存 `image_uri`，例如 `s3://tapevision-evidence/defect_frame_xxx.jpg`，不直接保存图片二进制。

默认构建为了减少依赖，`storage_backends.cpp` 里用本地 replay 文件模拟这些外部系统：MinIO 是对象目录，MySQL 是 SQL replay 日志，Redis 是 stream command replay 日志。项目也提供了 `TAPEVISION_USE_REAL_STORAGE_CLIENTS=ON` 模式，会编译 `storage_backends_sdk.cpp`，用 AWS SDK for C++ S3Client 连接 MinIO/S3，用 MySQL Connector/C++ 写事件 upsert，用 hiredis 发 Redis `XADD`。

**专业一点再补一句**

准确说法是“项目按 MinIO + MySQL + Redis 的职责划分建模”，默认 replay 便于本地编译，SDK 模式用于真实服务接入。

**项目代码在哪里**

- [storage_service.cpp](../edge_node/storage_service.cpp#L83)：组织“证据图 -> 事件索引 -> Redis 通知”的顺序。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L88)：默认 replay 适配器。
- [storage_backends_sdk.cpp](../edge_node/storage_backends_sdk.cpp#L200)：真实 SDK 适配器。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L132)：本地 pending spool。

**如果他继续追问**

- 问：MinIO、MySQL 或 Redis 异常怎么办？
- 答：任一步失败都会转入 pending，保存图片和元数据，后台重试。生产环境还需要补磁盘上限、告警、重试退避和幂等键。

## 二、进阶追问 8 题

### 13. 面试官可能问：为什么存储队列不能也像推理队列一样满了就丢？

**先用人话理解**

推理前的帧只是候选输入，丢了影响实时性和召回；但存储队列里的已经是缺陷事件，丢了就是丢证据。

**你可以这样答**

推理队列里的是还没确认是否有缺陷的原始帧，满了丢旧帧是为了控制实时延迟。但存储队列里的任务已经被模型判定为缺陷，包含证据图、置信度和类别。如果这个阶段也丢，等于系统发现了缺陷却没有保存证据。

所以存储队列使用普通阻塞 `push`。证据图、MySQL 索引或 Redis 通知失败时，也不是直接丢，而是写 pending 后重试。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L252)：只有缺陷帧才进入存储队列。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L258)：存储队列使用普通 `push()`。
- [storage_service.cpp](../edge_node/storage_service.cpp#L97)：证据写入失败后转 pending。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L137)：pending 持久化入口。

### 14. 面试官可能问：队列关闭时，怎么保证线程不会一直卡住？

**先用人话理解**

关闭队列时，要把等待中的线程都叫醒，让它们发现“不会再有数据了”，然后退出。

**你可以这样答**

如果消费者正在等队列非空，而程序准备退出，以后不会再有生产者放数据，那消费者就可能一直睡。所以 `close()` 会设置 `closed_ = true`，然后 `notify_all()` 唤醒等待在非空和非满条件变量上的线程。

线程醒来后，谓词里包含 `closed_`，所以能继续往下走；如果队列已经空了，就返回 `Closed` 或 false，上层循环就能退出。

**项目代码在哪里**

- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L185)：`close()` 设置关闭状态。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L190)：唤醒两个条件变量。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L175)：区分 `Closed`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L224)：采集结束后关闭推理队列。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L262)：推理结束后关闭存储队列。

### 15. 面试官可能问：计数器能用 atomic，为什么队列还要用 mutex？

**先用人话理解**

单个数字加一适合 atomic；队列是多个状态一起变，不能只靠 atomic。

**你可以这样答**

`PipelineMetrics` 里的 captured、inferred、dropped 这些都是独立计数器，只做统计，不参与复杂控制逻辑，所以用 `std::atomic<uint64_t>` 就够了。

但队列不是一个单独变量。入队、出队、判断空满、修改关闭状态要作为一个整体保持一致，否则多个线程会把容器状态改乱。所以队列仍然需要 mutex。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L55)：`PipelineMetrics`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L66)：指标使用 atomic。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L200)：队列状态使用 mutex。
- [watchdog_handler.hpp](../edge_node/watchdog_handler.hpp#L36)：Watchdog 运行标志是 atomic，但心跳状态仍由 mutex 保护。

### 16. 面试官可能问：写 pending 元数据时，为什么先写 tmp 再 rename？

**先用人话理解**

为了避免重启后读到半截文件。

**你可以这样答**

如果直接写最终的 `.pending` 文件，进程可能在写到一半时崩溃。下次启动扫描 pending 目录时，可能把这个半成品当成完整任务。

所以我先写 `.tmp` 临时文件，写完并关闭后，再 `rename` 成正式的 `.pending` 文件。扫描逻辑只认 `.pending`，不认 `.tmp`。

**专业一点再补一句**

这是常见的文件发布方式：先写临时文件，完整后再原子改名，降低读到半成品的风险。

**项目代码在哪里**

- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L155)：正式元数据路径。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L156)：临时元数据路径。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L168)：写 `.tmp`。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L189)：`rename` 成 `.pending`。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L215)：扫描时只处理 `.pending`。

### 17. 面试官可能问：如果写证据成功后程序崩了，会不会重复？

**先用人话理解**

会有可能重复。当前策略优先保证不漏，所以是 at-least-once，不是 exactly-once。

**你可以这样答**

当前 pending 恢复流程是：先写 MinIO 证据图片，再写 MySQL 事件索引，再发 Redis 通知，最后清理 pending。只有这几步都完成，任务才算结束。如果中间崩溃，pending 还在，后续会重试。

这能减少遗漏，但不能保证完全不重复。比如证据图片已经写成功，程序在写 MySQL 前崩溃，重试时可能再次写同一个对象。或者 MySQL 已写成功，清理 pending 前崩溃，重试时可能再次写事件或再次发 Redis 通知。

**专业一点再补一句**

对象存储、数据库、Redis 和本地 pending 清理不是同一个事务，所以当前语义是 at-least-once。

**项目代码在哪里**

- [storage_service.cpp](../edge_node/storage_service.cpp#L142)：重试时重新写证据图片。
- [storage_service.cpp](../edge_node/storage_service.cpp#L168)：三步成功后清理 pending。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L128)：默认 replay SQL 也写出 `event_id` 和 upsert 语义。

### 18. 面试官可能问：如果要避免重复对象和重复事件，你会怎么改？

**先用人话理解**

给每个缺陷事件一个稳定 ID。重试时用同一个 ID，已经写过就不要再写一遍。

**你可以这样答**

我会给每个缺陷事件生成一个稳定的 `event_id`，例如设备 ID、帧号、时间窗口和检测框信息的组合哈希。证据图片用固定文件名或对象 key，重试时写到同一个位置；事件存储换成数据库，使用 `event_id` 做唯一键或 upsert。

这样同一个任务执行多次，最终效果也接近执行一次。当前 MySQL 写入已经按 `event_id` upsert 设计；Redis 通知仍是 at-least-once，生产消费者需要按 `event_id` 去重。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L302)：当前对象名含时间戳和 frame id。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L128)：MySQL replay SQL 写出 `event_id` 和 `ON DUPLICATE KEY UPDATE`。
- [storage_backends_sdk.cpp](../edge_node/storage_backends_sdk.cpp#L286)：真实 MySQL Connector/C++ 模式创建 `event_id` 主键并 upsert。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L160)：Redis 事件携带 `event_id`，供消费者去重。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L176)：pending 元数据里没有稳定 `event_id`。

### 19. 面试官可能问：为什么把 MinIO、MySQL、Redis 封装成适配器？

**先用人话理解**

主流程不应该到处散落“怎么连 MinIO、怎么拼 SQL、怎么发 Redis”。主流程只应该表达业务顺序：先保存证据，再写索引，再发通知。

**你可以这样答**

我把存储拆成三个很窄的适配器：`MinioEvidenceStore` 负责证据图，`MySqlEventStore` 负责事件索引，`RedisEventQueue` 负责通知。`StorageService` 只关心调用顺序和失败兜底，不关心具体客户端细节。

当前默认实现为了本地可编译，用 replay 文件模拟外部系统。真实客户端实现放在 `storage_backends_sdk.cpp`，通过 CMake 开关启用，只替换适配器内部，不把 SDK 细节塞回流水线主逻辑。

**项目代码在哪里**

- [storage_service.cpp](../edge_node/storage_service.cpp#L83)：主流程调用三个存储适配器。
- [storage_backends.hpp](../edge_node/storage_backends.hpp#L17)：三个适配器的接口。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L88)：默认 replay 实现。
- [storage_backends_sdk.cpp](../edge_node/storage_backends_sdk.cpp#L200)：真实客户端实现。

### 20. 面试官可能问：既然有 MinIO、MySQL、Redis，为什么还要 pending 重试？

**先用人话理解**

外部服务不是永远可用。网络抖动、服务重启、权限、磁盘、JPEG 编码、数据库写入、Redis 写入都可能失败。

**你可以这样答**

证据图片已经被识别为缺陷后，我不希望一次外部存储失败就直接丢证据。所以正常路径写 MinIO、MySQL、Redis，任何一步失败都会把证据图和元数据写入本地 pending spool，后台线程后续重试。

生产化时还要继续补：pending 磁盘上限、保留时间、错误分类、退避策略和告警。当前复现版先保证“识别出的缺陷证据不要因为一次失败直接消失”。

**项目代码在哪里**

- [storage_service.cpp](../edge_node/storage_service.cpp#L97)：证据写入失败后转 pending。
- [storage_service.cpp](../edge_node/storage_service.cpp#L105)：索引或通知写入失败后转 pending。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L137)：保存失败存储任务。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L265)：后台 pending 重试线程。

## 三、了解即可 5 题

### 21. 面试官可能问：图像对象池大概占多少内存？为什么启动时要校验？

**先用人话理解**

一帧图像很大，对象池容量乘上单帧大小就是一笔固定内存。配置错了要尽早失败。

**你可以这样答**

BGR 8 位图像可以粗略按 `width * height * 3` 估算。默认 1920 x 1080 一帧约 6MB，16 帧仅像素数据就接近 95MB，还不包括 OpenCV 元数据、JPEG 编码临时内存和 TensorRT 显存。

所以启动时会校验帧宽高、对象池容量、像素上限和估算内存。如果配置明显不合理，程序直接启动失败，而不是运行中 OOM。

**项目代码在哪里**

- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L49)：校验帧尺寸和对象池估算内存。
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L71)：计算 `frame_bytes` 和 `frame_pool_bytes`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L82)：启动时调用校验。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L103)：超过预算直接返回错误。

### 22. 面试官可能问：对象池析构时如果还有图像没还回来，会怎样？

**先用人话理解**

有风险。因为借出的 `unique_ptr` 删除器里保存了对象池指针，池先销毁，指针就悬空。

**你可以这样答**

当前对象池有一个前提：对象池必须比所有借出的对象活得更久。因为自定义删除器里保存的是 `ObjectPoolBuffer*`。如果池先析构，外部 `unique_ptr` 后面再析构时还会调用 `pool_->release(ptr)`，这个 `pool_` 就已经无效了。

主流程里通过关闭队列、停止线程并 `join`，确保任务先释放，再让对象池退出作用域。

**项目代码在哪里**

- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L21)：删除器保存 `ObjectPoolBuffer*`。
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L61)：对象池析构时 shutdown。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L337)：主流程先 shutdown pool 和队列。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L340)：再 join 线程。

### 23. 面试官可能问：写图片、写 MySQL、发 Redis、清理 pending 各阶段崩溃分别会怎样？

**先用人话理解**

pending 还在就会重试；边界位置崩溃可能重复，但一般不会直接漏掉 pending 任务。

**你可以这样答**

写图片前或写图片中崩溃，pending 仍在，重启后会重新写图片。图片写成功但 MySQL 写入前崩溃，证据图可能已经存在，但 pending 仍在，重试可能重复写同名对象。MySQL 写入成功但 Redis 通知前崩溃，重试可能重复写索引。Redis 通知成功但 pending 清理前崩溃，重试可能重复通知。

清理过程中崩溃时，代码先把 `.pending` 改名为 `.recovered`，表示 MinIO、MySQL、Redis 都已经完成，只剩本地清理。下次扫描会继续清理这个完成标记。

**项目代码在哪里**

- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L245)：恢复完成后清理 pending。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L256)：先改名为 `.recovered`。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L90)：下次扫描时清理 `.recovered` 标记。

### 24. 面试官可能问：如果要看系统瓶颈，你会看哪些指标？

**先用人话理解**

不要猜。看每个阶段的耗时、队列长度、失败数和 pending 积压。

**你可以这样答**

我会按阶段拆：采集、预处理、推理、证据绘制、JPEG 编码、MinIO 写入、MySQL 写入、Redis 写入、pending 恢复。每个阶段记录耗时、吞吐和错误数。

当前代码已有一些基础计数，比如 captured、inferred、dropped_before_infer、stored_defects、pending_defects、recovered_defects，也打印推理延迟和队列大小。但还缺正式的指标导出、P95/P99、对象池可用数和 pending 最老任务年龄。

**项目代码在哪里**

- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L55)：`PipelineMetrics`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L207)：采集计数。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L242)：推理耗时。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L244)：打印推理延迟和队列大小。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L354)：退出时打印汇总指标。

### 25. 面试官可能问：如果要生产化，你会怎么改？

**先用人话理解**

不要一上来说“微服务”。先拆模块、补监控、补幂等、补磁盘保护，再替换真实相机和数据库。

**你可以这样答**

当前复现版已经把入口、流水线编排、视频输入、预处理、TensorRT 检测、缺陷过滤和存储服务拆开了。生产化下一步我会继续拆更细的 worker 边界，比如 CaptureWorker、InferenceWorker、StorageWorker、RetryWorker、MetricsExporter。

第二步补可靠性和可观测性：结构化日志、指标导出、pending 磁盘上限、重试退避、事件幂等键。第三步再替换真实相机 SDK、真实 MinIO/MySQL/Redis 客户端、对象存储鉴权和部署监控。

**项目代码在哪里**

- [main_app.cpp](../edge_node/main_app.cpp#L17)：当前主程序只负责入口和启动 `PipelineApp`。
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L128)：`PipelineApp` 编排运行时流水线。
- [app_config.cpp](../edge_node/app_config.cpp#L114)：配置加载已独立。
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L88)：证据图、事件索引和 Redis 通知已独立成适配器。
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L132)：pending 存储已独立。
- [improvement-roadmap.md](improvement-roadmap.md#L1)：后续改进方向。

## 面试前快速检查

最应该先练熟的讲法：

```text
frame_source -> frame_preprocessor -> trt_detector -> defect_filter -> storage_service -> pending recovery
```

不要说：

- “这是公司完整生产系统。”
- “这个仓库证明了生产准确率。”
- “存储完全异步不会阻塞。”
- “当前已经 exactly-once。”
- “用了对象池所以一定高性能。”

常用代码入口：

- [main_app.cpp](../edge_node/main_app.cpp#L17)
- [pipeline_app.cpp](../edge_node/pipeline_app.cpp#L128)
- [frame_source.cpp](../edge_node/frame_source.cpp#L28)
- [frame_preprocessor.cpp](../edge_node/frame_preprocessor.cpp#L20)
- [trt_detector.cpp](../edge_node/trt_detector.cpp#L35)
- [defect_filter.cpp](../edge_node/defect_filter.cpp#L5)
- [storage_service.cpp](../edge_node/storage_service.cpp#L83)
- [pipeline_runtime.hpp](../edge_node/pipeline_runtime.hpp#L103)
- [object_pool_buffer.hpp](../edge_node/object_pool_buffer.hpp#L13)
- [storage_backends.cpp](../edge_node/storage_backends.cpp#L88)
- [event_logger.cpp](../edge_node/event_logger.cpp#L8)
- [pending_defect_store.cpp](../edge_node/pending_defect_store.cpp#L132)
