#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <cuda_runtime_api.h>
#include <opencv2/imgproc.hpp>
#include <opencv2/opencv.hpp>

#include "app_config.hpp"
#include "event_logger.hpp"
#include "object_pool_buffer.hpp"
#include "pending_defect_store.hpp"
#include "pipeline_runtime.hpp"
#include "stream_uploader.hpp"
#include "tensorrtx/yolov8/include/cuda_utils.h"
#include "tensorrtx/yolov8/include/logging.h"
#include "tensorrtx/yolov8/include/postprocess.h"
#include "tensorrtx/yolov8/include/preprocess.h"
#include "watchdog_handler.hpp"

namespace {

const int kYoloV8OutputSize = kMaxNumOutputBbox * sizeof(Detection) / sizeof(float) + 1;
const uint64_t kMaxFramePoolBytes = 512ULL * 1024ULL * 1024ULL;

std::atomic<bool> g_running(true);

void handle_signal(int) {
    g_running.store(false, std::memory_order_release);
}

enum class FrameState {
    Normal,
    HasDefect
};

struct DetectionBox {
    cv::Rect box;
    float confidence;
    int class_id;
};

struct FrameContext {
    typedef ObjectPoolBuffer<cv::Mat>::Ptr MatPtr;

    FrameContext() : frame_id(0), state(FrameState::Normal), confidence(0.0f) {}
    FrameContext(uint64_t id, MatPtr&& mat)
        : frame_id(id), frame(std::move(mat)), state(FrameState::Normal), confidence(0.0f) {}

    FrameContext(FrameContext&&) = default;
    FrameContext& operator=(FrameContext&&) = default;

    FrameContext(const FrameContext&) = delete;
    FrameContext& operator=(const FrameContext&) = delete;

    uint64_t frame_id;
    MatPtr frame;
    FrameState state;
    float confidence;
    std::vector<DetectionBox> detections;
};

struct PipelineMetrics {
    PipelineMetrics()
        : captured(0),
          dropped_before_infer(0),
          inferred(0),
          normal_frames(0),
          defect_events(0),
          stored_defects(0),
          pending_defects(0),
          recovered_defects(0) {}

    std::atomic<uint64_t> captured;
    std::atomic<uint64_t> dropped_before_infer;
    std::atomic<uint64_t> inferred;
    std::atomic<uint64_t> normal_frames;
    std::atomic<uint64_t> defect_events;
    std::atomic<uint64_t> stored_defects;
    std::atomic<uint64_t> pending_defects;
    std::atomic<uint64_t> recovered_defects;
};

class TensorRTDefectDetector {
public:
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

    ~TensorRTDefectDetector() {
        if (stream_) {
            cudaStreamDestroy(stream_);
        }
        if (device_buffers_[0]) {
            cudaFree(device_buffers_[0]);
        }
        if (device_buffers_[1]) {
            cudaFree(device_buffers_[1]);
        }
        delete[] output_buffer_host_;
        if (initialized_) {
            cuda_preprocess_destroy();
        }
        delete context_;
        delete engine_;
        delete runtime_;
    }

    bool ready() const {
        return initialized_;
    }

