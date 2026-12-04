#ifndef RBLOX_FLOG_H
#define RBLOX_FLOG_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <fstream>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Minimal reconstruction of Roblox FLog's channel/severity path.
// FFlag, telemetry, fmt, reflection and engine objects are intentionally
// omitted; this class is usable by the network-only client on its own.
class FLog
{
public:
    typedef std::uint32_t Channel;

    enum LogSeverity
    {
        Trace = 0,
        Debug = 1,
        Info = 2,
        Warning = 3,
        Error = 4,
        Fatal = 5
    };

    typedef std::function<void(Channel, LogSeverity, const std::string&)> LogCallback;

    struct Record
    {
        std::uint64_t timestamp;
        Channel channel;
        LogSeverity severity;
        std::string text;
    };

    FLog();
    ~FLog();

    Channel RegisterLogGroup(const std::string& name,
                             LogSeverity level = Info);
    void SetChannelLevel(Channel channel, LogSeverity level);
    void SetChannelEnabled(Channel channel, bool enabled);
    bool IsEnabled(Channel channel, LogSeverity severity);

    void SetMinimumSeverity(LogSeverity severity);
    void SetConsoleEnabled(bool enabled);
    bool SetFile(const std::string& filename);
    void SetCallback(const LogCallback& callback);

    void FastLog(Channel channel, LogSeverity severity,
                 const std::string& message);
    void FastLogf(Channel channel, LogSeverity severity,
                  const char* format, ...);

    void Output(const std::string& message);
    void Outputf(const char* format, ...);

    std::vector<Record> Snapshot();
    const char* SeverityName(LogSeverity severity) const;
    std::string ChannelName(Channel channel);

private:
    struct ChannelInfo
    {
        std::string name;
        LogSeverity level;
        bool enabled;
    };

    std::mutex mutex_;
    std::map<Channel, ChannelInfo> channels_;
    std::vector<Record> records_;
    Channel next_channel_;
    LogSeverity minimum_;
    bool console_enabled_;
    std::ofstream file_;
    LogCallback callback_;
    std::chrono::system_clock::time_point start_time_;
};

#define RBX_LOG(logger, channel, severity, message) \
    (logger).FastLog((channel), (severity), (message))

#define RBX_LOGF(logger, channel, severity, format, ...) \
    (logger).FastLogf((channel), (severity), (format), __VA_ARGS__)

#endif
