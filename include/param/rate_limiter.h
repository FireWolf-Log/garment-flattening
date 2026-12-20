#ifndef PARAFASHION_RATE_LIMITER_H
#define PARAFASHION_RATE_LIMITER_H

#include <chrono>
#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace parafashion_log {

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
