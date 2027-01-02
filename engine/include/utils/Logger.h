#pragma once

#include <string>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <memory>
#include <sstream>
#include <chrono>
#include <iomanip>

namespace Phyxel {
namespace Utils {

/**
 * @brief Logging system with configurable levels and per-module control
 * 
 * Features:
 * - Multiple log levels (TRACE, DEBUG, INFO, WARN, ERROR, FATAL)
 * - Per-module logging control (e.g., enable DEBUG for "Physics" but not "Rendering")
 * - Console and file output
 * - Thread-safe operations
 * - Configurable formatting (timestamps, colors, module names)
 * - Runtime configuration via config file
 * 
 * Usage:
 *   Logger::setGlobalLevel(LogLevel::Debug);
 *   Logger::enableModule("Physics", LogLevel::Trace);
 *   
 *   LOG_INFO("Application", "Starting engine...");
 *   LOG_DEBUG("Physics", "Creating rigid body at position: {}", position);
 *   LOG_ERROR("Vulkan", "Failed to create swapchain!");
 */

enum class LogLevel {
    Trace = 0,   // Most detailed - function calls, data flow
    Debug = 1,   // Debug information - useful during development
    Info = 2,    // General information - important events
    Warn = 3,    // Warnings - potential issues
    Error = 4,   // Errors - recoverable problems
    Fatal = 5,   // Fatal errors - unrecoverable problems
    Off = 6      // Disable all logging
};

class Logger {
public:
    // Singleton access
    static Logger& getInstance();
    
    // Configuration
    static void setGlobalLevel(LogLevel level);
    static void setModuleLevel(const std::string& module, LogLevel level);
    static void enableModule(const std::string& module, LogLevel level = LogLevel::Debug);
    static void disableModule(const std::string& module);
    static void enableAllModules(LogLevel level = LogLevel::Info);
    static void disableAllModules();
    
    // Output configuration
    static void enableConsoleOutput(bool enable = true);
    static void enableFileOutput(bool enable = true, const std::string& filename = "phyxel.log");
    /// The log file for this process, winning over every later enableFileOutput / logging config. An editor on a
    /// non-default API port writes phyxel_<port>.log, so engines sharing a folder never read each other's lines
    /// (EndarSpire2 2027-01-02 read another engine's HUD error as its own).
    static void setFileNameOverride(const std::string& filename);
    static void setOutputFile(const std::string& filename);

    // Rotation: the log file is size-capped (default 64 MB) and rotates at open time AND
    // at runtime — <name> → <name>.1 → <name>.2, then the fresh file continues. Before
    // this, phyxel.log opened append-forever and had grown to 11.5M lines across
    // sessions, and a log-write failure (or the file's role in a silent death) would be
    // invisible. 0 = unlimited (legacy behavior).
    static void setMaxLogFileBytes(size_t bytes);
    static size_t getMaxLogFileBytes();
    
    // Formatting options
    static void enableTimestamps(bool enable = true);
    static void enableColors(bool enable = true);
    static void enableModuleNames(bool enable = true);
    static void enableThreadIds(bool enable = true);
    
    // Configuration file
    static bool loadConfig(const std::string& configFile = "logging.ini");
    static void saveConfig(const std::string& configFile = "logging.ini");
    
    // Logging methods
    static void log(LogLevel level, const std::string& module, const std::string& message);
    static void trace(const std::string& module, const std::string& message);
    static void debug(const std::string& module, const std::string& message);
    static void info(const std::string& module, const std::string& message);
    static void warn(const std::string& module, const std::string& message);
    static void error(const std::string& module, const std::string& message);
    static void fatal(const std::string& module, const std::string& message);
    
    // Query methods
    static bool isLevelEnabled(LogLevel level, const std::string& module);
    static LogLevel getGlobalLevel();
    static LogLevel getModuleLevel(const std::string& module);
    
