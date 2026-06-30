#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cuda_runtime_api.h>
#include <opencv2/opencv.hpp>

#include "app_config.hpp"
#include "event_logger.hpp"
#include "frame_source.hpp"
#include "frame_preprocessor.hpp"
#include "object_pool_buffer.hpp"
#include "pipeline_runtime.hpp"
#include "storage_service.hpp"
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
    StorageService storage_service(config.lake_path);
    WatchdogHandler watchdog(3000);
    watchdog.register_thread("mock_camera");
    watchdog.register_thread("trt_inference");
    watchdog.register_thread("async_storage");
    watchdog.start();

    TensorRTDefectDetector detector(config.engine_path, config.defect_threshold, config.defect_class_id);
    if (!detector.ready()) {
        std::cerr << "[Main] TensorRT detector initialization failed; shutting down" << std::endl;
        watchdog.shutdown();
        return 1;
    }

    std::thread camera_thread([&]() {
        VideoFrameSource frame_source(config.video_path, config.loop_video_input);
        uint64_t frame_id = 0;
        while (g_running.load(std::memory_order_acquire)) {
            const auto frame_begin = std::chrono::steady_clock::now();
            watchdog.kick_watchdog("mock_camera");

            ObjectPoolBuffer<cv::Mat>::Ptr frame = pool.acquire();
            if (!frame) {
                break;
            }

            std::string frame_error;
            const FrameReadResult read_result = frame_source.read_next(*frame, &frame_error);
            if (read_result == FrameReadResult::OpenFailed) {
                std::cerr << "[Camera] " << frame_error << std::endl;
                g_running.store(false, std::memory_order_release);
                infer_queue.close();
                pool.shutdown();
                return;
            }
            if (read_result == FrameReadResult::EndOfStream) {
                std::cerr << "[Camera] reached end of video: " << config.video_path << std::endl;
                g_running.store(false, std::memory_order_release);
                break;
            }
            if (read_result == FrameReadResult::DecodeFailed) {
                std::cerr << "[Camera] " << frame_error << std::endl;
                g_running.store(false, std::memory_order_release);
                break;
            }

            std::string normalize_error;
            if (!normalize_frame(*frame, config.frame_width, config.frame_height, &normalize_error)) {
                std::cerr << "[Camera] failed to normalize frame "
                          << (frame_id + 1) << ": " << normalize_error << std::endl;
                g_running.store(false, std::memory_order_release);
                break;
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
            const PendingRecoveryResult recovered = storage_service.retry_pending(8);
            if (recovered.recovered > 0) {
                metrics.stored_defects.fetch_add(recovered.recovered, std::memory_order_relaxed);
                metrics.recovered_defects.fetch_add(recovered.recovered, std::memory_order_relaxed);
                std::cerr << "[PendingStore] recovered pending defects="
                          << recovered.recovered
                          << " still_pending=" << recovered.still_pending << std::endl;
            }
            for (int i = 0; i < 10 && g_running.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
        const PendingRecoveryResult recovered = storage_service.retry_pending(16);
        if (recovered.recovered > 0) {
            metrics.stored_defects.fetch_add(recovered.recovered, std::memory_order_relaxed);
            metrics.recovered_defects.fetch_add(recovered.recovered, std::memory_order_relaxed);
            std::cerr << "[PendingStore] recovered pending defects="
                      << recovered.recovered
                      << " still_pending=" << recovered.still_pending << std::endl;
        }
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

                StorageRequest request;
                request.frame_id = ctx.frame_id;
                request.confidence = ctx.confidence;
                request.object_name = object_name.str();
                request.evidence = *ctx.frame;
                request.detections = ctx.detections;

                const StorageResult result = storage_service.store_defect(request);
                if (!result.ok) {
                    std::cerr << "[Storage] failed for frame=" << ctx.frame_id
                              << " object=" << object_name.str()
                              << ": " << result.error << std::endl;
                    if (result.pending_saved) {
                        metrics.pending_defects.fetch_add(1, std::memory_order_relaxed);
                        std::cerr << "[PendingStore] queued pending defect frame=" << ctx.frame_id
                                  << " object=" << object_name.str() << std::endl;
                    }
                    continue;
                }
                metrics.stored_defects.fetch_add(1, std::memory_order_relaxed);
                std::cerr << "[Storage] HAS_DEFECT frame=" << ctx.frame_id
                          << " confidence=" << ctx.confidence
                          << " image_ref=" << result.image_ref << std::endl;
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
