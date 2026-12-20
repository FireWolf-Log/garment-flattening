#ifndef PARAFASHION_STAGE_LOGGER_H
#define PARAFASHION_STAGE_LOGGER_H

#include "param/rate_limiter.h"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>

namespace parafashion_log {

enum class Stage {
    Runtime,
    Symmetrize,
    Field,
    Tracing,
    Parametrization,
    Export
};

const char *stageName(Stage stage);

class ScopedStage;

class StageLogger {
public:
    static StageLogger &instance();

    void setLogDir(const std::string &dir);
    std::string logDir() const;

    void setRateLimitConfig(const RateLimitConfig &cfg);
    RateLimitConfig rateLimitConfig() const;

    std::string logFilePath(Stage stage) const;
    std::string currentLogFilePath() const;
    Stage currentStage() const;

    // Always writes every line of message to the current stage log file with timestamp.
    void logFileOnly(const std::string &message);

    // Always writes full message to the current stage log file, and rate-limits
    // a single-line summary to stdout (or stderr when to_stderr is true).
    void logRateLimited(const std::string &key,
                        const std::string &message,
                        bool to_stderr = false);

    // Emits any pending suppressed rate-limited summaries for the active stage
    // (or the runtime limiter when no ScopedStage is active).
    void flushCurrentStage();

    // Closes cached loggers, clears active frames/limiters, and resets state for tests.
    void resetForTests();

private:
    friend class ScopedStage;

    StageLogger();
    ~StageLogger();
    StageLogger(const StageLogger &) = delete;
    StageLogger &operator=(const StageLogger &) = delete;

    // Returns true if a new frame was pushed (false if already inside the same stage).
    bool enterStage(Stage stage);
    void exitStage(Stage stage, bool owns_scope);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class ScopedStage {
public:
    explicit ScopedStage(Stage stage)
        : stage_(stage), owns_scope_(StageLogger::instance().enterStage(stage)) {}

    ~ScopedStage() {
        StageLogger::instance().exitStage(stage_, owns_scope_);
    }

    ScopedStage(const ScopedStage &) = delete;
    ScopedStage &operator=(const ScopedStage &) = delete;

private:
    Stage stage_;
    bool owns_scope_;
};

inline void logFileOnly(const std::string &message) {
    StageLogger::instance().logFileOnly(message);
}

inline void logRateLimited(const std::string &key,
                           const std::string &message,
                           bool to_stderr = false) {
    StageLogger::instance().logRateLimited(key, message, to_stderr);
}

} // namespace parafashion_log

#endif // PARAFASHION_STAGE_LOGGER_H
