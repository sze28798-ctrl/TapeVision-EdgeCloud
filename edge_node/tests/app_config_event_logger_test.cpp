#include "app_config.hpp"
#include "defect_filter.hpp"
#include "domain.hpp"
#include "frame_source.hpp"
#include "frame_preprocessor.hpp"
#include "object_pool_buffer.hpp"
#include "pending_defect_store.hpp"
#include "pipeline_runtime.hpp"
#include "storage_backends.hpp"
#include "storage_service.hpp"
#include "trt_detector.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

namespace {

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

bool nearly_equal(float lhs, float rhs) {
    return std::fabs(lhs - rhs) < 0.0001f;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path.c_str());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

StorageConfig test_storage_config(const std::string& root) {
    StorageConfig config;
    config.pending_spool_path = root + "/pending_spool";
    config.minio_object_root = root + "/minio_objects";
    config.minio_bucket = "tapevision-evidence";
    config.mysql_event_log_path = root + "/mysql/defect_events.sql";
    config.redis_event_log_path = root + "/redis/defect_events.stream";
    return config;
}

void expect_true(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << std::endl;
        std::exit(1);
    }
}

class TempVideoFile {
public:
    explicit TempVideoFile(int frame_count) {
        char dir_template[] = "/tmp/tapevision-frame-source-XXXXXX";
        char* dir = mkdtemp(dir_template);
        expect_true(dir != nullptr, "mkdtemp creates a frame-source video directory");
        dir_ = dir;
        path_ = dir_ + "/video.avi";

        cv::VideoWriter writer(path_,
                               cv::VideoWriter::fourcc('M', 'J', 'P', 'G'),
                               5.0,
                               cv::Size(8, 8));
        expect_true(writer.isOpened(), "VideoWriter opens temporary test video: " + path_);
        for (int i = 0; i < frame_count; ++i) {
            const int channel = 40 + i * 20;
            cv::Mat frame(8, 8, CV_8UC3, cv::Scalar(channel, channel + 1, channel + 2));
            writer.write(frame);
        }
        writer.release();
    }

    ~TempVideoFile() {
        if (!path_.empty()) {
            unlink(path_.c_str());
        }
        if (!dir_.empty()) {
            rmdir(dir_.c_str());
        }
    }

    TempVideoFile(const TempVideoFile&) = delete;
    TempVideoFile& operator=(const TempVideoFile&) = delete;

    const std::string& path() const {
        return path_;
    }

private:
    std::string dir_;
    std::string path_;
};

struct PooledTestContext {
    typedef ObjectPoolBuffer<int>::Ptr ItemPtr;

    PooledTestContext() : previous_release_observed(nullptr) {}
    PooledTestContext(ItemPtr&& pooled_item, std::atomic<bool>* release_observed)
        : item(std::move(pooled_item)), previous_release_observed(release_observed) {}

    PooledTestContext(PooledTestContext&& other) noexcept
        : item(std::move(other.item)),
          previous_release_observed(other.previous_release_observed) {
        other.previous_release_observed = nullptr;
    }

    PooledTestContext& operator=(PooledTestContext&& other) noexcept {
        std::atomic<bool>* released_flag =
            item && !other.item ? previous_release_observed : nullptr;
        item = std::move(other.item);
        previous_release_observed = other.previous_release_observed;
        other.previous_release_observed = nullptr;
        if (released_flag) {
            released_flag->store(true, std::memory_order_release);
        }
        return *this;
    }

    ~PooledTestContext() {
        if (item && previous_release_observed) {
            item.reset();
            previous_release_observed->store(true, std::memory_order_release);
        }
    }

    PooledTestContext(const PooledTestContext&) = delete;
    PooledTestContext& operator=(const PooledTestContext&) = delete;

    ItemPtr item;
    std::atomic<bool>* previous_release_observed;
};

class MoveOnlyNonDefaultContext {
public:
    explicit MoveOnlyNonDefaultContext(int value) : value_(value) {}

    MoveOnlyNonDefaultContext(MoveOnlyNonDefaultContext&& other) noexcept
        : value_(other.value_) {
        other.value_ = -1;
    }

    MoveOnlyNonDefaultContext& operator=(MoveOnlyNonDefaultContext&& other) noexcept {
        value_ = other.value_;
        other.value_ = -1;
        return *this;
    }

    MoveOnlyNonDefaultContext(const MoveOnlyNonDefaultContext&) = delete;
    MoveOnlyNonDefaultContext& operator=(const MoveOnlyNonDefaultContext&) = delete;

    int value() const {
        return value_;
    }

private:
    int value_;
};

