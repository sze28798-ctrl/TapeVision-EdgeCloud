#include "evidence_store.hpp"

#include <cerrno>
#include <cstring>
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
    if (directory_exists(path)) {
        return true;
    }
    if (mkdir(path.c_str(), 0755) == 0) {
        return true;
    }
    if (errno == EEXIST && directory_exists(path)) {
        return true;
    }
    if (error) {
        *error = "mkdir " + path + " failed: " + std::strerror(errno);
    }
    return false;
}

std::string path_join(const std::string& lhs, const std::string& rhs) {
    if (lhs.empty() || lhs[lhs.size() - 1] == '/') {
        return lhs + rhs;
    }
    return lhs + "/" + rhs;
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

}  // namespace

EvidenceStore::EvidenceStore(const std::string& lake_path)
    : lake_path_(lake_path),
      evidence_dir_(path_join(lake_path, "evidence")) {}

EvidenceWriteResult EvidenceStore::write_evidence_image(const std::string& object_name,
                                                        const cv::Mat& image,
                                                        std::string* error) const {
    EvidenceWriteResult result;
    if (image.empty()) {
        if (error) {
            *error = "cannot write empty evidence image";
        }
        return result;
    }
    if (!ensure_evidence_dir(error)) {
        return result;
    }

    const std::string safe_object_name = sanitize_object_name(object_name);
    const std::string image_path = path_join(evidence_dir_, safe_object_name);

    std::vector<int> params;
    params.push_back(cv::IMWRITE_JPEG_QUALITY);
    params.push_back(90);
    if (!cv::imwrite(image_path, image, params)) {
        if (error) {
            *error = "failed to write evidence image: " + image_path;
        }
        return result;
    }

    result.ok = true;
    result.image_ref = "evidence/" + safe_object_name;
    result.image_path = image_path;
    return result;
}

std::string EvidenceStore::evidence_dir() const {
    return evidence_dir_;
}

bool EvidenceStore::ensure_evidence_dir(std::string* error) const {
    return make_directory(lake_path_, error) && make_directory(evidence_dir_, error);
}