    std::vector<DetectionBox> infer(cv::Mat& frame) {
        std::vector<DetectionBox> boxes;
        if (!initialized_ || frame.empty()) {
            return boxes;
        }

        std::vector<cv::Mat> img_batch;
        img_batch.push_back(frame);

        cuda_batch_preprocess(img_batch, static_cast<float*>(device_buffers_[0]), kInputW, kInputH, stream_);
        void* bindings[2] = {device_buffers_[0], device_buffers_[1]};
        if (!context_->enqueue(kBatchSize, bindings, stream_, nullptr)) {
            std::cerr << "[TensorRT] enqueue failed" << std::endl;
            return boxes;
        }

        CUDA_CHECK(cudaMemcpyAsync(output_buffer_host_,
                                   device_buffers_[1],
                                   kBatchSize * kYoloV8OutputSize * sizeof(float),
                                   cudaMemcpyDeviceToHost,
                                   stream_));
        CUDA_CHECK(cudaStreamSynchronize(stream_));

        std::vector<std::vector<Detection> > res_batch;
        batch_nms(res_batch, output_buffer_host_, kBatchSize, kYoloV8OutputSize, defect_threshold_, kNmsThresh);
        if (res_batch.empty()) {
            return boxes;
        }

        for (std::size_t i = 0; i < res_batch[0].size(); ++i) {
            Detection& det = res_batch[0][i];
            const int class_id = static_cast<int>(det.class_id);
            if (!passes_defect_threshold(det.conf, defect_threshold_)) {
                continue;
            }
            if (defect_class_id_ >= 0 && class_id != defect_class_id_) {
                continue;
            }

            DetectionBox box;
            box.box = get_rect(frame, det.bbox);
            box.confidence = det.conf;
            box.class_id = class_id;
            boxes.push_back(box);
        }

        return boxes;
    }

private:
    bool initialize(const std::string& engine_path) {
        const cudaError_t set_device_status = cudaSetDevice(kGpuId);
        if (set_device_status != cudaSuccess) {
            std::cerr << "[TensorRT] cudaSetDevice(" << kGpuId << ") failed: "
                      << cudaGetErrorString(set_device_status) << std::endl;
            return false;
        }

        std::ifstream file(engine_path.c_str(), std::ios::binary);
        if (!file.good()) {
            std::cerr << "[TensorRT] failed to open engine: " << engine_path << std::endl;
            return false;
        }

        file.seekg(0, file.end);
        const std::streamsize size = file.tellg();
        file.seekg(0, file.beg);
        if (size <= 0) {
            std::cerr << "[TensorRT] empty engine: " << engine_path << std::endl;
            return false;
        }

        std::vector<char> serialized_engine(static_cast<std::size_t>(size));
        if (!file.read(serialized_engine.data(), size)) {
            std::cerr << "[TensorRT] failed to read engine: " << engine_path << std::endl;
            return false;
        }

        runtime_ = nvinfer1::createInferRuntime(logger_);
        if (!runtime_) {
            std::cerr << "[TensorRT] createInferRuntime failed" << std::endl;
            return false;
        }

        engine_ = runtime_->deserializeCudaEngine(serialized_engine.data(), serialized_engine.size());
        if (!engine_) {
            std::cerr << "[TensorRT] deserializeCudaEngine failed" << std::endl;
            return false;
        }

        context_ = engine_->createExecutionContext();
        if (!context_) {
            std::cerr << "[TensorRT] createExecutionContext failed" << std::endl;
            return false;
        }

        if (engine_->getNbBindings() != 2) {
            std::cerr << "[TensorRT] expected 2 bindings, got " << engine_->getNbBindings() << std::endl;
            return false;
        }

        const int input_index = engine_->getBindingIndex(kInputTensorName);
        const int output_index = engine_->getBindingIndex(kOutputTensorName);
        if (input_index < 0 || output_index < 0) {
            std::cerr << "[TensorRT] missing input/output tensor names" << std::endl;
            return false;
        }

        CUDA_CHECK(cudaStreamCreate(&stream_));
        cuda_preprocess_init(kMaxInputImageSize);

        const nvinfer1::Dims out_dims = engine_->getBindingDimensions(output_index);
        model_bboxes_ = out_dims.nbDims > 0 ? out_dims.d[0] : kMaxNumOutputBbox;
        (void)model_bboxes_;

        CUDA_CHECK(cudaMalloc(&device_buffers_[input_index],
                              kBatchSize * 3 * kInputH * kInputW * sizeof(float)));
        CUDA_CHECK(cudaMalloc(&device_buffers_[output_index],
                              kBatchSize * kYoloV8OutputSize * sizeof(float)));
        output_buffer_host_ = new float[kBatchSize * kYoloV8OutputSize];

        std::cerr << "[TensorRT] loaded YOLOv8 engine: " << engine_path << std::endl;
        return true;
    }

