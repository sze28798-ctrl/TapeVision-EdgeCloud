#include "stream_uploader.hpp"

#include <cstdlib>
#include <iostream>
#include <utility>

#include <opencv2/imgcodecs.hpp>

#include "cpp-httplib/httplib.h"

namespace {

std::string basename_of(const std::string& path) {
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return path;
    }
    return path.substr(pos + 1);
}

bool json_string_field(const std::string& body, const std::string& field, std::string& value) {
    const std::string key = "\"" + field + "\":\"";
    const std::string::size_type begin = body.find(key);
    if (begin == std::string::npos) {
        return false;
    }
    const std::string::size_type value_begin = begin + key.size();
    const std::string::size_type value_end = body.find('"', value_begin);
    if (value_end == std::string::npos) {
        return false;
    }
    value = body.substr(value_begin, value_end - value_begin);
    return true;
}

}  // namespace

StreamUploader::StreamUploader(const std::string& master_host, int master_port, std::size_t worker_count)
    : master_host_(master_host),
      master_port_(master_port),
      stopping_(false) {
    if (worker_count == 0) {
        worker_count = 1;
    }

    workers_.reserve(worker_count);
    for (std::size_t i = 0; i < worker_count; ++i) {
        workers_.push_back(std::thread(&StreamUploader::worker_loop, this));
    }
}

StreamUploader::~StreamUploader() {
    shutdown();
}

std::future<UploadResult> StreamUploader::upload_defect_async(const std::string& file_path, const cv::Mat& image) {
    Job job;
    job.file_path = file_path;
    job.image = image.clone();
    std::future<UploadResult> result = job.promise.get_future();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            job.promise.set_value(UploadResult());
            return result;
        }
        jobs_.push_back(std::move(job));
    }
    cv_.notify_one();
    return result;
}

void StreamUploader::shutdown() {
    bool expected = false;
    if (!stopping_.compare_exchange_strong(expected, true)) {
        return;
    }

    cv_.notify_all();
    for (std::size_t i = 0; i < workers_.size(); ++i) {
        if (workers_[i].joinable()) {
            workers_[i].join();
        }
    }
}

void StreamUploader::worker_loop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopping_ || !jobs_.empty(); });
            if (stopping_ && jobs_.empty()) {
                return;
            }
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }

        job.promise.set_value(upload_impl(job.file_path, job.image));
    }
}

UploadResult StreamUploader::upload_impl(const std::string& file_path, const cv::Mat& image) {
    UploadResult result;

    if (image.empty()) {
        std::cerr << "[StreamUploader] empty image for " << file_path << std::endl;
        return result;
    }

    std::vector<unsigned char> jpeg;
    std::vector<int> params;
    params.push_back(cv::IMWRITE_JPEG_QUALITY);
    params.push_back(90);
    if (!cv::imencode(".jpg", image, jpeg, params)) {
        std::cerr << "[StreamUploader] JPEG encoding failed for " << file_path << std::endl;
        return result;
    }

    httplib::Client master(master_host_, master_port_);
    master.set_connection_timeout(2, 0);
    master.set_read_timeout(5, 0);
    master.set_write_timeout(5, 0);

    httplib::UploadFormDataItems assign_items;
    assign_items.push_back({"file", "", "", "text/plain"});
    const auto assign_res = master.Post("/dir/assign", assign_items);
    if (!assign_res || assign_res->status < 200 || assign_res->status >= 300) {
        const int status = assign_res ? assign_res->status : 0;
        std::cerr << "[StreamUploader] SeaweedFS /dir/assign failed, status=" << status << std::endl;
        return result;
    }

    // cpp-httplib has no JSON dependency; SeaweedFS returns compact url/fid fields.
    const std::string& body = assign_res->body;
    std::string url;
    std::string fid;
    std::string public_url;
    if (!json_string_field(body, "url", url) || !json_string_field(body, "fid", fid)) {
        std::cerr << "[StreamUploader] SeaweedFS assign response missing url/fid: " << body << std::endl;
        return result;
    }
    json_string_field(body, "publicUrl", public_url);

    const std::string::size_type colon = url.find(':');
    const std::string host = colon == std::string::npos ? url : url.substr(0, colon);
    const int port = colon == std::string::npos ? 9333 : std::atoi(url.substr(colon + 1).c_str());
    const std::string volume_path = "/" + fid;

    httplib::Client volume(host, port);
    volume.set_connection_timeout(2, 0);
    volume.set_read_timeout(5, 0);
    volume.set_write_timeout(5, 0);

    const std::string content(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
    httplib::UploadFormDataItems upload_items;
    upload_items.push_back({"file", content, basename_of(file_path), "image/jpeg"});

    const auto upload_res = volume.Post(volume_path.c_str(), upload_items);
    if (!upload_res || upload_res->status < 200 || upload_res->status >= 300) {
        const int status = upload_res ? upload_res->status : 0;
        std::cerr << "[StreamUploader] SeaweedFS volume upload failed, status=" << status << std::endl;
        return result;
    }

    result.ok = true;
    result.fid = fid;
    result.volume_url = url;
    const std::string ref_host = public_url.empty() ? url : public_url;
    result.object_url = "http://" + ref_host + "/" + fid;
    return result;
}