void test_blocking_queue_rejects_zero_capacity() {
    bool rejected = false;
    try {
        BlockingQueue<int> queue(0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect_true(rejected, "zero-capacity blocking queue is rejected");
}

void test_blocking_queue_supports_move_only_non_default_constructible_items() {
    BlockingQueue<MoveOnlyNonDefaultContext> queue(1);
    expect_true(queue.push(MoveOnlyNonDefaultContext(42)), "non-default item enters queue");

    MoveOnlyNonDefaultContext item(7);
    expect_true(queue.pop(item), "non-default item leaves queue");
    expect_true(item.value() == 42, "pop move-assigns the queued value");
}

void test_blocking_queue_pop_false_preserves_destination() {
    BlockingQueue<MoveOnlyNonDefaultContext> queue(1);
    queue.close();

    MoveOnlyNonDefaultContext item(7);
    expect_true(!queue.pop(item), "closed empty queue returns false");
    expect_true(item.value() == 7, "pop false leaves destination unchanged");
}

void test_blocking_queue_drop_oldest_preserves_newest_items() {
    BlockingQueue<int> queue(2);
    bool dropped_oldest = false;

    expect_true(queue.push_drop_oldest(1, &dropped_oldest), "first item enters queue");
    expect_true(!dropped_oldest, "first item does not report a drop");
    expect_true(queue.push_drop_oldest(2, &dropped_oldest), "second item enters queue");
    expect_true(!dropped_oldest, "second item does not report a drop");
    expect_true(queue.push_drop_oldest(3, &dropped_oldest), "third item enters full queue");
    expect_true(dropped_oldest, "third item reports dropping the oldest item");

    int item = 0;
    expect_true(queue.pop(item), "first retained item leaves queue");
    expect_true(item == 2, "oldest queued item was dropped");
    expect_true(queue.pop(item), "newest retained item leaves queue");
    expect_true(item == 3, "newest item remains queued");
}

void test_blocking_queue_releasing_pop_returns_pool_item_before_waiting() {
    ObjectPoolBuffer<int> pool(1);
    BlockingQueue<PooledTestContext> queue(1);
    ObjectPoolBuffer<int>::Ptr item = pool.acquire();
    std::atomic<bool> previous_release_observed(false);
    expect_true(static_cast<bool>(item), "capacity-one pool supplies its only item");
    expect_true(queue.push(PooledTestContext(std::move(item), &previous_release_observed)),
                "first pooled context enters queue");

    std::atomic<bool> first_pop_complete(false);
    std::atomic<bool> second_pop_starting(false);
    std::thread consumer([&]() {
        PooledTestContext context;
        first_pop_complete.store(queue.pop_releasing_previous(context), std::memory_order_release);
        second_pop_starting.store(true, std::memory_order_release);
        queue.pop_releasing_previous(context);
    });

    const std::chrono::steady_clock::time_point start_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!second_pop_starting.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < start_deadline) {
        std::this_thread::yield();
    }

    const std::chrono::steady_clock::time_point release_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!previous_release_observed.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < release_deadline) {
        std::this_thread::yield();
    }

    const bool released_before_close =
        previous_release_observed.load(std::memory_order_acquire) && pool.available() == 1U;
    queue.close();
    consumer.join();

    expect_true(first_pop_complete.load(std::memory_order_acquire), "consumer receives first pooled context");
    expect_true(second_pop_starting.load(std::memory_order_acquire), "consumer starts second pop");
    expect_true(released_before_close,
                "blocking pop releases the previous context before waiting for another item");
}

void test_blocking_queue_timed_pop_reports_timeout_and_closed() {
    BlockingQueue<MoveOnlyNonDefaultContext> queue(1);
    MoveOnlyNonDefaultContext item(7);

    const QueuePopResult timeout_result =
        queue.pop_releasing_previous_for(item, std::chrono::milliseconds(5));
    expect_true(timeout_result == QueuePopResult::Timeout,
                "timed pop reports an idle queue timeout");

    expect_true(queue.push(MoveOnlyNonDefaultContext(42)), "timed pop test queues an item");
    const QueuePopResult item_result =
        queue.pop_releasing_previous_for(item, std::chrono::milliseconds(5));
    expect_true(item_result == QueuePopResult::Item, "timed pop reports a queued item");
    expect_true(item.value() == 42, "timed pop move-assigns the queued value");

    queue.close();
    const QueuePopResult closed_result =
        queue.pop_releasing_previous_for(item, std::chrono::milliseconds(5));
    expect_true(closed_result == QueuePopResult::Closed,
                "timed pop reports a closed empty queue");
}

void test_detection_confidence_must_be_strictly_above_threshold() {
    expect_true(!passes_defect_threshold(0.79f, 0.80f), "confidence below threshold is rejected");
    expect_true(!passes_defect_threshold(0.80f, 0.80f), "confidence equal to threshold is rejected");
    expect_true(passes_defect_threshold(0.81f, 0.80f), "confidence above threshold is accepted");
}

void test_frame_configuration_validation_reports_geometry_and_pool_limits() {
    const uint64_t max_pixels = 4000000ULL;
    const uint64_t max_pool_bytes = 512ULL * 1024ULL * 1024ULL;

    const FrameConfigValidation valid =
        validate_frame_configuration(1920, 1080, 16U, max_pixels, max_pool_bytes);
    expect_true(valid.error == FrameConfigError::None, "default frame configuration is valid");
    expect_true(valid.frame_pixels == 2073600ULL, "validation reports configured frame pixels");
    expect_true(valid.frame_pool_bytes == 99532800ULL, "validation reports eager pool bytes");

    const FrameConfigValidation oversized_geometry =
        validate_frame_configuration(2001, 2000, 1U, max_pixels, max_pool_bytes);
    expect_true(oversized_geometry.error == FrameConfigError::PixelLimitExceeded,
                "validation rejects geometry above preprocess pixel limit");

    const FrameConfigValidation oversized_pool =
        validate_frame_configuration(1920, 1080, 100U, max_pixels, max_pool_bytes);
    expect_true(oversized_pool.error == FrameConfigError::PoolBudgetExceeded,
                "validation rejects eager frame pool above memory budget");

    const FrameConfigValidation invalid_width =
        validate_frame_configuration(0, 1080, 1U, max_pixels, max_pool_bytes);
    expect_true(invalid_width.error == FrameConfigError::InvalidInput,
                "validation rejects nonpositive frame width");

    const FrameConfigValidation invalid_height =
        validate_frame_configuration(1920, -1, 1U, max_pixels, max_pool_bytes);
    expect_true(invalid_height.error == FrameConfigError::InvalidInput,
                "validation rejects nonpositive frame height");

    const FrameConfigValidation invalid_capacity =
        validate_frame_configuration(1920, 1080, 0U, max_pixels, max_pool_bytes);
    expect_true(invalid_capacity.error == FrameConfigError::InvalidInput,
                "validation rejects zero frame pool capacity");

    const FrameConfigValidation overflow =
        validate_frame_configuration(std::numeric_limits<int>::max(),
                                     std::numeric_limits<int>::max(),
                                     std::numeric_limits<std::size_t>::max(),
                                     std::numeric_limits<uint64_t>::max(),
                                     std::numeric_limits<uint64_t>::max());
    expect_true(overflow.error == FrameConfigError::ArithmeticOverflow,
                "validation reports frame pool byte overflow");
    expect_true(overflow.frame_pool_bytes == std::numeric_limits<uint64_t>::max(),
                "overflowing frame pool bytes are saturated");
}

