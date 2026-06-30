#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/opencv.hpp>

#include "app_config.hpp"
#include "event_logger.hpp"
#include "frame_source.hpp"
#include "frame_preprocessor.hpp"
#include "object_pool_buffer.hpp"
#include "pipeline_runtime.hpp"
#include "storage_service.hpp"
#include "trt_detector.hpp"
#include "watchdog_handler.hpp"

namespace {

const uint64_t kTensorRTMaxInputImagePixels = 3000ULL * 3000ULL;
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
                                     kTensorRTMaxInputImagePixels,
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
                      << kTensorRTMaxInputImagePixels << std::endl;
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
