#ifndef PARAFASHION_RATE_LIMITER_H
#define PARAFASHION_RATE_LIMITER_H

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace parafashion_log {

inline std::string normalizeLogDirPath(const std::string &dir) {
    if (dir.empty()) {
        return "./logs";
    }
    std::string trimmed = dir;
    while (trimmed.size() > 1 && trimmed[trimmed.size() - 1] == '/') {
        trimmed.pop_back();
    }
    return trimmed;
}

inline std::tm localTimeFromTimeT(std::time_t t) {
    std::tm tm_now{};
#if defined(_WIN32)
    localtime_s(&tm_now, &t);
#else
    localtime_r(&t, &tm_now);
#endif
    return tm_now;
}

inline std::string formatSessionTimestamp(
    std::chrono::system_clock::time_point tp = std::chrono::system_clock::now()) {
    const std::time_t secs = std::chrono::system_clock::to_time_t(tp);
    const std::tm tm_now = localTimeFromTimeT(secs);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  tm_now.tm_year + 1900,
                  tm_now.tm_mon + 1,
                  tm_now.tm_mday,
                  tm_now.tm_hour,
                  tm_now.tm_min,
                  tm_now.tm_sec);
    return std::string(buf);
}

inline std::string formatLineTimestamp(
    std::chrono::system_clock::time_point tp = std::chrono::system_clock::now()) {
    const auto ms_since_epoch =
        std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch());
    long long total_ms = ms_since_epoch.count();
    long long secs_ll = total_ms / 1000;
    int ms = static_cast<int>(total_ms % 1000);
    if (ms < 0) {
        ms += 1000;
        secs_ll -= 1;
    }
    const std::tm tm_now = localTimeFromTimeT(static_cast<std::time_t>(secs_ll));
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tm_now.tm_year + 1900,
                  tm_now.tm_mon + 1,
                  tm_now.tm_mday,
                  tm_now.tm_hour,
                  tm_now.tm_min,
                  tm_now.tm_sec,
                  ms);
    return std::string(buf);
}

inline std::string buildTimestampedLogFilePath(
    const std::string &log_dir,
    const std::string &component_name,
    std::chrono::system_clock::time_point tp = std::chrono::system_clock::now()) {
    const std::string norm_dir = normalizeLogDirPath(log_dir);
    const std::string filename = formatSessionTimestamp(tp) + "-" + component_name + ".log";
    if (norm_dir == "/") {
        return std::string("/") + filename;
    }
    return norm_dir + "/" + filename;
}

inline std::string formatRateLimitedMessage(const std::string &message,
                                            std::size_t suppressed_count,
                                            std::size_t total_count = 0,
                                            bool include_total = false) {
    if (suppressed_count == 0) {
        return message;
    }
    if (include_total) {
        return message + " (repeated " + std::to_string(suppressed_count) +
               " times, total " + std::to_string(total_count) + ")";
    }
    return message + " (repeated " + std::to_string(suppressed_count) + " times)";
}

struct RateLimitConfig {
    // Emit when elapsed time since last emit reaches interval_seconds (<= 0 disables).
    double interval_seconds = 5.0;
    // Emit when occurrences since last emit reach every_n (0 disables).
    std::size_t every_n = 100;
    // Emit the first occurrence of each key immediately.
    bool emit_first = true;
};

struct RateLimitDecision {
    bool should_emit = false;
    // Occurrences accumulated since the previous emit (0 for an immediate first emit).
    std::size_t suppressed_count = 0;
    // Lifetime occurrences recorded for this key.
    std::size_t total_count = 0;
};

struct RateLimitSummary {
    std::string key;
    std::string last_message;
    std::size_t suppressed_count = 0;
    std::size_t total_count = 0;
};

class RateLimiter {
public:
    explicit RateLimiter(const RateLimitConfig &cfg = RateLimitConfig())
        : config_(cfg) {}

    void setConfig(const RateLimitConfig &cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = cfg;
    }

    RateLimitConfig config() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return config_;
    }

    RateLimitDecision record(const std::string &key,
                             const std::string &last_message = "") {
        return recordAt(key, last_message, std::chrono::steady_clock::now());
    }

    RateLimitDecision recordAt(const std::string &key,
                               const std::string &last_message,
                               std::chrono::steady_clock::time_point now) {
        std::lock_guard<std::mutex> lock(mutex_);
        RateLimitDecision decision;

        std::unordered_map<std::string, Bucket>::iterator it = buckets_.find(key);
        if (it == buckets_.end()) {
            Bucket bucket;
            bucket.has_emitted = true;
            bucket.last_emit_time = now;
            bucket.total_count = 1;
            bucket.last_message = last_message;

            if (config_.emit_first) {
                bucket.suppressed_count = 0;
                decision.should_emit = true;
                decision.suppressed_count = 0;
                decision.total_count = 1;
            } else {
                bucket.suppressed_count = 1;
                if (config_.every_n > 0 && bucket.suppressed_count >= config_.every_n) {
                    bucket.suppressed_count = 0;
                    decision.should_emit = true;
                    decision.suppressed_count = 1;
                } else {
                    decision.should_emit = false;
                    decision.suppressed_count = 1;
                }
                decision.total_count = 1;
            }

            key_order_.push_back(key);
            buckets_.insert(std::make_pair(key, bucket));
            return decision;
        }

        Bucket &bucket = it->second;
        bucket.total_count += 1;
        bucket.suppressed_count += 1;
        bucket.last_message = last_message;

        const double elapsed =
            std::chrono::duration<double>(now - bucket.last_emit_time).count();
        const bool time_hit =
            (config_.interval_seconds > 0.0 && elapsed >= config_.interval_seconds);
        const bool count_hit =
            (config_.every_n > 0 && bucket.suppressed_count >= config_.every_n);

        if (time_hit || count_hit) {
            decision.should_emit = true;
            decision.suppressed_count = bucket.suppressed_count;
            decision.total_count = bucket.total_count;
            bucket.suppressed_count = 0;
            bucket.last_emit_time = now;
        } else {
            decision.should_emit = false;
            decision.suppressed_count = bucket.suppressed_count;
            decision.total_count = bucket.total_count;
        }
        return decision;
    }

    std::vector<RateLimitSummary> flush() {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::chrono::steady_clock::time_point now =
            std::chrono::steady_clock::now();
        std::vector<RateLimitSummary> summaries;
        for (std::size_t i = 0; i < key_order_.size(); ++i) {
            const std::string &key = key_order_[i];
            std::unordered_map<std::string, Bucket>::iterator it = buckets_.find(key);
            if (it == buckets_.end()) {
                continue;
            }
            Bucket &bucket = it->second;
            if (bucket.suppressed_count > 0) {
                RateLimitSummary summary;
                summary.key = key;
                summary.last_message = bucket.last_message;
                summary.suppressed_count = bucket.suppressed_count;
                summary.total_count = bucket.total_count;
                summaries.push_back(summary);
                bucket.suppressed_count = 0;
                bucket.last_emit_time = now;
            }
        }
        return summaries;
    }

    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        buckets_.clear();
        key_order_.clear();
    }

private:
    struct Bucket {
        bool has_emitted = false;
        std::chrono::steady_clock::time_point last_emit_time;
        std::size_t suppressed_count = 0;
        std::size_t total_count = 0;
        std::string last_message;
    };

    mutable std::mutex mutex_;
    RateLimitConfig config_;
    std::vector<std::string> key_order_;
    std::unordered_map<std::string, Bucket> buckets_;
};

} // namespace parafashion_log

#endif // PARAFASHION_RATE_LIMITER_H
