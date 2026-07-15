#include "storage_backends.hpp"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

#include <opencv2/imgcodecs.hpp>

namespace {

bool directory_exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool make_directory(const std::string& path, std::string* error) {
    if (path.empty()) {
        if (error) {
            *error = "directory path is empty";
        }
        return false;
    }
    if (directory_exists(path)) {
        return true;
    }

    std::string current;
    std::size_t start = 0;
    if (path[0] == '/') {
        current = "/";
        start = 1;
    }

    while (start <= path.size()) {
        const std::string::size_type pos = path.find('/', start);
        const std::string part = path.substr(start, pos == std::string::npos ? pos : pos - start);
        if (!part.empty()) {
            if (current.empty()) {
                current = part;
            } else if (current == "/") {
                current += part;
            } else {
                current += "/" + part;
            }
            if (!directory_exists(current)) {
                if (mkdir(current.c_str(), 0755) != 0 &&
                    !(errno == EEXIST && directory_exists(current))) {
                    if (error) {
                        *error = "mkdir " + current + " failed: " + std::strerror(errno);
                    }
                    return false;
                }
            }
        }
        if (pos == std::string::npos) {
            break;
        }
        start = pos + 1;
    }
    return directory_exists(path);
}

std::string path_join(const std::string& lhs, const std::string& rhs) {
    if (lhs.empty() || lhs[lhs.size() - 1] == '/') {
        return lhs + rhs;
    }
    return lhs + "/" + rhs;
}

std::string parent_dir(const std::string& path) {
    const std::string::size_type pos = path.find_last_of('/');
    if (pos == std::string::npos) {
        return ".";
    }
    if (pos == 0) {
        return "/";
    }
    return path.substr(0, pos);
}

std::string basename_safe(const std::string& path) {
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return path;
    }
    return path.substr(pos + 1);
}

std::string sanitize_object_name(const std::string& object_name) {
    const std::string base = basename_safe(object_name);
    std::string out;
    out.reserve(base.size());
    for (std::size_t i = 0; i < base.size(); ++i) {
        const char c = base[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        out += ok ? c : '_';
    }
    if (out.empty()) {
        return "defect_evidence.jpg";
    }
    return out;
}

std::string sql_escape(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\'' || value[i] == '\\') {
            escaped += '\\';
        }
        escaped += value[i];
    }
    return escaped;
}

std::string timestamp_string() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_value;
    localtime_r(&now, &tm_value);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm_value);
    return buffer;
}

std::string make_event_id(uint64_t frame_id, int class_id, const std::string& object_name) {
    std::ostringstream out;
    out << "tapevision:" << frame_id << ":" << class_id << ":" << sanitize_object_name(object_name);
    return out.str();
}

}  // namespace

MinioEvidenceStore::MinioEvidenceStore(const std::string& object_root,
                                       const std::string& bucket,
                                       const std::string& endpoint,
                                       const std::string& access_key,
                                       const std::string& secret_key)
    : object_root_(object_root),
      bucket_(bucket),
      endpoint_(endpoint),
      access_key_(access_key),
      secret_key_(secret_key) {}

EvidenceWriteResult MinioEvidenceStore::write_evidence_image(const std::string& object_name,
                                                             const cv::Mat& image,
                                                             std::string* error) const {
    EvidenceWriteResult result;
    if (image.empty()) {
        if (error) {
            *error = "cannot write empty evidence image";
        }
        return result;
    }
    if (!make_directory(object_root_, error)) {
        return result;
    }
    const std::string bucket_dir = path_join(object_root_, bucket_);
    if (!make_directory(bucket_dir, error)) {
        return result;
    }

    const std::string safe_object_name = sanitize_object_name(object_name);
    const std::string image_path = path_join(bucket_dir, safe_object_name);
    std::vector<int> params;
    params.push_back(cv::IMWRITE_JPEG_QUALITY);
    params.push_back(90);
    if (!cv::imwrite(image_path, image, params)) {
        if (error) {
            *error = "failed to write MinIO object image: " + image_path;
        }
        return result;
    }

    result.ok = true;
    result.object_key = safe_object_name;
    result.image_ref = "s3://" + bucket_ + "/" + safe_object_name;
    result.image_path = image_path;
    return result;
}

MySqlEventStore::MySqlEventStore(const std::string& event_log_path,
                                 const std::string& dsn)
    : event_log_path_(event_log_path),
      dsn_(dsn) {}

bool MySqlEventStore::write_defect_event(uint64_t frame_id,
                                         float confidence,
                                         int class_id,
                                         const std::string& image_ref,
                                         const std::string& object_name,
                                         std::string* error) const {
    if (!make_directory(parent_dir(event_log_path_), error)) {
        return false;
    }
    std::ofstream out(event_log_path_.c_str(), std::ios::app);
    if (!out) {
        if (error) {
            *error = "failed to open MySQL event replay log: " + event_log_path_;
        }
        return false;
    }
    out << "INSERT INTO defect_events "
        << "(event_id, ts, frame_id, state, class_id, confidence, image_uri, object_name) VALUES ('"
        << sql_escape(make_event_id(frame_id, class_id, object_name)) << "', '"
        << timestamp_string() << "', "
        << frame_id << ", 'HAS_DEFECT', "
        << class_id << ", "
        << confidence << ", '"
        << sql_escape(image_ref) << "', '"
        << sql_escape(object_name) << "') "
        << "ON DUPLICATE KEY UPDATE "
        << "ts=VALUES(ts), state=VALUES(state), confidence=VALUES(confidence), "
        << "image_uri=VALUES(image_uri), object_name=VALUES(object_name);\n";
    return static_cast<bool>(out);
}

RedisEventQueue::RedisEventQueue(const std::string& event_log_path,
                                 const std::string& redis_url)
    : event_log_path_(event_log_path),
      redis_url_(redis_url) {}

bool RedisEventQueue::publish_storage_event(uint64_t frame_id,
                                            int class_id,
                                            const std::string& object_name,
                                            const std::string& image_ref,
                                            std::string* error) const {
    if (!make_directory(parent_dir(event_log_path_), error)) {
        return false;
    }
    std::ofstream out(event_log_path_.c_str(), std::ios::app);
    if (!out) {
        if (error) {
            *error = "failed to open Redis event replay log: " + event_log_path_;
        }
        return false;
    }
    out << "XADD tapevision:defect-events * event_id "
        << make_event_id(frame_id, class_id, object_name)
        << " frame_id " << frame_id
        << " class_id " << class_id
        << " image_uri " << image_ref << "\n";
    return static_cast<bool>(out);
}
