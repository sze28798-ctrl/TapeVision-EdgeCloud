#include "app_config.hpp"
#include "event_logger.hpp"
#include "pending_defect_store.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include <opencv2/core.hpp>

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

void expect_true(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << std::endl;
        std::exit(1);
    }
}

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

    setenv("TV_DEFECT_THRESHOLD", "nan", 1);

    const AppConfig nan_fallback = load_config();
    expect_true(nearly_equal(nan_fallback.defect_threshold, kDefectThreshold),
                "nan defect threshold falls back to default");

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

void test_write_defect_log_writes_header_and_escapes_csv_fields() {
    char dir_template[] = "/tmp/tapevision-log-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a temporary directory");

    write_defect_log(42,
                     0.91f,
                     3,
                     "http://127.0.0.1:9333/3,abc",
                     "defect \"paper\" frame.jpg",
                     dir);

    const std::string content = read_file(std::string(dir) + "/defect_db.csv");
    expect_true(contains(content, "ts,frame_id,state,class_id,confidence,image_ref,object_name"),
                "defect log has a header");
    expect_true(contains(content, "42,HAS_DEFECT,3,0.91"), "defect log writes event fields");
    expect_true(contains(content, "\"http://127.0.0.1:9333/3,abc\""), "image_ref is CSV escaped");
    expect_true(contains(content, "\"defect \"\"paper\"\" frame.jpg\""), "object_name quotes are escaped");
}

void test_pending_defect_store_persists_failed_upload_for_retry() {
    char dir_template[] = "/tmp/tapevision-pending-test-XXXXXX";
    char* dir = mkdtemp(dir_template);
    expect_true(dir != nullptr, "mkdtemp creates a pending-store temporary directory");

    PendingDefectStore store(dir);
    cv::Mat image(8, 8, CV_8UC3, cv::Scalar(10, 20, 30));
    std::string error;

    const bool saved = store.enqueue_failed_upload(7, 0.86f, 2, "defect_frame_7.jpg", image, &error);
    expect_true(saved, "failed upload is persisted locally: " + error);

    const std::vector<PendingDefectEvent> pending = store.load_pending(10);
    expect_true(pending.size() == 1, "one pending event can be loaded");
    expect_true(pending[0].frame_id == 7, "pending event preserves frame id");
    expect_true(pending[0].class_id == 2, "pending event preserves class id");
    expect_true(pending[0].object_name == "defect_frame_7.jpg", "pending event preserves object name");
    expect_true(pending[0].image_path.find("pending_defects/images/defect_frame_7.jpg") != std::string::npos,
                "pending event points to local evidence image");

    const bool removed = store.mark_uploaded(pending[0], &error);
    expect_true(removed, "uploaded pending event is removed: " + error);
    expect_true(store.load_pending(10).empty(), "pending event no longer appears after upload");
}

}  // namespace

int main() {
    test_load_config_reads_environment_and_falls_back_on_invalid_values();
    test_write_defect_log_writes_header_and_escapes_csv_fields();
    test_pending_defect_store_persists_failed_upload_for_retry();
    std::cout << "app_config_event_logger_test passed" << std::endl;
    return 0;
}
