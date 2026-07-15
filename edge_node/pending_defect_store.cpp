#include "pending_defect_store.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>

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
        return "pending_defect.jpg";
    }
    return out;
}

std::string path_join(const std::string& lhs, const std::string& rhs) {
    if (lhs.empty() || lhs[lhs.size() - 1] == '/') {
        return lhs + rhs;
    }
    return lhs + "/" + rhs;
}

std::map<std::string, std::string> read_meta(const std::string& path) {
    std::map<std::string, std::string> values;
    std::ifstream in(path.c_str());
    std::string line;
    while (std::getline(in, line)) {
        const std::string::size_type pos = line.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        values[line.substr(0, pos)] = line.substr(pos + 1);
    }
    return values;
}

bool has_suffix(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void cleanup_unpublished_pending(const std::string& image_path,
                                 const std::string& tmp_meta_path) {
    if (std::remove(image_path.c_str()) != 0 && errno != ENOENT) {
        std::cerr << "[PendingStore] failed to remove unpublished pending image: "
                  << image_path << ": " << std::strerror(errno) << std::endl;
    }
    if (std::remove(tmp_meta_path.c_str()) != 0 && errno != ENOENT) {
        std::cerr << "[PendingStore] failed to remove unpublished pending metadata: "
                  << tmp_meta_path << ": " << std::strerror(errno) << std::endl;
    }
}

void cleanup_completed_markers(const std::string& meta_dir) {
    DIR* dir = opendir(meta_dir.c_str());
    if (!dir) {
        return;
    }

    while (true) {
        struct dirent* entry = readdir(dir);
        if (!entry) {
            break;
        }

        const std::string name(entry->d_name);
        if (!has_suffix(name, ".recovered")) {
            continue;
        }

        const std::string marker_path = path_join(meta_dir, name);
        const std::map<std::string, std::string> meta = read_meta(marker_path);
        const std::map<std::string, std::string>::const_iterator image_it = meta.find("image_path");
        if (image_it == meta.end()) {
            std::cerr << "[PendingStore] completed cleanup marker has no image_path: "
                      << marker_path << std::endl;
            continue;
        }

        if (std::remove(image_it->second.c_str()) != 0 && errno != ENOENT) {
            std::cerr << "[PendingStore] failed to finish pending image cleanup: "
                      << image_it->second << ": " << std::strerror(errno) << std::endl;
            continue;
        }
        if (std::remove(marker_path.c_str()) != 0 && errno != ENOENT) {
            std::cerr << "[PendingStore] failed to remove completed cleanup marker: "
                      << marker_path << ": " << std::strerror(errno) << std::endl;
        }
    }

    closedir(dir);
}

}  // namespace

PendingDefectStore::PendingDefectStore(const std::string& pending_spool_path)
    : root_dir_(pending_spool_path),
      image_dir_(path_join(root_dir_, "images")),
      meta_dir_(path_join(root_dir_, "meta")) {}

bool PendingDefectStore::enqueue_failed_storage(uint64_t frame_id,
                                                float confidence,
                                                int class_id,
                                                const std::string& object_name,
                                                const cv::Mat& image,
                                                std::string* error) {
    if (image.empty()) {
        if (error) {
            *error = "cannot persist empty pending image";
        }
        return false;
    }
    if (!ensure_directories(error)) {
        return false;
    }

    const std::string safe_object_name = sanitize_object_name(object_name);
    const std::string image_path = path_join(image_dir_, safe_object_name);
    const std::string meta_path = path_join(meta_dir_, safe_object_name + ".pending");
    const std::string tmp_meta_path = meta_path + ".tmp";

    std::vector<int> params;
    params.push_back(cv::IMWRITE_JPEG_QUALITY);
    params.push_back(90);
    if (!cv::imwrite(image_path, image, params)) {
        if (error) {
            *error = "failed to write pending image: " + image_path;
        }
        return false;
    }

    std::ofstream out(tmp_meta_path.c_str(), std::ios::trunc);
    if (!out) {
        if (error) {
            *error = "failed to write pending metadata: " + tmp_meta_path;
        }
        cleanup_unpublished_pending(image_path, tmp_meta_path);
        return false;
    }

    out << "frame_id=" << frame_id << "\n"
        << "confidence=" << confidence << "\n"
        << "class_id=" << class_id << "\n"
        << "object_name=" << safe_object_name << "\n"
        << "image_path=" << image_path << "\n";
    if (!out) {
        if (error) {
            *error = "failed to flush pending metadata: " + tmp_meta_path;
        }
        out.close();
        cleanup_unpublished_pending(image_path, tmp_meta_path);
        return false;
    }
    out.close();

    if (std::rename(tmp_meta_path.c_str(), meta_path.c_str()) != 0) {
        if (error) {
            *error = "failed to publish pending metadata: " + meta_path + ": " + std::strerror(errno);
        }
        cleanup_unpublished_pending(image_path, tmp_meta_path);
        return false;
    }

    return true;
}

