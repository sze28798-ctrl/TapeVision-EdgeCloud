# 架构说明

## 总体链路

```mermaid
flowchart LR
    A[frame_source<br/>模拟相机输入] --> B[frame_preprocessor<br/>BGR + 尺寸归一化]
    B --> C[ObjectPoolBuffer<br/>复用 cv::Mat]
    C --> D[有界推理队列<br/>满时丢最旧帧]
    D --> E[trt_detector<br/>TensorRT YOLOv8]
    E --> F[defect_filter<br/>阈值 + 类别策略]
    F -- 非缺陷 --> G[只更新指标]
    F -- 缺陷 --> H[storage_service<br/>绘制证据图并持久化]
    H --> I[MinIO / S3<br/>证据图片]
    H --> J[MySQL<br/>事件索引]
    H --> M[Redis<br/>事件通知 / 缓存]
    H --> K[local pending spool<br/>失败任务]
    K --> H
```

## 代码模块

主链路按这个顺序读最容易理解：

`frame_source -> frame_preprocessor -> trt_detector -> defect_filter -> storage_service -> pending recovery`

- `main_app.cpp`：只做入口，加载配置、注册退出信号并运行 `PipelineApp`。
- `pipeline_app.cpp`：组织对象池、有界队列、采集线程、推理线程、存储线程、pending 重试线程和优雅退出。
- `frame_source.cpp`：视频文件输入，模拟工业相机连续帧。
- `frame_preprocessor.cpp`：把输入帧归一化到推理需要的 BGR 尺寸。
- `trt_detector.cpp`：封装 TensorRT/CUDA/YOLOv8 资源和单帧推理。
- `defect_filter.cpp`：集中处理置信度阈值和类别过滤规则。
- `storage_service.cpp`：集中处理证据图、事件索引、Redis 通知和 pending fallback。
- `storage_backends.cpp`：默认 replay 存储出口，便于本地编译测试。
- `storage_backends_sdk.cpp`：可选真实客户端存储出口，使用 AWS SDK for C++ S3Client、MySQL Connector/C++ 和 hiredis。

## 边缘节点线程

- `mock_camera`：通过 `frame_source` 读取视频帧，模拟工业相机连续输入，再调用 `frame_preprocessor` 完成通道和尺寸归一化。
- `trt_inference`：调用 `trt_detector` 执行 TensorRT 推理，再通过 `defect_filter` 按 `TV_DEFECT_THRESHOLD` 和 `TV_DEFECT_CLASS_ID` 过滤结果。置信度必须严格大于阈值；类别默认值 `-1` 表示不限制类别。
- `async_storage`：调用 `storage_service` 绘制证据图，把图片写到 MinIO/S3，再把事件索引写到 MySQL，并向 Redis 发布事件通知。它与推理线程解耦，但存储线程内部按“写证据图 -> 写索引 -> 发通知”的顺序执行。
- `pending_retry_thread`：周期性重试本地 pending spool 里的缺陷事件。
- `WatchdogHandler`：监控关键线程是否长时间没有心跳。

## 背压策略

推理队列容量有限。当采集速度高于推理速度时，系统丢弃最旧的待推理帧，而不是无限排队。这样做的目标是保证边缘报警的实时性。生产环境需要把丢帧数纳入监控。

推理和存储消费者在等待下一项之前会先释放当前持有的池化帧，避免低对象池容量和低队列容量组合下，消费者等待新任务时继续占用稀缺帧对象。

## 存储策略

- 正常路径中的图片二进制写入 MinIO/S3，事件里保存 `s3://bucket/key`，不把图片二进制写进数据库。
- MySQL 保存事件索引，例如时间、帧号、类别、置信度、证据图 URI 和对象名，方便查询、复判和审计。
- Redis 用作事件通知或热缓存入口，例如让后续告警、看板或复判服务快速知道“有一个新缺陷事件”。
- 默认构建为了保持依赖少、容易编译，用本地文件模拟这三个外部系统：MinIO 是 S3 形状的对象目录，MySQL 是 SQL replay 日志，Redis 是 stream command replay 日志。`TAPEVISION_USE_REAL_STORAGE_CLIENTS=ON` 构建会切到真实客户端实现，主流程不变。
- 图片、索引或通知任一步失败时，证据图和元数据写入本地 pending spool。
- 后台重试只有在 MinIO、MySQL、Redis 三步都成功后才删除 pending 文件。恢复语义是 at-least-once；MySQL 事件通过稳定 `event_id` 和 upsert 降低重复索引风险，Redis 通知仍需要消费者按 `event_id` 去重。

## 配置入口

以下运行时环境变量均已实现：

- 路径与运行模式：`TV_VIDEO_PATH`、`TV_ENGINE_PATH`、`TV_PENDING_SPOOL_PATH`、`TV_MINIO_OBJECT_ROOT`、`TV_MINIO_BUCKET`、`TV_MYSQL_EVENT_LOG_PATH`、`TV_REDIS_EVENT_LOG_PATH`、`MINIO_ENDPOINT`、`MINIO_ACCESS_KEY`、`MINIO_SECRET_KEY`、`MYSQL_DSN`、`REDIS_URL`、`TV_LOOP_VIDEO`。
- 检测策略：`TV_DEFECT_THRESHOLD`（默认 `0.80`）、`TV_DEFECT_CLASS_ID`（默认 `-1`）。
- 帧配置：`TV_FRAME_WIDTH`（默认 `1920`）、`TV_FRAME_HEIGHT`（默认 `1080`）、`TV_FRAME_FPS`（默认 `30`）。
- 容量配置：`TV_FRAME_POOL_CAPACITY`（默认 `16`）、`TV_INFER_QUEUE_CAPACITY`（默认 `4`）、`TV_STORAGE_QUEUE_CAPACITY`（默认 `8`）。

启动时会校验配置帧尺寸没有超过 TensorRT 预处理像素上限，并校验按 BGR 帧估算的预分配对象池不超过 `512 MiB`；校验失败时进程直接退出。
