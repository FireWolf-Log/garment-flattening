#ifndef PARAFASHION_STAGE_LOGGER_H
#define PARAFASHION_STAGE_LOGGER_H

#include "param/rate_limiter.h"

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

enum class LogLevel {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Off   = 5
};

const char *logLevelName(LogLevel level);
bool parseLogLevel(const char *text, LogLevel &out);

enum class RateLimitKey {
    ClothSanitizingNan,
    BaryDecompFailed,
    BarySolveNumericalIssue,
    BarySolveNoConvergence,
    BarySolveInvalidInput,
    BarySolveFailed
};

struct RateLimitEntry {
    const char *key_name;
    const char *message;
    LogLevel level;
};

const RateLimitEntry &rateLimitEntry(RateLimitKey key);

class ScopedStage;

class StageLogger {
public:
    static StageLogger &instance();

    void setLogDir(const std::string &dir);
    std::string logDir() const;

    void setRateLimitConfig(const RateLimitConfig &cfg);
    RateLimitConfig rateLimitConfig() const;

    void setConsoleLevel(LogLevel level);
    LogLevel consoleLevel() const;

    void setFileLevel(LogLevel level);
    LogLevel fileLevel() const;

    std::string logFilePath(Stage stage) const;
    std::string currentLogFilePath() const;
    Stage currentStage() const;

    // Writes every line of message to the active stage's file sink and console sink,
    // filtered independently by fileLevel() and consoleLevel().
    void log(LogLevel level, const std::string &message);

    // Always writes every line of message only to the current stage log file
    // (never emitted to the console sink, even if consoleLevel() is Trace).
    void logFileOnly(const std::string &message);

    // Strictly controlled rate-limited log for pre-registered fixed messages only.
    // Always records the fixed message to the stage file sink (respecting fileLevel()),
    // and rate-limits emission to the console sink (respecting consoleLevel()).
    void logRateLimited(RateLimitKey key);

    // Closes cached loggers, clears active frames, and resets state for tests.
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

inline void log(LogLevel level, const std::string &message) {
    StageLogger::instance().log(level, message);
}

inline void logTrace(const std::string &message) {
    StageLogger::instance().log(LogLevel::Trace, message);
}

inline void logDebug(const std::string &message) {
    StageLogger::instance().log(LogLevel::Debug, message);
}

inline void logInfo(const std::string &message) {
    StageLogger::instance().log(LogLevel::Info, message);
}

inline void logWarn(const std::string &message) {
    StageLogger::instance().log(LogLevel::Warn, message);
}

inline void logError(const std::string &message) {
    StageLogger::instance().log(LogLevel::Error, message);
}

inline void logFileOnly(const std::string &message) {
    StageLogger::instance().logFileOnly(message);
}

inline void logRateLimited(RateLimitKey key) {
    StageLogger::instance().logRateLimited(key);
}

} // namespace parafashion_log

#endif // PARAFASHION_STAGE_LOGGER_H
