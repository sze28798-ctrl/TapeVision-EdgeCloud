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
    H --> I[TV_LAKE_PATH/evidence]
    I --> J[TV_LAKE_PATH/defect_db.csv]
    J --> M[JuiceFS<br/>Redis 元数据 + MinIO 对象块]
    H --> K[pending recovery<br/>TV_LAKE_PATH/pending_defects]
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
- `storage_service.cpp`：集中处理证据图、CSV 事件索引和 pending fallback。

## 边缘节点线程

- `mock_camera`：通过 `frame_source` 读取视频帧，模拟工业相机连续输入，再调用 `frame_preprocessor` 完成通道和尺寸归一化。
- `trt_inference`：调用 `trt_detector` 执行 TensorRT 推理，再通过 `defect_filter` 按 `TV_DEFECT_THRESHOLD` 和 `TV_DEFECT_CLASS_ID` 过滤结果。置信度必须严格大于阈值；类别默认值 `-1` 表示不限制类别。
- `async_storage`：调用 `storage_service` 绘制证据图，把图片写到 `TV_LAKE_PATH/evidence/`，再写事件索引。它与推理线程解耦，但存储线程内部按“写图片 -> 写 CSV”的顺序执行。
- `pending_retry_thread`：周期性重试 `TV_LAKE_PATH` 下的 pending 缺陷事件。
- `WatchdogHandler`：监控关键线程是否长时间没有心跳。

## 背压策略

推理队列容量有限。当采集速度高于推理速度时，系统丢弃最旧的待推理帧，而不是无限排队。这样做的目标是保证边缘报警的实时性。生产环境需要把丢帧数纳入监控。

推理和存储消费者在等待下一项之前会先释放当前持有的池化帧，避免低对象池容量和低队列容量组合下，消费者等待新任务时继续占用稀缺帧对象。

## 存储策略

- 正常路径中的图片二进制写入 `${TV_LAKE_PATH}/evidence/`。
- `defect_db.csv` 只记录时间、帧号、状态、类别、置信度、图片相对路径和对象名。
- `TV_LAKE_PATH` 如果挂载为 JuiceFS，那么图片和 CSV 最终由 Redis 保存元数据、由 MinIO/S3 保存文件块；如果没有挂载，就退化为普通本地目录。
- 图片写入失败或 CSV 写入失败时，证据图和元数据写入 `${TV_LAKE_PATH}/pending_defects/`。
- 后台重试只有在证据图片和 CSV 写入都成功后才删除 pending 文件。恢复语义是 at-least-once；写图片、写 CSV 或清理边界上的失败可能产生重复图片或重复事件行。

## 配置入口

以下运行时环境变量均已实现：

- 路径与运行模式：`TV_VIDEO_PATH`、`TV_ENGINE_PATH`、`TV_LAKE_PATH`、`TV_LOOP_VIDEO`。
- 检测策略：`TV_DEFECT_THRESHOLD`（默认 `0.80`）、`TV_DEFECT_CLASS_ID`（默认 `-1`）。
- 帧配置：`TV_FRAME_WIDTH`（默认 `1920`）、`TV_FRAME_HEIGHT`（默认 `1080`）、`TV_FRAME_FPS`（默认 `30`）。
- 容量配置：`TV_FRAME_POOL_CAPACITY`（默认 `16`）、`TV_INFER_QUEUE_CAPACITY`（默认 `4`）、`TV_STORAGE_QUEUE_CAPACITY`（默认 `8`）。

启动时会校验配置帧尺寸没有超过 TensorRT 预处理像素上限，并校验按 BGR 帧估算的预分配对象池不超过 `512 MiB`；校验失败时进程直接退出。