    // Utility
    static std::string levelToString(LogLevel level);
    static std::string levelToColorCode(LogLevel level);
    static void flush(); // Force flush all pending logs
    
private:
    Logger();
    ~Logger();
    
    // Prevent copying
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    
    // Internal implementation
    void logImpl(LogLevel level, const std::string& module, const std::string& message);
    bool shouldLog(LogLevel level, const std::string& module) const;
    std::string formatMessage(LogLevel level, const std::string& module, const std::string& message) const;
    std::string getCurrentTimestamp() const;
    
    // Member variables
    LogLevel globalLevel_;
    std::unordered_map<std::string, LogLevel> moduleLevels_;
    
    bool consoleOutputEnabled_;
    bool fileOutputEnabled_;
    std::ofstream logFile_;
    std::string logFileName_;
    std::string fileNameOverride_;
    size_t maxLogFileBytes_;   // rotation cap; 0 = unlimited (legacy)
    size_t currentLogBytes_;   // bytes in the current file (initialized at open)
    int rotateKeep_;           // rotated generations kept: <name>.1 .. <name>.N

    // Rotate-if-oversized + open + counter init. Callers hold mutex_.
    void openLogFileLocked();
    // Close, shift <name>.N chain, reopen fresh. Callers hold mutex_.
    void rotateLogLocked();
    
    bool timestampsEnabled_;
    bool colorsEnabled_;
    bool moduleNamesEnabled_;
    bool threadIdsEnabled_;
    
    mutable std::mutex mutex_; // For thread safety
};

// Convenience macros — support {} placeholders: LOG_INFO("tag", "val={}", x)
#define LOG_TRACE(module, ...) \
    do { \
        Phyxel::Utils::Logger::trace(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

#define LOG_DEBUG(module, ...) \
    do { \
        Phyxel::Utils::Logger::debug(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

#define LOG_INFO(module, ...) \
    do { \
        Phyxel::Utils::Logger::info(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

#define LOG_WARN(module, ...) \
    do { \
        Phyxel::Utils::Logger::warn(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

#define LOG_ERROR(module, ...) \
    do { \
        Phyxel::Utils::Logger::error(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

#define LOG_FATAL(module, ...) \
    do { \
        Phyxel::Utils::Logger::fatal(module, Phyxel::Utils::logFormat(__VA_ARGS__)); \
    } while(0)

// Format helper: replaces {} placeholders with arguments (like fmt/spdlog)
// Also accepts a single string with no placeholders.
inline std::string logFormat(const char* msg) { return std::string(msg); }
inline std::string logFormat(const std::string& msg) { return msg; }
inline std::string logFormat(std::string&& msg) { return std::move(msg); }

template<typename T, typename... Args>
inline std::string logFormat(const char* fmt, T&& val, Args&&... args) {
    std::string result;
    for (const char* p = fmt; *p; ++p) {
        if (*p == '{' && *(p + 1) == '}') {
            std::ostringstream oss;
            oss << std::forward<T>(val);
            result += oss.str();
            return result + logFormat(p + 2, std::forward<Args>(args)...);
        }
        result += *p;
    }
    return result;
}

// Legacy _FMT macros — use ostringstream << style: LOG_INFO_FMT("tag", "val=" << x)
#define LOG_TRACE_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::trace(module, oss.str()); \
    } while(0)

#define LOG_DEBUG_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::debug(module, oss.str()); \
    } while(0)

#define LOG_INFO_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::info(module, oss.str()); \
    } while(0)

#define LOG_WARN_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::warn(module, oss.str()); \
    } while(0)

#define LOG_ERROR_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::error(module, oss.str()); \
    } while(0)

#define LOG_FATAL_FMT(module, ...) \
    do { \
        std::ostringstream oss; \
        oss << __VA_ARGS__; \
        Phyxel::Utils::Logger::fatal(module, oss.str()); \
    } while(0)

} // namespace Utils
} // namespace Phyxel