void test_frame_interval_preserves_sub_millisecond_precision() {
    const std::chrono::steady_clock::duration interval = frame_interval_for_fps(240);
    const std::chrono::microseconds interval_us =
        std::chrono::duration_cast<std::chrono::microseconds>(interval);
    expect_true(interval_us.count() == 4166, "240 FPS interval retains sub-millisecond precision");

    const std::chrono::nanoseconds max_fps_interval =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            frame_interval_for_fps(1000000000));
    expect_true(max_fps_interval.count() == 1, "one billion FPS retains a one nanosecond interval");
}

void test_frame_interval_rejects_unrepresentable_fps() {
    bool negative_rejected = false;
    try {
        frame_interval_for_fps(-1);
    } catch (const std::invalid_argument&) {
        negative_rejected = true;
    }
    expect_true(negative_rejected, "negative FPS is rejected");

    bool zero_rejected = false;
    try {
        frame_interval_for_fps(0);
    } catch (const std::invalid_argument&) {
        zero_rejected = true;
    }
    expect_true(zero_rejected, "zero FPS is rejected");

    bool excessive_rejected = false;
    try {
        frame_interval_for_fps(1000000001);
    } catch (const std::invalid_argument&) {
        excessive_rejected = true;
    }
    expect_true(excessive_rejected, "FPS above nanosecond resolution is rejected");
}

void test_defect_filter_uses_strict_threshold_and_class_policy() {
    std::vector<DetectionBox> detections;
    detections.push_back(DetectionBox(0, 0.80f, cv::Rect(1, 2, 3, 4)));
    detections.push_back(DetectionBox(2, 0.79f, cv::Rect(5, 6, 7, 8)));

    const DefectDecision equal_threshold =
        decide_defect(detections, 0.80f, -1);
    expect_true(!equal_threshold.has_defect,
                "confidence equal to threshold is rejected");
    expect_true(equal_threshold.accepted_detections.empty(),
                "rejected equal-threshold detections are not accepted");

    std::vector<DetectionBox> nan_detections;
    nan_detections.push_back(DetectionBox(
        2, std::numeric_limits<float>::quiet_NaN(), cv::Rect(1, 2, 3, 4)));
    const DefectDecision nan_confidence =
        decide_defect(nan_detections, 0.80f, -1);
    expect_true(!nan_confidence.has_defect, "nan confidence is rejected");
    expect_true(nan_confidence.accepted_detections.empty(),
                "nan confidence produces no accepted detections");

    detections.push_back(DetectionBox(2, 0.81f, cv::Rect(9, 10, 11, 12)));
    const DefectDecision any_class =
        decide_defect(detections, 0.80f, -1);
    expect_true(any_class.has_defect, "confidence above threshold is accepted");
    expect_true(any_class.best_class_id == 2, "best accepted class is reported");
    expect_true(nearly_equal(any_class.best_confidence, 0.81f),
                "best accepted confidence is reported");
    expect_true(any_class.accepted_detections.size() == 1U,
                "only above-threshold detections are accepted");

    const DefectDecision wrong_class =
        decide_defect(detections, 0.80f, 3);
    expect_true(!wrong_class.has_defect,
                "detections from other classes are rejected");
    expect_true(wrong_class.accepted_detections.empty(),
                "wrong-class detections are not accepted");
}

void test_trt_detector_interface_does_not_own_defect_policy() {
    expect_true((std::is_constructible<TensorRTDefectDetector, const std::string&>::value),
                "TensorRT detector is constructed from engine path only");
    expect_true((!std::is_constructible<TensorRTDefectDetector,
                                        const std::string&,
                                        float,
                                        int>::value),
                "defect threshold and class policy belong to defect_filter");
}

void test_frame_preprocessor_converts_gray_to_bgr_and_resizes() {
    cv::Mat gray(4, 5, CV_8UC1, cv::Scalar(120));
    std::string error;

    const bool ok = normalize_frame(gray, 8, 6, &error);

    expect_true(ok, "gray frame normalizes successfully: " + error);
    expect_true(gray.cols == 8 && gray.rows == 6, "gray frame is resized");
    expect_true(gray.type() == CV_8UC3, "gray frame becomes BGR");
    const cv::Vec3b pixel = gray.at<cv::Vec3b>(0, 0);
    expect_true(pixel[0] == 120 && pixel[1] == 120 && pixel[2] == 120,
                "gray frame value is copied into BGR channels");
}

void test_frame_preprocessor_converts_bgra_to_bgr() {
    cv::Mat bgra(3, 4, CV_8UC4, cv::Scalar(10, 20, 30, 255));
    std::string error;

    const bool ok = normalize_frame(bgra, 4, 3, &error);

    expect_true(ok, "BGRA frame normalizes successfully: " + error);
    expect_true(bgra.cols == 4 && bgra.rows == 3, "BGRA frame keeps configured size");
    expect_true(bgra.type() == CV_8UC3, "BGRA frame becomes BGR");
}