    Logger logger_;
    nvinfer1::IRuntime* runtime_;
    nvinfer1::ICudaEngine* engine_;
    nvinfer1::IExecutionContext* context_;
    cudaStream_t stream_;
    void* device_buffers_[2];
    float* output_buffer_host_;
    int model_bboxes_;
    float defect_threshold_;
    int defect_class_id_;
    bool initialized_;
};

void draw_defect_overlay(cv::Mat& image, const std::vector<DetectionBox>& detections) {
    if (image.empty()) {
        return;
    }

    const cv::Rect image_bounds(0, 0, image.cols, image.rows);
    for (std::size_t i = 0; i < detections.size(); ++i) {
        const cv::Rect box = detections[i].box & image_bounds;
        if (box.empty()) {
            continue;
        }

        cv::rectangle(image, box, cv::Scalar(0, 0, 255), 2);

        std::ostringstream label;
        label << "class " << detections[i].class_id << " "
              << std::fixed << std::setprecision(2) << detections[i].confidence;
        int baseline = 0;
        const cv::Size label_size =
            cv::getTextSize(label.str(), cv::FONT_HERSHEY_SIMPLEX, 0.6, 1, &baseline);
        const int top = std::max(box.y, label_size.height + baseline + 4);
        const cv::Rect label_bg(box.x,
                                top - label_size.height - baseline - 4,
                                std::min(label_size.width + 8, image.cols - box.x),
                                label_size.height + baseline + 4);
        cv::rectangle(image, label_bg, cv::Scalar(0, 0, 255), cv::FILLED);
        cv::putText(image,
                    label.str(),
                    cv::Point(box.x + 4, top - baseline - 2),
                    cv::FONT_HERSHEY_SIMPLEX,
                    0.6,
                    cv::Scalar(255, 255, 255),
                    1);
    }
}

int best_class_id(const std::vector<DetectionBox>& detections) {
    int class_id = -1;
    float confidence = -1.0f;
    for (std::size_t i = 0; i < detections.size(); ++i) {
        if (detections[i].confidence > confidence) {
            confidence = detections[i].confidence;
            class_id = detections[i].class_id;
        }
    }
    return class_id;
}

bool persist_pending_defect(PendingDefectStore& pending_store,
                            uint64_t frame_id,
                            float confidence,
                            int class_id,
                            const std::string& object_name,
                            const cv::Mat& evidence,
                            PipelineMetrics& metrics) {
    std::string error;
    if (!pending_store.enqueue_failed_upload(
            frame_id, confidence, class_id, object_name, evidence, &error)) {
        std::cerr << "[PendingStore] failed to persist pending defect frame="
                  << frame_id << ": " << error << std::endl;
        return false;
    }

    metrics.pending_defects.fetch_add(1, std::memory_order_relaxed);
    std::cerr << "[PendingStore] queued pending defect frame=" << frame_id
              << " object=" << object_name << std::endl;
    return true;
}

void retry_pending_uploads(PendingDefectStore& pending_store,
                           StreamUploader& uploader,
                           const std::string& lake_path,
                           PipelineMetrics& metrics,
                           std::size_t max_events) {
    const std::vector<PendingDefectEvent> pending = pending_store.load_pending(max_events);
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const PendingDefectEvent& event = pending[i];
        cv::Mat image = cv::imread(event.image_path, cv::IMREAD_COLOR);
        if (image.empty()) {
            std::cerr << "[PendingStore] failed to read pending evidence image: "
                      << event.image_path << std::endl;
            continue;
        }

        std::future<UploadResult> upload_future = uploader.upload_defect_async(event.object_name, image);
        const UploadResult upload = upload_future.get();
        if (!upload.ok) {
            std::cerr << "[PendingStore] retry upload still failing for frame="
                      << event.frame_id << " object=" << event.object_name << std::endl;
            continue;
        }

        if (!write_defect_log(event.frame_id,
                              event.confidence,
                              event.class_id,
                              upload.object_url,
                              event.object_name,
                              lake_path)) {
            std::cerr << "[PendingStore] upload succeeded but event log write failed for frame="
                      << event.frame_id << "; keeping pending evidence for retry" << std::endl;
            continue;
        }

        std::string error;
        if (!pending_store.mark_uploaded(event, &error)) {
            std::cerr << "[PendingStore] uploaded but failed to remove pending event: "
                      << error << std::endl;
            continue;
        }

        metrics.stored_defects.fetch_add(1, std::memory_order_relaxed);
        metrics.recovered_defects.fetch_add(1, std::memory_order_relaxed);
        std::cerr << "[PendingStore] recovered HAS_DEFECT frame=" << event.frame_id
                  << " image_ref=" << upload.object_url << std::endl;
    }
}

}  // namespace

