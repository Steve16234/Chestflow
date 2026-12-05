#pragma once

// Mirrors every mod log line to a plain text file so logs can be read straight
// from the mod's storage directory without adb logcat. The SDK's pl::log::Logger
// only writes to logcat, which is inaccessible once the launcher is running in
// the field.
//
// All instances share one mutex and open the file in append mode per line, so
// several loggers (mod + probe) can safely write to the same file.

#include <android/log.h>
#include <fmt/format.h>
#include <fmt/std.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace chest_sorter {

class FileLogger {
public:
    enum class Level { Debug, Info, Warn, Error };

    FileLogger() = default;

    // Sets the logcat tag and the file to write to. Before init(), lines only
    // go to logcat. Safe to call more than once (re-points the file).
    void init(std::string tag, std::filesystem::path file) {
        std::lock_guard<std::mutex> lock(mutex());
        mTag = std::move(tag);
        mFile = std::move(file);
        mEnabled = true;
    }

    [[nodiscard]] const std::filesystem::path &file() const { return mFile; }

    template <typename... Args>
    void debug(std::string_view fmtStr, Args &&...args) const {
        log(Level::Debug, fmtStr, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void info(std::string_view fmtStr, Args &&...args) const {
        log(Level::Info, fmtStr, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void warn(std::string_view fmtStr, Args &&...args) const {
        log(Level::Warn, fmtStr, std::forward<Args>(args)...);
    }
    template <typename... Args>
    void error(std::string_view fmtStr, Args &&...args) const {
        log(Level::Error, fmtStr, std::forward<Args>(args)...);
    }

private:
    static std::mutex &mutex() {
        static std::mutex instance;
        return instance;
    }

    template <typename... Args>
    void log(Level level, std::string_view fmtStr, Args &&...args) const {
        std::string message;
        try {
            message = fmt::vformat(fmt::string_view(fmtStr.data(), fmtStr.size()),
                                   fmt::make_format_args(args...));
        } catch (const std::exception &ex) {
            message = std::string("Failed to format log message: ") + ex.what();
            level = Level::Error;
        }

        const int androidLevel = level == Level::Debug   ? ANDROID_LOG_DEBUG
                                 : level == Level::Info  ? ANDROID_LOG_INFO
                                 : level == Level::Warn  ? ANDROID_LOG_WARN
                                                         : ANDROID_LOG_ERROR;
        const char *tag = mTag.empty() ? "Chestflow" : mTag.c_str();
        __android_log_print(androidLevel, tag, "%s", message.c_str());

        if (!mEnabled || mFile.empty()) {
            return;
        }

        std::lock_guard<std::mutex> lock(mutex());
        std::error_code ec;
        if (mFile.has_parent_path()) {
            std::filesystem::create_directories(mFile.parent_path(), ec);
        }
        std::ofstream stream(mFile, std::ios::binary | std::ios::app);
        if (stream) {
            stream << timestamp() << " [" << levelName(level) << "] " << tag
                   << ": " << message << '\n';
        }
    }

    static std::string timestamp() {
        using namespace std::chrono;
        const auto now = system_clock::now();
        const auto seconds = system_clock::to_time_t(now);
        const auto millis = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
        std::tm local{};
        localtime_r(&seconds, &local);
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                      local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                      local.tm_hour, local.tm_min, local.tm_sec,
                      static_cast<int>(millis));
        return buffer;
    }

    static const char *levelName(Level level) {
        switch (level) {
        case Level::Debug: return "DEBUG";
        case Level::Info: return "INFO";
        case Level::Warn: return "WARN";
        case Level::Error: return "ERROR";
        }
        return "INFO";
    }

    std::string mTag;
    std::filesystem::path mFile;
    bool mEnabled = false;
};

} // namespace chest_sorter