void test_frame_preprocessor_accepts_matching_bgr_contract() {
    cv::Mat bgr(3, 4, CV_8UC3, cv::Scalar(10, 20, 30));
    std::string error;

    const bool ok = normalize_frame(bgr, 4, 3, &error);

    expect_true(ok, "matching BGR frame normalizes successfully: " + error);
    expect_true(bgr.cols == 4 && bgr.rows == 3, "matching BGR frame keeps configured size");
    expect_true(bgr.type() == CV_8UC3, "matching BGR frame keeps CV_8UC3 type");
}

void test_frame_preprocessor_rejects_empty_frame() {
    cv::Mat empty;
    std::string error;

    const bool ok = normalize_frame(empty, 4, 3, &error);

    expect_true(!ok, "empty frame is rejected");
    expect_true(contains(error, "empty"), "empty frame error explains failure");
}

void test_frame_preprocessor_rejects_invalid_target_size() {
    cv::Mat bgr(3, 4, CV_8UC3, cv::Scalar(10, 20, 30));
    std::string error;

    const bool ok = normalize_frame(bgr, 0, 3, &error);

    expect_true(!ok, "invalid target size is rejected");
    expect_true(contains(error, "positive") || contains(error, "size"),
                "invalid target size error explains failure");
}

void test_frame_preprocessor_rejects_unsupported_channel_count() {
    cv::Mat two_channel(3, 4, CV_8UC2, cv::Scalar(10, 20));
    std::string error;

    const bool ok = normalize_frame(two_channel, 4, 3, &error);

    expect_true(!ok, "unsupported channel count is rejected");
    expect_true(contains(error, "channel"), "unsupported channel count error explains failure");
}

void test_frame_preprocessor_rejects_non_8_bit_depth() {
    cv::Mat high_depth(3, 4, CV_16UC3, cv::Scalar(1000, 2000, 3000));
    std::string error;

    const bool ok = normalize_frame(high_depth, 4, 3, &error);

    expect_true(!ok, "non-8-bit frame is rejected");
    expect_true(contains(error, "8-bit") || contains(error, "depth"),
                "non-8-bit frame error explains failure");
}

void test_load_config_reads_environment_and_falls_back_on_invalid_values() {
    setenv("TV_VIDEO_PATH", "/tmp/tapevision/video.mp4", 1);
    setenv("TV_ENGINE_PATH", "/tmp/tapevision/model.engine", 1);
    setenv("TV_PENDING_SPOOL_PATH", "/tmp/tapevision/pending", 1);
    setenv("TV_MINIO_OBJECT_ROOT", "/tmp/tapevision/minio", 1);
    setenv("TV_MINIO_BUCKET", "paper-tape-evidence", 1);
    setenv("TV_MYSQL_EVENT_LOG_PATH", "/tmp/tapevision/mysql/events.sql", 1);
    setenv("TV_REDIS_EVENT_LOG_PATH", "/tmp/tapevision/redis/events.stream", 1);
    setenv("MINIO_ENDPOINT", "http://127.0.0.1:9000", 1);
    setenv("MINIO_ACCESS_KEY", "tapevision", 1);
    setenv("MINIO_SECRET_KEY", "tapevision123", 1);
    setenv("MYSQL_DSN", "mysql://tapevision:tapevision123@127.0.0.1:3306/tapevision", 1);
    setenv("REDIS_URL", "redis://127.0.0.1:6379/0", 1);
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
    expect_true(config.pending_spool_path == "/tmp/tapevision/pending", "pending spool path comes from environment");
    expect_true(config.minio_object_root == "/tmp/tapevision/minio", "MinIO object root comes from environment");
    expect_true(config.minio_bucket == "paper-tape-evidence", "MinIO bucket comes from environment");
    expect_true(config.mysql_event_log_path == "/tmp/tapevision/mysql/events.sql",
                "MySQL event log path comes from environment");
    expect_true(config.redis_event_log_path == "/tmp/tapevision/redis/events.stream",
                "Redis event log path comes from environment");
    expect_true(config.minio_endpoint == "http://127.0.0.1:9000", "MinIO endpoint comes from environment");
    expect_true(config.minio_access_key == "tapevision", "MinIO access key comes from environment");
    expect_true(config.minio_secret_key == "tapevision123", "MinIO secret key comes from environment");
    expect_true(config.mysql_dsn == "mysql://tapevision:tapevision123@127.0.0.1:3306/tapevision",
                "MySQL DSN comes from environment");
    expect_true(config.redis_url == "redis://127.0.0.1:6379/0", "Redis URL comes from environment");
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

    setenv("TV_DEFECT_THRESHOLD", "nan", 1);

    const AppConfig nan_fallback = load_config();
    expect_true(nearly_equal(nan_fallback.defect_threshold, kDefectThreshold),
                "nan defect threshold falls back to default");

    unsetenv("TV_VIDEO_PATH");
    unsetenv("TV_ENGINE_PATH");
    unsetenv("TV_PENDING_SPOOL_PATH");
    unsetenv("TV_MINIO_OBJECT_ROOT");
    unsetenv("TV_MINIO_BUCKET");
    unsetenv("TV_MYSQL_EVENT_LOG_PATH");
    unsetenv("TV_REDIS_EVENT_LOG_PATH");
    unsetenv("MINIO_ENDPOINT");
    unsetenv("MINIO_ACCESS_KEY");
    unsetenv("MINIO_SECRET_KEY");
    unsetenv("MYSQL_DSN");
    unsetenv("REDIS_URL");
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

void test_minio_evidence_store_writes_s3_object() {
    char dir_template[] = "/tmp/tapevision-minio-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a MinIO object root");

    MinioEvidenceStore store(dir, "paper-tape-evidence");
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(100, 80, 60));
    std::string error;

    const EvidenceWriteResult result =
        store.write_evidence_image("nested/defect frame 11.jpg", image, &error);

    expect_true(result.ok, "MinIO evidence object is written: " + error);
    expect_true(result.image_ref == "s3://paper-tape-evidence/defect_frame_11.jpg",
                "evidence ref is an S3-style URI");
    expect_true(result.image_path.find("/paper-tape-evidence/defect_frame_11.jpg") != std::string::npos,
                "evidence object lands under the bucket directory");
    expect_true(static_cast<bool>(std::ifstream(result.image_path.c_str())),
                "evidence object exists on disk in the local MinIO adapter");
}

