#include "storage_backends.hpp"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <aws/core/Aws.h>
#include <aws/core/auth/AWSCredentials.h>
#include <aws/core/client/ClientConfiguration.h>
#include <aws/core/http/Scheme.h>
#include <aws/core/utils/memory/stl/AWSStringStream.h>
#include <aws/s3/S3Client.h>
#include <aws/s3/model/PutObjectRequest.h>
#include <cppconn/driver.h>
#include <cppconn/exception.h>
#include <cppconn/prepared_statement.h>
#include <cppconn/statement.h>
#include <hiredis/hiredis.h>
#include <mysql_driver.h>
#include <opencv2/imgcodecs.hpp>

namespace {

struct AwsSdkRuntime {
    AwsSdkRuntime() {
        Aws::InitAPI(options);
    }

    ~AwsSdkRuntime() {
        Aws::ShutdownAPI(options);
    }

    Aws::SDKOptions options;
};

AwsSdkRuntime& aws_runtime() {
    static AwsSdkRuntime runtime;
    return runtime;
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

std::string make_event_id(uint64_t frame_id, int class_id, const std::string& object_name) {
    std::ostringstream out;
    out << "tapevision:" << frame_id << ":" << class_id << ":" << sanitize_object_name(object_name);
    return out.str();
}

std::string timestamp_string() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_value;
    localtime_r(&now, &tm_value);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm_value);
    return buffer;
}

