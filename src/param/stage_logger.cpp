#include "param/stage_logger.h"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include <cerrno>
#include <cstdio>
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

std::string normalizeLogDir(const std::string &dir) {
    if (dir.empty()) {
        return "./logs";
    }
    std::string trimmed = dir;
    while (trimmed.size() > 1 && trimmed[trimmed.size() - 1] == '/') {
        trimmed.pop_back();
    }
    return trimmed;
}

std::string firstLinePreview(const std::string &message) {
    std::size_t pos = message.find('\n');
    std::string line = (pos == std::string::npos) ? message : message.substr(0, pos);
    if (!line.empty() && line[line.size() - 1] == '\r') {
        line.pop_back();
    }
    return line;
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

struct PendingTerminalLine {
    std::string text;
    bool to_stderr;
};

void emitTerminalLines(const std::vector<PendingTerminalLine> &lines) {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        FILE *stream = lines[i].to_stderr ? stderr : stdout;
        std::fprintf(stream, "%s\n", lines[i].text.c_str());
        std::fflush(stream);
    }
}

std::string formatRateLimitedMessage(Stage stage,
                                     const std::string &preview,
                                     std::size_t suppressed_count,
                                     std::size_t total_count,
                                     const std::string &path) {
    std::ostringstream oss;
    oss << "[" << stageName(stage) << "] " << preview;
    if (suppressed_count == 0) {
        oss << " (log -> " << path << ")";
    } else {
        oss << " (repeated " << suppressed_count
            << " times, total " << total_count
            << "; log -> " << path << ")";
    }
    return oss.str();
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

struct StageLogger::Impl {
    struct StageFrame {
        Stage stage;
        std::chrono::steady_clock::time_point start_time;
        bool wrote_any;
        RateLimiter limiter;
        std::unordered_map<std::string, bool> key_to_stderr;

        StageFrame(Stage s, const RateLimitConfig &cfg)
            : stage(s),
              start_time(std::chrono::steady_clock::now()),
              wrote_any(false),
              limiter(cfg) {}
    };

    mutable std::mutex mutex_;
    std::string log_dir_;
    RateLimitConfig config_;
    std::unordered_map<Stage, std::shared_ptr<spdlog::logger>, StageHash> loggers_;
    std::vector<std::unique_ptr<StageFrame>> stack_;
    RateLimiter runtime_limiter_;
    std::unordered_map<std::string, bool> runtime_key_to_stderr_;

    Impl() : log_dir_("./logs"), runtime_limiter_(config_) {
        const char *env_dir = std::getenv("PARAFASHION_LOG_DIR");
        if (env_dir && env_dir[0] != '\0') {
            log_dir_ = normalizeLogDir(env_dir);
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

        runtime_limiter_.setConfig(config_);
    }

    std::string buildLogFilePathLocked(Stage stage) const {
        if (log_dir_ == "/") {
            return std::string("/") + stageName(stage) + ".log";
        }
        return log_dir_ + "/" + stageName(stage) + ".log";
    }

    Stage currentStageLocked() const {
        if (stack_.empty()) {
            return Stage::Runtime;
        }
        return stack_.back()->stage;
    }

    std::shared_ptr<spdlog::logger> getOrCreateLoggerLocked(Stage stage) {
        std::unordered_map<Stage, std::shared_ptr<spdlog::logger>, StageHash>::iterator it =
            loggers_.find(stage);
        if (it != loggers_.end()) {
            return it->second;
        }

        const std::string path = buildLogFilePathLocked(stage);
        try {
            std::shared_ptr<spdlog::sinks::basic_file_sink_mt> sink =
                std::make_shared<spdlog::sinks::basic_file_sink_mt>(path, false);
            std::shared_ptr<spdlog::logger> logger =
                std::make_shared<spdlog::logger>(stageName(stage), sink);
            logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] %v");
            logger->set_level(spdlog::level::trace);
            logger->flush_on(spdlog::level::trace);
            loggers_.insert(std::make_pair(stage, logger));
            return logger;
        } catch (const std::exception &) {
            loggers_.insert(std::make_pair(stage, std::shared_ptr<spdlog::logger>()));
            return std::shared_ptr<spdlog::logger>();
        }
    }

    void writeLinesLocked(Stage stage, const std::string &message) {
        std::shared_ptr<spdlog::logger> logger = getOrCreateLoggerLocked(stage);
        if (!logger) {
            return;
        }
        const std::vector<std::string> lines = splitLines(message);
        try {
            for (std::size_t i = 0; i < lines.size(); ++i) {
                logger->info("{}", lines[i]);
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
            writeLinesLocked(
                frame.stage,
                std::string("=== Stage start: ") + stageName(frame.stage) + " ===");
        }
    }

    void collectFlushLocked(Stage stage,
                            RateLimiter &limiter,
                            const std::unordered_map<std::string, bool> &key_to_stderr,
                            std::vector<PendingTerminalLine> &out) {
        const std::string path = buildLogFilePathLocked(stage);
        const std::vector<RateLimitSummary> summaries = limiter.flush();
        for (std::size_t i = 0; i < summaries.size(); ++i) {
            const RateLimitSummary &s = summaries[i];
            std::unordered_map<std::string, bool>::const_iterator it =
                key_to_stderr.find(s.key);
            const bool to_stderr = (it != key_to_stderr.end()) ? it->second : false;
            PendingTerminalLine line;
            line.text = formatRateLimitedMessage(
                stage, s.last_message, s.suppressed_count, s.total_count, path);
            line.to_stderr = to_stderr;
            out.push_back(line);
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
    impl_->log_dir_ = normalizeLogDir(dir);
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

void StageLogger::logFileOnly(const std::string &message) {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->ensureStageStartBannerLocked();
    impl_->writeLinesLocked(impl_->currentStageLocked(), message);
}

void StageLogger::logRateLimited(const std::string &key,
                                 const std::string &message,
                                 bool to_stderr) {
    std::vector<PendingTerminalLine> pending;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        const Stage stage = impl_->currentStageLocked();
        impl_->ensureStageStartBannerLocked();
        impl_->writeLinesLocked(stage, message);

        const std::string preview = firstLinePreview(message);
        RateLimiter &limiter =
            impl_->stack_.empty() ? impl_->runtime_limiter_ : impl_->stack_.back()->limiter;
        std::unordered_map<std::string, bool> &stream_map =
            impl_->stack_.empty() ? impl_->runtime_key_to_stderr_
                                  : impl_->stack_.back()->key_to_stderr;
        stream_map[key] = to_stderr;

        const RateLimitDecision decision = limiter.record(key, preview);
        if (decision.should_emit) {
            PendingTerminalLine line;
            line.text = formatRateLimitedMessage(
                stage,
                preview,
                decision.suppressed_count,
                decision.total_count,
                impl_->buildLogFilePathLocked(stage));
            line.to_stderr = to_stderr;
            pending.push_back(line);
        }
    }
    emitTerminalLines(pending);
}

void StageLogger::flushCurrentStage() {
    std::vector<PendingTerminalLine> pending;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        if (impl_->stack_.empty()) {
            impl_->collectFlushLocked(Stage::Runtime,
                                      impl_->runtime_limiter_,
                                      impl_->runtime_key_to_stderr_,
                                      pending);
        } else {
            Impl::StageFrame &frame = *impl_->stack_.back();
            impl_->collectFlushLocked(frame.stage,
                                      frame.limiter,
                                      frame.key_to_stderr,
                                      pending);
        }
    }
    emitTerminalLines(pending);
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
    std::vector<PendingTerminalLine> pending;
    {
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
        impl_->collectFlushLocked(
            frame.stage, frame.limiter, frame.key_to_stderr, pending);
        if (frame.wrote_any) {
            const double elapsed_sec =
                std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - frame.start_time)
                    .count();
            std::ostringstream oss;
            oss << "=== Stage end: " << stageName(frame.stage)
                << " (" << std::fixed << std::setprecision(3)
                << elapsed_sec << " s) ===";
            impl_->writeLinesLocked(frame.stage, oss.str());
        }
        impl_->stack_.erase(impl_->stack_.begin() + static_cast<std::ptrdiff_t>(idx));
    }
    emitTerminalLines(pending);
}

void StageLogger::resetForTests() {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    impl_->loggers_.clear();
    impl_->stack_.clear();
    impl_->runtime_limiter_.reset();
    impl_->runtime_key_to_stderr_.clear();
    impl_->log_dir_ = "./logs";
    impl_->config_ = RateLimitConfig();
    impl_->runtime_limiter_.setConfig(impl_->config_);
}

} // namespace parafashion_log