void test_mysql_event_store_writes_insert_statement() {
    char dir_template[] = "/tmp/tapevision-mysql-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a MySQL replay directory");

    MySqlEventStore store(std::string(dir) + "/mysql/defect_events.sql");
    std::string error;
    const bool written =
        store.write_defect_event(42,
                                 0.91f,
                                 3,
                                 "s3://paper-tape-evidence/defect_42.jpg",
                                 "defect 'paper' frame.jpg",
                                 &error);

    expect_true(written, "MySQL event store writes replay SQL: " + error);
    const std::string sql = read_file(std::string(dir) + "/mysql/defect_events.sql");
    expect_true(contains(sql, "INSERT INTO defect_events"), "event index is a MySQL insert");
    expect_true(contains(sql, "42, 'HAS_DEFECT', 3, 0.91"), "event insert stores defect fields");
    expect_true(contains(sql, "s3://paper-tape-evidence/defect_42.jpg"), "event insert stores image URI");
    expect_true(contains(sql, "defect \\'paper\\' frame.jpg"), "event insert escapes SQL quotes");
}

void test_mysql_event_store_writes_stable_event_id_and_upsert() {
    char dir_template[] = "/tmp/tapevision-mysql-idempotent-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a MySQL idempotency replay directory");

    MySqlEventStore store(std::string(dir) + "/mysql/defect_events.sql");
    std::string error;
    const bool written =
        store.write_defect_event(42,
                                 0.91f,
                                 3,
                                 "s3://paper-tape-evidence/defect_42.jpg",
                                 "defect_42.jpg",
                                 &error);

    expect_true(written, "MySQL event store writes idempotent replay SQL: " + error);
    const std::string sql = read_file(std::string(dir) + "/mysql/defect_events.sql");
    expect_true(contains(sql, "event_id"), "event insert includes event_id");
    expect_true(contains(sql, "tapevision:42:3:defect_42.jpg"),
                "event id is stable for the same defect event");
    expect_true(contains(sql, "ON DUPLICATE KEY UPDATE"),
                "event insert uses MySQL upsert semantics");
}

void test_redis_event_queue_writes_stream_command() {
    char dir_template[] = "/tmp/tapevision-redis-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a Redis replay directory");

    RedisEventQueue queue(std::string(dir) + "/redis/defect_events.stream");
    std::string error;
    const bool published =
        queue.publish_storage_event(43, 7, "defect_43.jpg", "s3://paper-tape-evidence/defect_43.jpg", &error);

    expect_true(published, "Redis event queue writes replay stream command: " + error);
    const std::string stream = read_file(std::string(dir) + "/redis/defect_events.stream");
    expect_true(contains(stream, "XADD tapevision:defect-events"), "Redis event uses stream command shape");
    expect_true(contains(stream, "frame_id 43"), "Redis event contains frame id");
    expect_true(contains(stream, "event_id tapevision:43:7:defect_43.jpg"),
                "Redis event contains stable event id");
    expect_true(contains(stream, "s3://paper-tape-evidence/defect_43.jpg"),
                "Redis event contains image URI");
}

void test_storage_service_writes_minio_mysql_and_redis() {
    char dir_template[] = "/tmp/tapevision-storage-service-ok-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates storage-service directory");

    const StorageConfig config = test_storage_config(dir);
    StorageService storage(config);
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
    expect_true(result.image_ref == "s3://tapevision-evidence/defect_frame_11.jpg",
                "storage returns S3 evidence image ref");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) +
        "/minio_objects/tapevision-evidence/defect_frame_11.jpg").c_str())),
                "storage writes MinIO evidence object");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) + "/mysql/defect_events.sql").c_str())),
                "storage writes MySQL event replay log");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) + "/redis/defect_events.stream").c_str())),
                "storage writes Redis stream replay log");
    expect_true(storage.pending_count(10) == 0U, "no pending events remain after success");
}

void test_storage_service_creates_nested_storage_directories() {
    char dir_template[] = "/tmp/tapevision-storage-service-nested-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates nested storage-service directory");

    StorageConfig config;
    config.pending_spool_path = std::string(dir) + "/var/lib/tapevision/pending/spool";
    config.minio_object_root = std::string(dir) + "/var/lib/tapevision/minio/objects";
    config.minio_bucket = "tapevision-evidence";
    config.mysql_event_log_path = std::string(dir) + "/var/lib/tapevision/mysql/replay/events.sql";
    config.redis_event_log_path = std::string(dir) + "/var/lib/tapevision/redis/replay/events.stream";

    StorageService storage(config);
    StorageRequest request;
    request.frame_id = 21;
    request.confidence = 0.91f;
    request.class_id = 2;
    request.object_name = "defect_frame_21.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(80, 90, 100));

    const StorageResult result = storage.store_defect(request);

    expect_true(result.ok, "storage service creates nested backend paths: " + result.error);
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) +
        "/var/lib/tapevision/minio/objects/tapevision-evidence/defect_frame_21.jpg").c_str())),
                "nested MinIO object path is created");
    expect_true(static_cast<bool>(std::ifstream(config.mysql_event_log_path.c_str())),
                "nested MySQL replay path is created");
    expect_true(static_cast<bool>(std::ifstream(config.redis_event_log_path.c_str())),
                "nested Redis replay path is created");
}