int main() {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    const AppConfig config = load_config();
    log_config(config);

    if (!is_mount_point(config.lake_path)) {
        std::cerr << "[Main] warning: " << config.lake_path
                  << " is not a mount point; defect_db.csv will be written to local filesystem" << std::endl;
    }

    const FrameConfigValidation frame_validation =
        validate_frame_configuration(config.frame_width,
                                     config.frame_height,
                                     config.frame_pool_capacity,
                                     static_cast<uint64_t>(kMaxInputImageSize),
                                     kMaxFramePoolBytes);
    switch (frame_validation.error) {
        case FrameConfigError::None:
            break;
        case FrameConfigError::InvalidInput:
            std::cerr << "[Config] frame width, height, and pool capacity must be positive" << std::endl;
            return 1;
        case FrameConfigError::ArithmeticOverflow:
            std::cerr << "[Config] frame pool size calculation exceeds uint64_t capacity" << std::endl;
            return 1;
        case FrameConfigError::PixelLimitExceeded:
            std::cerr << "[Config] frame geometry " << config.frame_width << "x" << config.frame_height
                      << " requires " << frame_validation.frame_pixels
                      << " pixels, exceeding TensorRT preprocess limit "
                      << kMaxInputImageSize << std::endl;
            return 1;
        case FrameConfigError::PoolBudgetExceeded:
            std::cerr << "[Config] frame pool requires " << frame_validation.frame_pool_bytes
                      << " bytes, exceeding startup budget " << kMaxFramePoolBytes << " bytes" << std::endl;
            return 1;
    }

    std::chrono::steady_clock::duration frame_interval;
    try {
        frame_interval = frame_interval_for_fps(config.frame_fps);
    } catch (const std::invalid_argument& error) {
        std::cerr << "[Config] invalid frame FPS: " << error.what() << std::endl;
        return 1;
    }

    ObjectPoolBuffer<cv::Mat> pool(config.frame_pool_capacity, [&config]() {
        return std::unique_ptr<cv::Mat>(new cv::Mat(config.frame_height, config.frame_width, CV_8UC3));
    });

    BlockingQueue<FrameContext> infer_queue(config.infer_queue_capacity);
    BlockingQueue<FrameContext> storage_queue(config.storage_queue_capacity);
    PipelineMetrics metrics;
    PendingDefectStore pending_store(config.lake_path);
    WatchdogHandler watchdog(3000);
    watchdog.register_thread("mock_camera");
    watchdog.register_thread("trt_inference");
    watchdog.register_thread("async_storage");
    watchdog.start();

    StreamUploader uploader(config.seaweed_master_host, config.seaweed_master_port, 2);
    TensorRTDefectDetector detector(config.engine_path, config.defect_threshold, config.defect_class_id);
    if (!detector.ready()) {
        std::cerr << "[Main] TensorRT detector initialization failed; shutting down" << std::endl;
        uploader.shutdown();
        watchdog.shutdown();
        return 1;
    }

    std::thread camera_thread([&]() {
        cv::VideoCapture cap(config.video_path);
        if (!cap.isOpened()) {
            std::cerr << "[Camera] failed to open video: " << config.video_path << std::endl;
            g_running.store(false, std::memory_order_release);
            infer_queue.close();
            pool.shutdown();
            return;
        }

        uint64_t frame_id = 0;
        while (g_running.load(std::memory_order_acquire)) {
            const auto frame_begin = std::chrono::steady_clock::now();
            watchdog.kick_watchdog("mock_camera");

            ObjectPoolBuffer<cv::Mat>::Ptr frame = pool.acquire();
            if (!frame) {
                break;
            }

            if (!cap.read(*frame) || frame->empty()) {
                if (!config.loop_video_input) {
                    std::cerr << "[Camera] reached end of video: " << config.video_path << std::endl;
                    g_running.store(false, std::memory_order_release);
                    break;
                }

                cap.set(cv::CAP_PROP_POS_FRAMES, 0);
                if (!cap.read(*frame) || frame->empty()) {
                    std::cerr << "[Camera] failed to decode frame after rewind" << std::endl;
                    g_running.store(false, std::memory_order_release);
                    break;
                }
            }

            if (frame->channels() == 1) {
                cv::cvtColor(*frame, *frame, cv::COLOR_GRAY2BGR);
            } else if (frame->channels() == 4) {
                cv::cvtColor(*frame, *frame, cv::COLOR_BGRA2BGR);
            }
            if (frame->cols != config.frame_width || frame->rows != config.frame_height || frame->type() != CV_8UC3) {
                cv::resize(*frame, *frame, cv::Size(config.frame_width, config.frame_height));
            }

            const uint64_t current_frame_id = ++frame_id;
            bool dropped_oldest = false;
            if (!infer_queue.push_drop_oldest(FrameContext(current_frame_id, std::move(frame)), &dropped_oldest)) {
                break;
            }
            metrics.captured.fetch_add(1, std::memory_order_relaxed);
            if (dropped_oldest) {
                const uint64_t dropped =
                    metrics.dropped_before_infer.fetch_add(1, std::memory_order_relaxed) + 1;
                if (dropped == 1 || dropped % 30 == 0) {
                    std::cerr << "[Backpressure] inference queue full; dropped oldest frame before infer, "
                              << "dropped=" << dropped
                              << " queue_size=" << infer_queue.size() << std::endl;
                }
            }

            const auto elapsed = std::chrono::steady_clock::now() - frame_begin;
            if (elapsed < frame_interval) {
                std::this_thread::sleep_for(frame_interval - elapsed);
            }
        }

        infer_queue.close();
    });

    std::thread infer_thread([&]() {
        FrameContext ctx;
        while (infer_queue.pop_releasing_previous(ctx)) {
            watchdog.kick_watchdog("trt_inference");
            const auto infer_begin = std::chrono::steady_clock::now();
            ctx.detections = detector.infer(*ctx.frame);
            metrics.inferred.fetch_add(1, std::memory_order_relaxed);
            for (std::size_t i = 0; i < ctx.detections.size(); ++i) {
                if (ctx.detections[i].confidence > ctx.confidence) {
                    ctx.confidence = ctx.detections[i].confidence;
                }
            }
            if (!ctx.detections.empty()) {
                ctx.state = FrameState::HasDefect;
            }

            const auto infer_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - infer_begin).count();
            if (ctx.frame_id == 1 || ctx.frame_id % 120 == 0) {
                std::cerr << "[Inference] frame=" << ctx.frame_id
                          << " latency_ms=" << infer_ms
                          << " infer_queue_size=" << infer_queue.size()
                          << " dropped_before_infer="
                          << metrics.dropped_before_infer.load(std::memory_order_relaxed) << std::endl;
            }

            if (ctx.state != FrameState::HasDefect) {
                metrics.normal_frames.fetch_add(1, std::memory_order_relaxed);
                continue;
            }

            metrics.defect_events.fetch_add(1, std::memory_order_relaxed);
            if (!storage_queue.push(std::move(ctx))) {
                break;
            }
        }
        storage_queue.close();
    });

    std::thread pending_retry_thread([&]() {
        while (g_running.load(std::memory_order_acquire)) {
            retry_pending_uploads(pending_store, uploader, config.lake_path, metrics, 8);
            for (int i = 0; i < 10 && g_running.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
        retry_pending_uploads(pending_store, uploader, config.lake_path, metrics, 16);
    });

    std::thread storage_thread([&]() {
        FrameContext ctx;
        while (true) {
            const QueuePopResult pop_result =
                storage_queue.pop_releasing_previous_for(ctx, std::chrono::milliseconds(500));
            watchdog.kick_watchdog("async_storage");
            if (pop_result == QueuePopResult::Timeout) {
                continue;
            }
            if (pop_result == QueuePopResult::Closed) {
                break;
            }
            if (ctx.state == FrameState::HasDefect && ctx.frame) {
                std::ostringstream object_name;
                object_name << "defect_" << timestamp_string() << "_frame_" << ctx.frame_id << ".jpg";

                cv::Mat evidence = ctx.frame->clone();
                draw_defect_overlay(evidence, ctx.detections);

                std::future<UploadResult> upload_future = uploader.upload_defect_async(object_name.str(), evidence);
                const UploadResult upload = upload_future.get();
                if (!upload.ok) {
                    std::cerr << "[Storage] SeaweedFS upload failed for frame=" << ctx.frame_id
                              << " object=" << object_name.str()
                              << "; persisting pending evidence under TV_LAKE_PATH" << std::endl;
                    persist_pending_defect(pending_store,
                                           ctx.frame_id,
                                           ctx.confidence,
                                           best_class_id(ctx.detections),
                                           object_name.str(),
                                           evidence,
                                           metrics);
                    continue;
                }

                const int class_id = best_class_id(ctx.detections);
                if (!write_defect_log(ctx.frame_id,
                                      ctx.confidence,
                                      class_id,
                                      upload.object_url,
                                      object_name.str(),
                                      config.lake_path)) {
                    std::cerr << "[Storage] SeaweedFS upload succeeded but event log write failed for frame="
                              << ctx.frame_id
                              << "; persisting pending evidence under TV_LAKE_PATH" << std::endl;
                    persist_pending_defect(pending_store,
                                           ctx.frame_id,
                                           ctx.confidence,
                                           class_id,
                                           object_name.str(),
                                           evidence,
                                           metrics);
                    continue;
                }
                metrics.stored_defects.fetch_add(1, std::memory_order_relaxed);
                std::cerr << "[Storage] HAS_DEFECT frame=" << ctx.frame_id
                          << " confidence=" << ctx.confidence
                          << " image_ref=" << upload.object_url << std::endl;
            }
        }
    });

    while (g_running.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    pool.shutdown();
    infer_queue.close();

    if (camera_thread.joinable()) {
        camera_thread.join();
    }
    if (infer_thread.joinable()) {
        infer_thread.join();
    }
    storage_queue.close();
    if (storage_thread.joinable()) {
        storage_thread.join();
    }
    if (pending_retry_thread.joinable()) {
        pending_retry_thread.join();
    }

    uploader.shutdown();
    watchdog.shutdown();
    std::cerr << "[Metrics] captured=" << metrics.captured.load(std::memory_order_relaxed)
              << " inferred=" << metrics.inferred.load(std::memory_order_relaxed)
              << " dropped_before_infer=" << metrics.dropped_before_infer.load(std::memory_order_relaxed)
              << " normal_frames=" << metrics.normal_frames.load(std::memory_order_relaxed)
              << " defect_events=" << metrics.defect_events.load(std::memory_order_relaxed)
              << " stored_defects=" << metrics.stored_defects.load(std::memory_order_relaxed)
              << " pending_defects=" << metrics.pending_defects.load(std::memory_order_relaxed)
              << " recovered_defects=" << metrics.recovered_defects.load(std::memory_order_relaxed) << std::endl;
    std::cerr << "[Main] graceful shutdown complete" << std::endl;
    return 0;
}
