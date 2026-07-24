#pragma once
#include <iostream>
#include <sstream>
#include <chrono>
#include <iomanip>
#include <mutex>
#include <thread>

enum class LogLevel { DEBUG, INFO, WARN, ERROR };

class Logger {
public:
    static Logger& instance() {
        static Logger logger;
        return logger;
    }

    void set_level(LogLevel level) { min_level_ = level; }

    template<typename... Args>
    void log(LogLevel level, const char* fmt, Args... args) {
        if (level < min_level_) return;
        std::lock_guard<std::mutex> lock(mutex_);
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()) % 1000;
        
        std::ostringstream oss;
        oss << std::put_time(std::localtime(&time), "%Y-%m-%d %H:%M:%S")
            << '.' << std::setfill('0') << std::setw(3) << ms.count()
            << " [" << level_str(level) << "] ["
            << std::this_thread::get_id() << "] ";
        format(oss, fmt, args...);
        std::cout << oss.str() << std::endl;
    }

private:
    Logger() : min_level_(LogLevel::INFO) {}

    const char* level_str(LogLevel level) {
        switch (level) {
            case LogLevel::DEBUG: return "DEBUG";
            case LogLevel::INFO:  return "INFO ";
            case LogLevel::WARN:  return "WARN ";
            case LogLevel::ERROR: return "ERROR";
        }
        return "????";
    }

    template<typename T>
    void format_arg(std::ostringstream& oss, const T& arg) {
        oss << arg;
    }

    template<typename T, typename... Rest>
    void format(std::ostringstream& oss, const char* fmt, T first, Rest... rest) {
        while (*fmt) {
            if (*fmt == '{' && *(fmt + 1) == '}') {
                format_arg(oss, first);
                format(oss, fmt + 2, rest...);
                return;
            }
            oss << *fmt++;
        }
    }

    void format(std::ostringstream& oss, const char* fmt) {
        oss << fmt;
    }

    LogLevel min_level_;
    std::mutex mutex_;
};

#define LOG_DEBUG(fmt, ...) Logger::instance().log(LogLevel::DEBUG, fmt, ##__VA_ARGS__)
#define LOG_INFO(fmt, ...)  Logger::instance().log(LogLevel::INFO,  fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...)  Logger::instance().log(LogLevel::WARN,  fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) Logger::instance().log(LogLevel::ERROR, fmt, ##__VA_ARGS__)