bool starts_with(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

std::string aws_string_to_std(const Aws::String& value) {
    return std::string(value.c_str(), value.size());
}

struct MySqlDsn {
    std::string host_port;
    std::string user;
    std::string password;
    std::string database;
};

bool parse_mysql_dsn(const std::string& dsn, MySqlDsn* parsed, std::string* error) {
    const std::string prefix = "mysql://";
    if (!starts_with(dsn, prefix)) {
        if (error) {
            *error = "MYSQL_DSN must start with mysql://";
        }
        return false;
    }

    const std::string rest = dsn.substr(prefix.size());
    const std::string::size_type at = rest.find('@');
    const std::string::size_type slash = rest.find('/', at == std::string::npos ? 0 : at);
    if (at == std::string::npos || slash == std::string::npos || slash <= at + 1) {
        if (error) {
            *error = "MYSQL_DSN must look like mysql://user:password@host:port/database";
        }
        return false;
    }

    const std::string auth = rest.substr(0, at);
    const std::string::size_type colon = auth.find(':');
    if (colon == std::string::npos) {
        if (error) {
            *error = "MYSQL_DSN must contain user:password";
        }
        return false;
    }

    parsed->user = auth.substr(0, colon);
    parsed->password = auth.substr(colon + 1);
    parsed->host_port = rest.substr(at + 1, slash - at - 1);
    parsed->database = rest.substr(slash + 1);
    if (parsed->user.empty() || parsed->host_port.empty() || parsed->database.empty()) {
        if (error) {
            *error = "MYSQL_DSN contains an empty user, host or database";
        }
        return false;
    }
    return true;
}

struct RedisUrl {
    std::string host;
    int port;
    int database;
};

bool parse_redis_url(const std::string& url, RedisUrl* parsed, std::string* error) {
    const std::string prefix = "redis://";
    if (!starts_with(url, prefix)) {
        if (error) {
            *error = "REDIS_URL must start with redis://";
        }
        return false;
    }

    std::string rest = url.substr(prefix.size());
    const std::string::size_type slash = rest.find('/');
    std::string host_port = slash == std::string::npos ? rest : rest.substr(0, slash);
    parsed->database = slash == std::string::npos ? 0 : std::atoi(rest.substr(slash + 1).c_str());

    const std::string::size_type colon = host_port.find(':');
    parsed->host = colon == std::string::npos ? host_port : host_port.substr(0, colon);
    parsed->port = colon == std::string::npos ? 6379 : std::atoi(host_port.substr(colon + 1).c_str());
    if (parsed->host.empty() || parsed->port <= 0) {
        if (error) {
            *error = "REDIS_URL contains an invalid host or port";
        }
        return false;
    }
    return true;
}

void configure_s3_endpoint(const std::string& endpoint,
                           Aws::Client::ClientConfiguration* config,
                           std::string* endpoint_override) {
    if (starts_with(endpoint, "http://")) {
        config->scheme = Aws::Http::Scheme::HTTP;
        *endpoint_override = endpoint.substr(7);
    } else if (starts_with(endpoint, "https://")) {
        config->scheme = Aws::Http::Scheme::HTTPS;
        *endpoint_override = endpoint.substr(8);
    } else {
        config->scheme = Aws::Http::Scheme::HTTPS;
        *endpoint_override = endpoint;
    }
    config->endpointOverride = endpoint_override->c_str();
    config->region = "us-east-1";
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
    if (endpoint_.empty() || access_key_.empty() || secret_key_.empty()) {
        if (error) {
            *error = "MINIO_ENDPOINT, MINIO_ACCESS_KEY and MINIO_SECRET_KEY are required in SDK mode";
        }
        return result;
    }

    std::vector<unsigned char> encoded;
    std::vector<int> params;
    params.push_back(cv::IMWRITE_JPEG_QUALITY);
    params.push_back(90);
    if (!cv::imencode(".jpg", image, encoded, params)) {
        if (error) {
            *error = "failed to encode evidence JPEG before S3 upload";
        }
        return result;
    }

    aws_runtime();
    Aws::Client::ClientConfiguration client_config;
    std::string endpoint_override;
    configure_s3_endpoint(endpoint_, &client_config, &endpoint_override);
    Aws::Auth::AWSCredentials credentials(access_key_.c_str(), secret_key_.c_str());
    Aws::S3::S3Client client(credentials,
                             client_config,
                             Aws::Client::AWSAuthV4Signer::PayloadSigningPolicy::Never,
                             false);

    const std::string safe_object_name = sanitize_object_name(object_name);
    Aws::S3::Model::PutObjectRequest request;
    request.SetBucket(bucket_.c_str());
    request.SetKey(safe_object_name.c_str());
    request.SetContentType("image/jpeg");

    std::shared_ptr<Aws::IOStream> body =
        Aws::MakeShared<Aws::StringStream>("TapeVisionEvidenceBody");
    body->write(reinterpret_cast<const char*>(&encoded[0]), static_cast<std::streamsize>(encoded.size()));
    request.SetBody(body);

    const Aws::S3::Model::PutObjectOutcome outcome = client.PutObject(request);
    if (!outcome.IsSuccess()) {
        if (error) {
            *error = "S3 PutObject failed: " + aws_string_to_std(outcome.GetError().GetMessage());
        }
        return result;
    }

    result.ok = true;
    result.object_key = safe_object_name;
    result.image_ref = "s3://" + bucket_ + "/" + safe_object_name;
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
    MySqlDsn parsed;
    if (!parse_mysql_dsn(dsn_, &parsed, error)) {
        return false;
    }

    try {
        sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance();
        std::unique_ptr<sql::Connection> connection(
            driver->connect("tcp://" + parsed.host_port, parsed.user, parsed.password));
        connection->setSchema(parsed.database);

        std::unique_ptr<sql::Statement> schema(connection->createStatement());
        schema->execute(
            "CREATE TABLE IF NOT EXISTS defect_events ("
            "event_id VARCHAR(191) PRIMARY KEY,"
            "ts DATETIME NOT NULL,"
            "frame_id BIGINT UNSIGNED NOT NULL,"
            "state VARCHAR(32) NOT NULL,"
            "class_id INT NOT NULL,"
            "confidence FLOAT NOT NULL,"
            "image_uri TEXT NOT NULL,"
            "object_name TEXT NOT NULL"
            ")");

        std::unique_ptr<sql::PreparedStatement> statement(connection->prepareStatement(
            "INSERT INTO defect_events "
            "(event_id, ts, frame_id, state, class_id, confidence, image_uri, object_name) "
            "VALUES (?, ?, ?, 'HAS_DEFECT', ?, ?, ?, ?) "
            "ON DUPLICATE KEY UPDATE "
            "ts=VALUES(ts), state=VALUES(state), confidence=VALUES(confidence), "
            "image_uri=VALUES(image_uri), object_name=VALUES(object_name)"));
        statement->setString(1, make_event_id(frame_id, class_id, object_name));
        statement->setString(2, timestamp_string());
        statement->setString(3, std::to_string(frame_id));
        statement->setInt(4, class_id);
        statement->setDouble(5, confidence);
        statement->setString(6, image_ref);
        statement->setString(7, object_name);
        statement->executeUpdate();
        return true;
    } catch (const sql::SQLException& ex) {
        if (error) {
            *error = "MySQL Connector/C++ write failed: " + std::string(ex.what());
        }
        return false;
    } catch (const std::exception& ex) {
        if (error) {
            *error = "MySQL event write failed: " + std::string(ex.what());
        }
        return false;
    }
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
    RedisUrl parsed;
    if (!parse_redis_url(redis_url_, &parsed, error)) {
        return false;
    }

    struct timeval timeout;
    timeout.tv_sec = 2;
    timeout.tv_usec = 0;
    redisContext* context = redisConnectWithTimeout(parsed.host.c_str(), parsed.port, timeout);
    if (!context || context->err) {
        if (error) {
            *error = context ? context->errstr : "failed to allocate Redis context";
        }
        if (context) {
            redisFree(context);
        }
        return false;
    }

    if (parsed.database > 0) {
        redisReply* select_reply = static_cast<redisReply*>(
            redisCommand(context, "SELECT %d", parsed.database));
        if (!select_reply || select_reply->type == REDIS_REPLY_ERROR) {
            if (error) {
                *error = select_reply ? select_reply->str : "Redis SELECT failed";
            }
            if (select_reply) {
                freeReplyObject(select_reply);
            }
            redisFree(context);
            return false;
        }
        freeReplyObject(select_reply);
    }

    const std::string event_id = make_event_id(frame_id, class_id, object_name);
    redisReply* reply = static_cast<redisReply*>(
        redisCommand(context,
                     "XADD tapevision:defect-events * event_id %s frame_id %llu class_id %d image_uri %s",
                     event_id.c_str(),
                     static_cast<unsigned long long>(frame_id),
                     class_id,
                     image_ref.c_str()));
    if (!reply || reply->type == REDIS_REPLY_ERROR) {
        if (error) {
            *error = reply ? reply->str : "Redis XADD failed";
        }
        if (reply) {
            freeReplyObject(reply);
        }
        redisFree(context);
        return false;
    }

    freeReplyObject(reply);
    redisFree(context);
    return true;
}
