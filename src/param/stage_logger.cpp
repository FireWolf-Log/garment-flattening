#include "param/stage_logger.h"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace parafashion_log {

namespace {

struct StageHash {
    std::size_t operator()(Stage s) const {
        return static_cast<std::size_t>(s);
    }
};

std::string toLowerCopy(const char *text) {
    std::string out;
    if (!text) {
        return out;
    }
    for (const char *p = text; *p != '\0'; ++p) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    }
    return out;
}

spdlog::level::level_enum toSpdlogLevel(LogLevel level) {
    switch (level) {
    case LogLevel::Trace:
        return spdlog::level::trace;
    case LogLevel::Debug:
        return spdlog::level::debug;
    case LogLevel::Info:
        return spdlog::level::info;
    case LogLevel::Warn:
        return spdlog::level::warn;
    case LogLevel::Error:
        return spdlog::level::err;
    case LogLevel::Off:
        return spdlog::level::off;
    }
    return spdlog::level::info;
}

std::vector<std::string> splitLines(const std::string &message) {
    std::vector<std::string> lines;
    std::size_t end = message.size();
    if (end > 0 && message[end - 1] == '\n') {
        end -= 1;
        if (end > 0 && message[end - 1] == '\r') {
            end -= 1;
        }
    }
    std::size_t start = 0;
    while (start <= end) {
        std::size_t nl = message.find('\n', start);
        if (nl == std::string::npos || nl >= end) {
            std::string line = message.substr(start, end - start);
            if (!line.empty() && line[line.size() - 1] == '\r') {
                line.pop_back();
            }
            lines.push_back(line);
            break;
        }
        std::string line = message.substr(start, nl - start);
        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
        start = nl + 1;
    }
    return lines;
}

} // namespace

const char *stageName(Stage stage) {
    switch (stage) {
    case Stage::Runtime:
        return "runtime";
    case Stage::Symmetrize:
        return "symmetrize";
    case Stage::Field:
        return "field";
    case Stage::Tracing:
        return "tracing";
    case Stage::Parametrization:
        return "parametrization";
    case Stage::Export:
        return "export";
    }
    return "runtime";
}

const char *logLevelName(LogLevel level) {
    switch (level) {
    case LogLevel::Trace:
        return "trace";
    case LogLevel::Debug:
        return "debug";
    case LogLevel::Info:
        return "info";
    case LogLevel::Warn:
        return "warn";
    case LogLevel::Error:
        return "error";
    case LogLevel::Off:
        return "off";
    }
    return "info";
}

bool parseLogLevel(const char *text, LogLevel &out) {
    const std::string lower = toLowerCopy(text);
    if (lower == "trace") {
        out = LogLevel::Trace;
        return true;
    }
    if (lower == "debug") {
        out = LogLevel::Debug;
        return true;
    }
    if (lower == "info") {
        out = LogLevel::Info;
        return true;
    }
    if (lower == "warn" || lower == "warning") {
        out = LogLevel::Warn;
        return true;
    }
    if (lower == "error" || lower == "err") {
        out = LogLevel::Error;
        return true;
    }
    if (lower == "off") {
        out = LogLevel::Off;
        return true;
    }
    return false;
}

