#include "event_logger.hpp"

#include <ctime>
#include <iomanip>
#include <sstream>

std::string timestamp_string() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_value;
    localtime_r(&now, &tm_value);
    std::ostringstream oss;
    oss << std::put_time(&tm_value, "%Y%m%d_%H%M%S");
    return oss.str();
}
