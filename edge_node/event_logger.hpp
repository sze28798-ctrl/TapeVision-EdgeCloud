#pragma once

#include <cstdint>
#include <string>

std::string timestamp_string();
bool is_mount_point(const std::string& path);
std::string csv_escape(const std::string& value);

bool write_defect_log(uint64_t frame_id,
                      float confidence,
                      int class_id,
                      const std::string& image_ref,
                      const std::string& object_name,
                      const std::string& lake_path);