void test_storage_service_persists_pending_when_minio_write_fails() {
    char dir_template[] = "/tmp/tapevision-storage-service-evidence-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates evidence-failure directory");

    const StorageConfig config = test_storage_config(dir);
    int fd = open(config.minio_object_root.c_str(), O_CREAT | O_WRONLY, 0644);
    expect_true(fd >= 0, "file at MinIO object root blocks bucket directory creation");
    close(fd);

    StorageService storage(config);
    StorageRequest request;
    request.frame_id = 12;
    request.confidence = 0.92f;
    request.class_id = 3;
    request.object_name = "defect_frame_12.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(20, 30, 40));

    const StorageResult result = storage.store_defect(request);

    expect_true(!result.ok, "storage reports MinIO write failure");
    expect_true(result.pending_saved,
                "MinIO failure saves pending event to local spool");
    expect_true(storage.pending_count(10) == 1U, "evidence failure pending event is discoverable");
    expect_true(contains(result.error, "evidence") || contains(result.error, "MinIO"),
                "storage result names object storage step");
}

void test_storage_service_persists_pending_when_mysql_write_fails() {
    char dir_template[] = "/tmp/tapevision-storage-service-mysql-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates MySQL-failure directory");
    const StorageConfig config = test_storage_config(dir);
    expect_true(mkdir((std::string(dir) + "/mysql").c_str(), 0755) == 0,
                "MySQL replay parent directory is created");
    expect_true(mkdir(config.mysql_event_log_path.c_str(), 0755) == 0,
                "directory at MySQL replay log path forces event write failure");

    StorageService storage(config);
    StorageRequest request;
    request.frame_id = 13;
    request.confidence = 0.93f;
    request.class_id = 4;
    request.object_name = "defect_frame_13.jpg";
    request.evidence = cv::Mat(8, 8, CV_8UC3, cv::Scalar(40, 50, 60));

    const StorageResult result = storage.store_defect(request);

    expect_true(!result.ok, "storage reports MySQL write failure");
    expect_true(result.pending_saved, "MySQL failure saves pending event");
    expect_true(storage.pending_count(10) == 1U, "one pending event is discoverable");
}

void test_storage_service_retry_pending_recovers_event() {
    char dir_template[] = "/tmp/tapevision-storage-service-retry-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates retry directory");

    const StorageConfig config = test_storage_config(dir);
    PendingDefectStore pending_store(config.pending_spool_path);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(90, 70, 50));
    std::string error;
    const bool saved = pending_store.enqueue_failed_storage(
        14, 0.94f, 5, "defect_frame_14.jpg", image, &error);
    expect_true(saved, "retry setup persists pending event: " + error);

    StorageService storage(config);
    expect_true(storage.pending_count(10) == 1U, "pending event exists before retry");

    const PendingRecoveryResult result = storage.retry_pending(10);

    expect_true(result.attempted == 1U, "retry attempts one pending event");
    expect_true(result.recovered == 1U, "retry recovers one pending event");
    expect_true(result.still_pending == 0U, "retry leaves no event pending");
    expect_true(storage.pending_count(10) == 0U, "pending count drops after retry");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) +
        "/minio_objects/tapevision-evidence/defect_frame_14.jpg").c_str())),
                "retry writes MinIO evidence object");
    expect_true(static_cast<bool>(std::ifstream((std::string(dir) + "/mysql/defect_events.sql").c_str())),
                "retry writes MySQL event replay log");
}

void test_pending_defect_store_persists_failed_storage_for_retry() {
    char dir_template[] = "/tmp/tapevision-pending-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a pending-store temporary directory");

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(10, 20, 30));
    std::string error;

    const bool saved = store.enqueue_failed_storage(7, 0.86f, 2, "defect_frame_7.jpg", image, &error);
    expect_true(saved, "failed storage is persisted locally: " + error);

    const std::vector<PendingDefectEvent> pending = store.load_pending(10);
    expect_true(pending.size() == 1, "one pending event can be loaded");
    expect_true(pending[0].frame_id == 7, "pending event preserves frame id");
    expect_true(pending[0].class_id == 2, "pending event preserves class id");
    expect_true(pending[0].object_name == "defect_frame_7.jpg", "pending event preserves object name");
    expect_true(pending[0].image_path.find("/images/defect_frame_7.jpg") != std::string::npos,
                "pending event points to local evidence image");

    const bool removed = store.mark_recovered(pending[0], &error);
    expect_true(removed, "recovered pending event is removed: " + error);
    expect_true(store.load_pending(10).empty(), "pending event no longer appears after recovery");
}

void test_pending_defect_store_creates_nested_spool_directories() {
    char dir_template[] = "/tmp/tapevision-pending-nested-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a nested pending-store temporary directory");

    PendingDefectStore store(std::string(dir) + "/var/lib/tapevision/pending/spool");
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(10, 20, 30));
    std::string error;

    const bool saved = store.enqueue_failed_storage(22, 0.86f, 2, "defect_frame_22.jpg", image, &error);
    expect_true(saved, "pending store creates nested spool directories: " + error);
    expect_true(store.load_pending(10).size() == 1U,
                "nested pending spool event is discoverable");
}

