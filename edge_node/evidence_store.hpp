#pragma once

#include <string>

#include <opencv2/core.hpp>

struct EvidenceWriteResult {
    EvidenceWriteResult() : ok(false) {}

    bool ok;
    std::string image_ref;
    std::string image_path;
};

class EvidenceStore {
public:
    explicit EvidenceStore(const std::string& lake_path);

    EvidenceWriteResult write_evidence_image(const std::string& object_name,
                                             const cv::Mat& image,
                                             std::string* error) const;

    std::string evidence_dir() const;

private:
    std::string lake_path_;
    std::string evidence_dir_;

    bool ensure_evidence_dir(std::string* error) const;
};
