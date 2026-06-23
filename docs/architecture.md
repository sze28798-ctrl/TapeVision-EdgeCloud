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
