#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/core.hpp>

struct UploadResult {
    UploadResult() : ok(false) {}

    bool ok;
    std::string fid;
    std::string volume_url;
    std::string object_url;
};

class StreamUploader {
public:
    StreamUploader(const std::string& master_host = "127.0.0.1",
                   int master_port = 9333,
                   std::size_t worker_count = 2);
    ~StreamUploader();

    StreamUploader(const StreamUploader&) = delete;
    StreamUploader& operator=(const StreamUploader&) = delete;

    std::future<UploadResult> upload_defect_async(const std::string& file_path, const cv::Mat& image);
    void shutdown();

private:
    struct Job {
        std::string file_path;
        cv::Mat image;
        std::promise<UploadResult> promise;
    };

    void worker_loop();
    UploadResult upload_impl(const std::string& file_path, const cv::Mat& image);

    std::string master_host_;
    int master_port_;
    std::vector<std::thread> workers_;
    std::deque<Job> jobs_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<bool> stopping_;
};