std::vector<PendingDefectEvent> PendingDefectStore::load_pending(std::size_t max_events) const {
    std::vector<PendingDefectEvent> events;
    cleanup_completed_markers(meta_dir_);

    DIR* dir = opendir(meta_dir_.c_str());
    if (!dir) {
        return events;
    }

    while (events.size() < max_events) {
        struct dirent* entry = readdir(dir);
        if (!entry) {
            break;
        }

        const std::string name(entry->d_name);
        if (name == "." || name == ".." || !has_suffix(name, ".pending")) {
            continue;
        }

        const std::string meta_path = path_join(meta_dir_, name);
        const std::map<std::string, std::string> meta = read_meta(meta_path);
        std::map<std::string, std::string>::const_iterator frame_it = meta.find("frame_id");
        std::map<std::string, std::string>::const_iterator confidence_it = meta.find("confidence");
        std::map<std::string, std::string>::const_iterator class_it = meta.find("class_id");
        std::map<std::string, std::string>::const_iterator object_it = meta.find("object_name");
        std::map<std::string, std::string>::const_iterator image_it = meta.find("image_path");
        if (frame_it == meta.end() || confidence_it == meta.end() || class_it == meta.end() ||
            object_it == meta.end() || image_it == meta.end()) {
            continue;
        }

        PendingDefectEvent event;
        event.frame_id = static_cast<uint64_t>(std::strtoull(frame_it->second.c_str(), nullptr, 10));
        event.confidence = static_cast<float>(std::strtod(confidence_it->second.c_str(), nullptr));
        event.class_id = std::atoi(class_it->second.c_str());
        event.object_name = object_it->second;
        event.image_path = image_it->second;
        event.meta_path = meta_path;
        events.push_back(event);
    }

    closedir(dir);
    return events;
}

bool PendingDefectStore::mark_recovered(const PendingDefectEvent& event, std::string* error) const {
    if (event.meta_path.empty()) {
        if (!event.image_path.empty() && std::remove(event.image_path.c_str()) != 0 && errno != ENOENT) {
            if (error) {
                *error = "failed to remove pending image: " + event.image_path + ": " + std::strerror(errno);
            }
            return false;
        }
        return true;
    }

    const std::string completed_meta_path = event.meta_path + ".recovered";
    if (std::rename(event.meta_path.c_str(), completed_meta_path.c_str()) != 0) {
        if (error) {
            *error = "failed to mark pending metadata recovered: " + event.meta_path + ": " +
                     std::strerror(errno);
        }
        return false;
    }

    if (!event.image_path.empty() && std::remove(event.image_path.c_str()) != 0 && errno != ENOENT) {
        const int image_error = errno;
        if (std::rename(completed_meta_path.c_str(), event.meta_path.c_str()) != 0) {
            std::cerr << "[PendingStore] failed to restore pending metadata after image cleanup failure: "
                      << completed_meta_path << ": " << std::strerror(errno) << std::endl;
        }
        if (error) {
            *error = "failed to remove pending image: " + event.image_path + ": " +
                     std::strerror(image_error);
        }
        return false;
    }

    if (std::remove(completed_meta_path.c_str()) != 0 && errno != ENOENT) {
        std::cerr << "[PendingStore] recovered event is complete but cleanup marker remains: "
                  << completed_meta_path << ": " << std::strerror(errno) << std::endl;
    }
    return true;
}

std::string PendingDefectStore::root_dir() const {
    return root_dir_;
}

bool PendingDefectStore::ensure_directories(std::string* error) const {
    return make_directory(root_dir_, error) &&
           make_directory(image_dir_, error) &&
           make_directory(meta_dir_, error);
}