void test_pending_defect_store_cleans_image_when_metadata_publish_fails() {
    char dir_template[] = "/tmp/tapevision-pending-publish-fail-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates publish-failure directory");

    const std::string root_dir = std::string(dir);
    const std::string image_dir = root_dir + "/images";
    const std::string meta_dir = root_dir + "/meta";
    expect_true(mkdir(image_dir.c_str(), 0755) == 0, "pending image directory is created");
    expect_true(mkdir(meta_dir.c_str(), 0755) == 0, "pending meta directory is created");

    const std::string image_path = image_dir + "/defect_frame_15.jpg";
    const std::string meta_path = meta_dir + "/defect_frame_15.jpg.pending";
    const std::string tmp_meta_path = meta_path + ".tmp";
    expect_true(mkdir(meta_path.c_str(), 0755) == 0,
                "directory at metadata path blocks metadata publication");
    std::ofstream blocker((meta_path + "/blocker").c_str());
    blocker << "keep metadata directory non-empty";
    blocker.close();

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(15, 25, 35));
    std::string error;

    const bool saved = store.enqueue_failed_storage(
        15, 0.95f, 6, "defect_frame_15.jpg", image, &error);

    struct stat path_stat;
    expect_true(!saved, "metadata publication failure is reported");
    expect_true(stat(image_path.c_str(), &path_stat) != 0 && errno == ENOENT,
                "pending image is removed after metadata publication failure");
    expect_true(stat(tmp_meta_path.c_str(), &path_stat) != 0 && errno == ENOENT,
                "temporary metadata is removed after publication failure");
}

void test_pending_defect_store_keeps_metadata_when_image_cleanup_fails() {
    char dir_template[] = "/tmp/tapevision-pending-cleanup-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a pending cleanup temporary directory");

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(30, 20, 10));
    std::string error;

    const bool saved = store.enqueue_failed_storage(
        8, 0.87f, 3, "defect_frame_8.jpg", image, &error);
    expect_true(saved, "pending event is persisted before cleanup failure: " + error);

    const std::vector<PendingDefectEvent> pending = store.load_pending(10);
    expect_true(pending.size() == 1, "pending cleanup test loads one event");
    expect_true(unlink(pending[0].image_path.c_str()) == 0, "pending image is removed for failure setup");
    expect_true(mkdir(pending[0].image_path.c_str(), 0755) == 0,
                "pending image path is replaced with a directory");

    const std::string blocker_path = pending[0].image_path + "/blocker";
    std::ofstream blocker(blocker_path.c_str());
    blocker << "keep directory non-empty";
    blocker.close();
    expect_true(static_cast<bool>(std::ifstream(blocker_path.c_str())),
                "non-empty directory forces image removal failure");

    const bool removed = store.mark_recovered(pending[0], &error);
    expect_true(!removed, "partial pending cleanup reports image removal failure");

    struct stat metadata_stat;
    expect_true(stat(pending[0].meta_path.c_str(), &metadata_stat) == 0,
                "metadata remains after image cleanup failure");
    const std::vector<PendingDefectEvent> remaining = store.load_pending(10);
    expect_true(remaining.size() == 1, "failed cleanup event remains discoverable");
    expect_true(remaining[0].frame_id == 8, "discoverable cleanup event preserves frame id");
}

void test_pending_defect_store_preserves_image_when_cleanup_transition_fails() {
    char dir_template[] = "/tmp/tapevision-pending-transition-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a pending transition temporary directory");

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(50, 40, 30));
    std::string error;

    const bool saved = store.enqueue_failed_storage(
        9, 0.88f, 4, "defect_frame_9.jpg", image, &error);
    expect_true(saved, "pending event is persisted before transition failure: " + error);

    const std::vector<PendingDefectEvent> pending = store.load_pending(10);
    expect_true(pending.size() == 1, "pending transition test loads one event");

    PendingDefectEvent blocked = pending[0];
    blocked.meta_path = std::string(dir) + "/blocked.pending";
    std::ofstream blocked_meta(blocked.meta_path.c_str());
    blocked_meta << "blocked transition";
    blocked_meta.close();

    const std::string collision_path = blocked.meta_path + ".recovered";
    expect_true(mkdir(collision_path.c_str(), 0755) == 0,
                "cleanup marker collision directory is created");
    std::ofstream collision_file((collision_path + "/blocker").c_str());
    collision_file << "prevent rename replacement";
    collision_file.close();

    const bool removed = store.mark_recovered(blocked, &error);
    expect_true(!removed, "failed cleanup transition is reported");

    struct stat image_stat;
    expect_true(stat(blocked.image_path.c_str(), &image_stat) == 0,
                "pending image remains when cleanup transition fails");
    expect_true(store.load_pending(10).size() == 1,
                "original pending event remains discoverable after transition failure");
}

void test_pending_defect_store_finishes_interrupted_completed_cleanup() {
    char dir_template[] = "/tmp/tapevision-pending-completed-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a completed cleanup temporary directory");

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(70, 60, 50));
    std::string error;

    const bool saved = store.enqueue_failed_storage(
        10, 0.89f, 5, "defect_frame_10.jpg", image, &error);
    expect_true(saved, "pending event is persisted before interrupted cleanup: " + error);

    const std::vector<PendingDefectEvent> pending = store.load_pending(10);
    expect_true(pending.size() == 1, "completed cleanup test loads one event");
    const std::string completed_meta_path = pending[0].meta_path + ".recovered";
    expect_true(rename(pending[0].meta_path.c_str(), completed_meta_path.c_str()) == 0,
                "pending metadata is moved to completed cleanup marker");

    expect_true(store.load_pending(10).empty(),
                "completed cleanup marker is not returned as pending storage");

    struct stat path_stat;
    expect_true(stat(pending[0].image_path.c_str(), &path_stat) != 0 && errno == ENOENT,
                "interrupted completed cleanup removes the pending image");
    expect_true(stat(completed_meta_path.c_str(), &path_stat) != 0 && errno == ENOENT,
                "interrupted completed cleanup removes the marker");
}

