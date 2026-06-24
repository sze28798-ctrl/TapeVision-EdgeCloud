#include "event_logger.hpp"

#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

std::string timestamp_string() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_value;
    localtime_r(&now, &tm_value);
    std::ostringstream oss;
    oss << std::put_time(&tm_value, "%Y%m%d_%H%M%S");
    return oss.str();
}

bool is_mount_point(const std::string& path) {
    struct stat path_stat;
    struct stat parent_stat;
    const std::string parent = path + "/..";
    if (stat(path.c_str(), &path_stat) != 0 || stat(parent.c_str(), &parent_stat) != 0) {
        return false;
    }

    return path_stat.st_dev != parent_stat.st_dev || path_stat.st_ino == parent_stat.st_ino;
}

std::string csv_escape(const std::string& value) {
    bool needs_quotes = false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == ',' || value[i] == '"' || value[i] == '\n' || value[i] == '\r') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) {
        return value;
    }

    std::string escaped = "\"";
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '"') {
            escaped += "\"\"";
        } else {
            escaped += value[i];
        }
    }
    escaped += "\"";
    return escaped;
}

bool write_defect_log(uint64_t frame_id,
                      float confidence,
                      int class_id,
                      const std::string& image_ref,
                      const std::string& object_name,
                      const std::string& lake_path) {
    const std::string log_path = lake_path + "/defect_db.csv";
    const bool need_header = std::ifstream(log_path.c_str()).peek() == std::ifstream::traits_type::eof();

    std::ofstream out(log_path.c_str(), std::ios::app);
    if (!out) {
        std::cerr << "[EventLogger] failed to open " << log_path << std::endl;
        return false;
    }

    if (need_header) {
        out << "ts,frame_id,state,class_id,confidence,image_ref,object_name\n";
    }
    out << timestamp_string() << ","
        << frame_id << ","
        << "HAS_DEFECT" << ","
        << class_id << ","
        << confidence << ","
        << csv_escape(image_ref) << ","
        << csv_escape(object_name) << "\n";
    if (!out) {
        std::cerr << "[EventLogger] failed to write " << log_path << std::endl;
        return false;
    }

    out.flush();
    if (!out) {
        std::cerr << "[EventLogger] failed to flush " << log_path << std::endl;
        return false;
    }
    return true;
}