const RateLimitEntry &rateLimitEntry(RateLimitKey key) {
    switch (key) {
    case RateLimitKey::ClothSanitizingNan: {
        static const RateLimitEntry entry = {
            "cloth_sanitizing_nan", "Sanitizing nan...", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::BaryDecompFailed: {
        static const RateLimitEntry entry = {
            "bary_decomp_failed", "ERROR: decomposition failed", LogLevel::Error};
        return entry;
    }
    case RateLimitKey::BarySolveNumericalIssue: {
        static const RateLimitEntry entry = {
            "bary_solve_numerical_issue",
            "ERROR: solving failed: NumericalIssue",
            LogLevel::Error};
        return entry;
    }
    case RateLimitKey::BarySolveNoConvergence: {
        static const RateLimitEntry entry = {
            "bary_solve_no_convergence",
            "ERROR: solving failed: NoConvergence",
            LogLevel::Error};
        return entry;
    }
    case RateLimitKey::BarySolveInvalidInput: {
        static const RateLimitEntry entry = {
            "bary_solve_invalid_input",
            "ERROR: solving failed: InvalidInput",
            LogLevel::Error};
        return entry;
    }
    case RateLimitKey::BarySolveFailed: {
        static const RateLimitEntry entry = {
            "bary_solve_failed", "ERROR: solving failed", LogLevel::Error};
        return entry;
    }
    case RateLimitKey::GlInvalidEnum: {
        static const RateLimitEntry entry = {
            "gl_invalid_enum", "OpenGL Error: Invalid Enum", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlInvalidValue: {
        static const RateLimitEntry entry = {
            "gl_invalid_value", "OpenGL Error: Invalid Value", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlInvalidOperation: {
        static const RateLimitEntry entry = {
            "gl_invalid_operation", "OpenGL Error: Invalid Operation", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlInvalidFramebufferOperation: {
        static const RateLimitEntry entry = {
            "gl_invalid_framebuffer_operation",
            "OpenGL Error: Invalid FB Operation",
            LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlOutOfMemory: {
        static const RateLimitEntry entry = {
            "gl_out_of_memory", "OpenGL Error: Out of Memory", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlStackUnderflow: {
        static const RateLimitEntry entry = {
            "gl_stack_underflow", "OpenGL Error: Stack Underflow", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlStackOverflow: {
        static const RateLimitEntry entry = {
            "gl_stack_overflow", "OpenGL Error: Stack Overflow", LogLevel::Warn};
        return entry;
    }
    case RateLimitKey::GlUnknownError: {
        static const RateLimitEntry entry = {
            "gl_unknown_error", "OpenGL Error: Unknown Error", LogLevel::Warn};
        return entry;
    }
    }
    static const RateLimitEntry fallback = {
        "bary_solve_failed", "ERROR: solving failed", LogLevel::Error};
    return fallback;
}

struct StageLogger::Impl {
    struct StageFrame {
        Stage stage;
        std::chrono::steady_clock::time_point start_time;
        bool wrote_any;
        RateLimiter limiter;
        std::unordered_map<std::string, LogLevel> key_levels;

        StageFrame(Stage s, const RateLimitConfig &cfg)
            : stage(s),
              start_time(std::chrono::steady_clock::now()),
              wrote_any(false),
              limiter(cfg) {}
    };

    struct StageEntry {
        std::string file_path;
        std::shared_ptr<spdlog::sinks::basic_file_sink_mt> file_sink;
        std::shared_ptr<spdlog::logger> dual_logger;
        std::shared_ptr<spdlog::logger> file_only_logger;
        std::shared_ptr<spdlog::logger> console_only_logger;
    };

    mutable std::mutex mutex_;
    std::string log_dir_;
    RateLimitConfig config_;
    LogLevel console_level_;
    LogLevel file_level_;
    std::shared_ptr<spdlog::sinks::stderr_color_sink_mt> console_sink_;
    std::unordered_map<Stage, StageEntry, StageHash> loggers_;
    std::vector<std::unique_ptr<StageFrame>> stack_;
    RateLimiter runtime_limiter_;
    std::unordered_map<std::string, LogLevel> runtime_key_levels_;

    Impl()
        : log_dir_("./logs"),
          console_level_(LogLevel::Debug),
          file_level_(LogLevel::Trace),
          runtime_limiter_(config_) {
        const char *env_dir = std::getenv("PARAFASHION_LOG_DIR");
        if (env_dir && env_dir[0] != '\0') {
            log_dir_ = normalizeLogDirPath(env_dir);
        }

        const char *env_interval = std::getenv("PARAFASHION_LOG_INTERVAL");
        if (env_interval && env_interval[0] != '\0') {
            char *endptr = nullptr;
            errno = 0;
            const double val = std::strtod(env_interval, &endptr);
            if (errno == 0 && endptr != env_interval && *endptr == '\0') {
                config_.interval_seconds = val;
            }
        }

        const char *env_every = std::getenv("PARAFASHION_LOG_EVERY");
        if (env_every && env_every[0] != '\0') {
            char *endptr = nullptr;
            errno = 0;
            const unsigned long long val = std::strtoull(env_every, &endptr, 10);
            if (errno == 0 && endptr != env_every && *endptr == '\0') {
                config_.every_n = static_cast<std::size_t>(val);
            }
        }

        const char *env_console_level = std::getenv("PARAFASHION_LOG_CONSOLE_LEVEL");
        if (env_console_level && env_console_level[0] != '\0') {
            LogLevel parsed = console_level_;
            if (parseLogLevel(env_console_level, parsed)) {
                console_level_ = parsed;
            }
        }

        const char *env_file_level = std::getenv("PARAFASHION_LOG_FILE_LEVEL");
        if (env_file_level && env_file_level[0] != '\0') {
            LogLevel parsed = file_level_;
            if (parseLogLevel(env_file_level, parsed)) {
                file_level_ = parsed;
            }
        }

        initConsoleSinkLocked();
        runtime_limiter_.setConfig(config_);
    }

    void initConsoleSinkLocked() {
        console_sink_ = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
        console_sink_->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
        console_sink_->set_level(toSpdlogLevel(console_level_));
    }

    std::string buildLogFilePathLocked(Stage stage) const {
        std::unordered_map<Stage, StageEntry, StageHash>::const_iterator it =
            loggers_.find(stage);
        if (it != loggers_.end() && !it->second.file_path.empty()) {
            return it->second.file_path;
        }
        return buildTimestampedLogFilePath(log_dir_, stageName(stage));
    }

    Stage currentStageLocked() const {
        if (stack_.empty()) {
            return Stage::Runtime;
        }
        return stack_.back()->stage;
    }

    StageEntry getOrCreateEntryLocked(Stage stage) {
        std::unordered_map<Stage, StageEntry, StageHash>::iterator it =
            loggers_.find(stage);
        if (it != loggers_.end()) {
            return it->second;
        }

        StageEntry entry;
        entry.console_only_logger =
            std::make_shared<spdlog::logger>(stageName(stage), console_sink_);
        entry.console_only_logger->set_level(spdlog::level::trace);

        const std::string path = buildTimestampedLogFilePath(log_dir_, stageName(stage));
        entry.file_path = path;
        try {
            entry.file_sink =
                std::make_shared<spdlog::sinks::basic_file_sink_mt>(path, false);
            entry.file_sink->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            entry.file_sink->set_level(toSpdlogLevel(file_level_));

            spdlog::sinks_init_list dual_sinks = {console_sink_, entry.file_sink};
            entry.dual_logger =
                std::make_shared<spdlog::logger>(stageName(stage), dual_sinks);
            entry.dual_logger->set_level(spdlog::level::trace);
            entry.dual_logger->flush_on(spdlog::level::trace);

            entry.file_only_logger =
                std::make_shared<spdlog::logger>(stageName(stage), entry.file_sink);
            entry.file_only_logger->set_level(spdlog::level::trace);
            entry.file_only_logger->flush_on(spdlog::level::trace);
        } catch (const std::exception &) {
            // File sink creation failed; keep console-only fallback so logs still surface.
            entry.file_sink.reset();
            entry.file_only_logger.reset();
            entry.dual_logger = entry.console_only_logger;
        }
        loggers_.insert(std::make_pair(stage, entry));
        return entry;
    }

    void flushLimiterLocked(Stage stage,
                            RateLimiter &limiter,
                            const std::unordered_map<std::string, LogLevel> &key_levels) {
        const std::vector<RateLimitSummary> summaries = limiter.flush();
        if (summaries.empty()) {
            return;
        }
        const StageEntry entry = getOrCreateEntryLocked(stage);
        for (std::size_t i = 0; i < summaries.size(); ++i) {
            const RateLimitSummary &s = summaries[i];
            std::unordered_map<std::string, LogLevel>::const_iterator it =
                key_levels.find(s.key);
            const LogLevel lvl = (it != key_levels.end()) ? it->second : LogLevel::Warn;
            writeLinesLocked(
                entry.console_only_logger,
                lvl,
                formatRateLimitedMessage(
                    s.last_message, s.suppressed_count, s.total_count, /*include_total=*/true));
        }
    }

    void writeLinesLocked(const std::shared_ptr<spdlog::logger> &logger,
                          LogLevel level,
                          const std::string &message) {
        if (!logger || level == LogLevel::Off) {
            return;
        }
        const spdlog::level::level_enum spd_level = toSpdlogLevel(level);
        const std::vector<std::string> lines = splitLines(message);
        try {
            for (std::size_t i = 0; i < lines.size(); ++i) {
                logger->log(spd_level, "{}", lines[i]);
            }
        } catch (const std::exception &) {
            // Swallow file I/O errors to keep logging non-fatal.
        }
    }

    void ensureStageStartBannerLocked() {
        if (stack_.empty()) {
            return;
        }
        StageFrame &frame = *stack_.back();
        if (!frame.wrote_any) {
            frame.wrote_any = true;
            const StageEntry entry = getOrCreateEntryLocked(frame.stage);
            writeLinesLocked(
                entry.file_only_logger,
                LogLevel::Info,
                std::string("=== Stage start: ") + stageName(frame.stage) + " ===");
        }
    }
};

StageLogger::StageLogger() : impl_(new Impl()) {}

StageLogger::~StageLogger() {}

StageLogger &StageLogger::instance() {
    static StageLogger logger;
    return logger;
}

void StageLogger::setLogDir(const std::string &dir) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->log_dir_ = normalizeLogDirPath(dir);
    impl_->loggers_.clear();
}

std::string StageLogger::logDir() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->log_dir_;
}

void StageLogger::setRateLimitConfig(const RateLimitConfig &cfg) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->config_ = cfg;
    impl_->runtime_limiter_.setConfig(cfg);
    for (std::size_t i = 0; i < impl_->stack_.size(); ++i) {
        impl_->stack_[i]->limiter.setConfig(cfg);
    }
}

RateLimitConfig StageLogger::rateLimitConfig() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->config_;
}

void StageLogger::setConsoleLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->console_level_ = level;
    if (impl_->console_sink_) {
        impl_->console_sink_->set_level(toSpdlogLevel(level));
    }
}

LogLevel StageLogger::consoleLevel() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->console_level_;
}

void StageLogger::setFileLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->file_level_ = level;
    const spdlog::level::level_enum spd_level = toSpdlogLevel(level);
    for (std::unordered_map<Stage, Impl::StageEntry, StageHash>::iterator it =
             impl_->loggers_.begin();
         it != impl_->loggers_.end();
         ++it) {
        if (it->second.file_sink) {
            it->second.file_sink->set_level(spd_level);
        }
    }
}

LogLevel StageLogger::fileLevel() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->file_level_;
}

std::string StageLogger::logFilePath(Stage stage) const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->buildLogFilePathLocked(stage);
}

std::string StageLogger::currentLogFilePath() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->buildLogFilePathLocked(impl_->currentStageLocked());
}

Stage StageLogger::currentStage() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->currentStageLocked();
}

void StageLogger::log(LogLevel level, const std::string &message) {
    if (level == LogLevel::Off) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->ensureStageStartBannerLocked();
    const Impl::StageEntry entry =
        impl_->getOrCreateEntryLocked(impl_->currentStageLocked());
    impl_->writeLinesLocked(entry.dual_logger, level, message);
}

void StageLogger::logRateLimited(RateLimitKey key) {
    const RateLimitEntry &meta = rateLimitEntry(key);
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    const Stage stage = impl_->currentStageLocked();
    impl_->ensureStageStartBannerLocked();
    const Impl::StageEntry entry = impl_->getOrCreateEntryLocked(stage);

    impl_->writeLinesLocked(entry.file_only_logger, meta.level, meta.message);

    RateLimiter &limiter =
        impl_->stack_.empty() ? impl_->runtime_limiter_ : impl_->stack_.back()->limiter;
    std::unordered_map<std::string, LogLevel> &key_levels =
        impl_->stack_.empty() ? impl_->runtime_key_levels_
                              : impl_->stack_.back()->key_levels;
    key_levels[meta.key_name] = meta.level;

    const RateLimitDecision decision = limiter.record(meta.key_name, meta.message);
    if (decision.should_emit) {
        impl_->writeLinesLocked(
            entry.console_only_logger,
            meta.level,
            formatRateLimitedMessage(
                meta.message, decision.suppressed_count, decision.total_count, /*include_total=*/true));
    }
}

bool StageLogger::enterStage(Stage stage) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    if (!impl_->stack_.empty() && impl_->stack_.back()->stage == stage) {
        return false;
    }
    impl_->stack_.push_back(
        std::unique_ptr<Impl::StageFrame>(new Impl::StageFrame(stage, impl_->config_)));
    return true;
}

void StageLogger::exitStage(Stage stage, bool owns_scope) {
    if (!owns_scope) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    if (impl_->stack_.empty()) {
        return;
    }
    // Unwind matching frame (normally stack_.back()).
    std::size_t idx = impl_->stack_.size();
    for (std::size_t i = impl_->stack_.size(); i > 0; --i) {
        if (impl_->stack_[i - 1]->stage == stage) {
            idx = i - 1;
            break;
        }
    }
    if (idx == impl_->stack_.size()) {
        return;
    }

    Impl::StageFrame &frame = *impl_->stack_[idx];
    impl_->flushLimiterLocked(frame.stage, frame.limiter, frame.key_levels);
    if (frame.wrote_any) {
        const double elapsed_sec =
            std::chrono::duration<double>(
                std::chrono::steady_clock::now() - frame.start_time)
                .count();
        std::ostringstream oss;
        oss << "=== Stage end: " << stageName(frame.stage)
            << " (" << std::fixed << std::setprecision(3)
            << elapsed_sec << " s) ===";
        const Impl::StageEntry entry = impl_->getOrCreateEntryLocked(frame.stage);
        impl_->writeLinesLocked(entry.file_only_logger, LogLevel::Info, oss.str());
    }
    impl_->stack_.erase(impl_->stack_.begin() + static_cast<std::ptrdiff_t>(idx));
}

void StageLogger::resetForTests() {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->loggers_.clear();
    impl_->stack_.clear();
    impl_->runtime_limiter_.reset();
    impl_->runtime_key_levels_.clear();
    impl_->log_dir_ = "./logs";
    impl_->config_ = RateLimitConfig();
    impl_->runtime_limiter_.setConfig(impl_->config_);
    impl_->console_level_ = LogLevel::Debug;
    impl_->file_level_ = LogLevel::Trace;
    impl_->initConsoleSinkLocked();
}

} // namespace parafashion_log