void test_video_frame_source_reports_open_failure() {
    VideoFrameSource source("/tmp/tapevision-missing-video-file.mp4", false);
    cv::Mat frame;
    std::string error;

    const FrameReadResult result = source.read_next(frame, &error);

    expect_true(result == FrameReadResult::OpenFailed,
                "missing video reports open failure");
    expect_true(contains(error, "open video"), "open failure error is specific");
}

void test_video_frame_source_repeated_open_failure_stays_failed() {
    VideoFrameSource source("/tmp/tapevision-missing-video-file.mp4", false);
    cv::Mat frame;
    std::string error;

    const FrameReadResult first_result = source.read_next(frame, &error);
    expect_true(first_result == FrameReadResult::OpenFailed,
                "first missing video read reports open failure");

    error.clear();
    const FrameReadResult second_result = source.read_next(frame, &error);
    expect_true(second_result == FrameReadResult::OpenFailed,
                "second missing video read reports open failure again");
    expect_true(contains(error, "open video"), "repeated open failure error is specific");
}

void test_video_frame_source_reads_frame_from_valid_video() {
    TempVideoFile video(1);
    VideoFrameSource source(video.path(), false);
    cv::Mat frame;
    std::string error;

    const FrameReadResult result = source.read_next(frame, &error);

    expect_true(result == FrameReadResult::Frame, "valid video returns a frame: " + error);
    expect_true(!frame.empty(), "valid video frame is non-empty");
}

void test_video_frame_source_non_loop_end_of_stream_is_stable() {
    TempVideoFile video(1);
    VideoFrameSource source(video.path(), false);
    cv::Mat frame;
    std::string error;

    const FrameReadResult frame_result = source.read_next(frame, &error);
    expect_true(frame_result == FrameReadResult::Frame, "non-loop video returns its frame: " + error);

    const FrameReadResult end_result = source.read_next(frame, &error);
    expect_true(end_result == FrameReadResult::EndOfStream,
                "non-loop video reports end of stream after last frame");

    const FrameReadResult repeated_end_result = source.read_next(frame, &error);
    expect_true(repeated_end_result == FrameReadResult::EndOfStream,
                "non-loop video keeps reporting end of stream");
}

void test_video_frame_source_loop_rewinds_after_end_of_stream() {
    TempVideoFile video(1);
    VideoFrameSource source(video.path(), true);
    cv::Mat frame;
    std::string error;

    const FrameReadResult first_result = source.read_next(frame, &error);
    expect_true(first_result == FrameReadResult::Frame, "loop video returns first frame: " + error);

    frame.release();
    const FrameReadResult loop_result = source.read_next(frame, &error);
    expect_true(loop_result == FrameReadResult::Frame, "loop video rewinds and returns a frame: " + error);
    expect_true(!frame.empty(), "rewound loop video frame is non-empty");
}

}  // namespace

int main() {
    test_blocking_queue_rejects_zero_capacity();
    test_blocking_queue_supports_move_only_non_default_constructible_items();
    test_blocking_queue_pop_false_preserves_destination();
    test_blocking_queue_drop_oldest_preserves_newest_items();
    test_blocking_queue_releasing_pop_returns_pool_item_before_waiting();
    test_blocking_queue_timed_pop_reports_timeout_and_closed();
    test_frame_configuration_validation_reports_geometry_and_pool_limits();
    test_frame_interval_preserves_sub_millisecond_precision();
    test_frame_interval_rejects_unrepresentable_fps();
    test_detection_confidence_must_be_strictly_above_threshold();
    test_defect_filter_uses_strict_threshold_and_class_policy();
    test_trt_detector_interface_does_not_own_defect_policy();
    test_frame_preprocessor_converts_gray_to_bgr_and_resizes();
    test_frame_preprocessor_converts_bgra_to_bgr();
    test_frame_preprocessor_accepts_matching_bgr_contract();
    test_frame_preprocessor_rejects_empty_frame();
    test_frame_preprocessor_rejects_invalid_target_size();
    test_frame_preprocessor_rejects_unsupported_channel_count();
    test_frame_preprocessor_rejects_non_8_bit_depth();
    test_load_config_reads_environment_and_falls_back_on_invalid_values();
    test_minio_evidence_store_writes_s3_object();
    test_mysql_event_store_writes_insert_statement();
    test_mysql_event_store_writes_stable_event_id_and_upsert();
    test_redis_event_queue_writes_stream_command();
    test_storage_service_writes_minio_mysql_and_redis();
    test_storage_service_creates_nested_storage_directories();
    test_storage_service_persists_pending_when_minio_write_fails();
    test_storage_service_persists_pending_when_mysql_write_fails();
    test_storage_service_retry_pending_recovers_event();
    test_pending_defect_store_persists_failed_storage_for_retry();
    test_pending_defect_store_creates_nested_spool_directories();
    test_pending_defect_store_cleans_image_when_metadata_publish_fails();
    test_pending_defect_store_keeps_metadata_when_image_cleanup_fails();
    test_pending_defect_store_preserves_image_when_cleanup_transition_fails();
    test_pending_defect_store_finishes_interrupted_completed_cleanup();
    test_video_frame_source_reports_open_failure();
    test_video_frame_source_repeated_open_failure_stays_failed();
    test_video_frame_source_reads_frame_from_valid_video();
    test_video_frame_source_non_loop_end_of_stream_is_stable();
    test_video_frame_source_loop_rewinds_after_end_of_stream();
    std::cout << "app_config_event_logger_test passed" << std::endl;
    return 0;
}
