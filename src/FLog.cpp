#include "FLog.h"

#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
    const std::size_t kRecordLimit = 2048;

    std::uint64_t NowMilliseconds()
    {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }

    std::string Format(const char* format, va_list args)
    {
        va_list copy;
        va_copy(copy, args);
        const int size = std::vsnprintf(nullptr, 0, format, copy);
        va_end(copy);
        if (size <= 0)
            return std::string();

        std::vector<char> buffer(static_cast<std::size_t>(size) + 1);
        std::vsnprintf(&buffer[0], buffer.size(), format, args);
        return std::string(&buffer[0], static_cast<std::size_t>(size));
    }

    std::string Timestamp(std::uint64_t milliseconds)
    {
        const std::time_t seconds = static_cast<std::time_t>(milliseconds / 1000);
        std::tm time_value;
        localtime_s(&time_value, &seconds);

        std::ostringstream stream;
        stream << std::setfill('0') << std::setw(2) << time_value.tm_hour << ':'
               << std::setw(2) << time_value.tm_min << ':'
               << std::setw(2) << time_value.tm_sec << '.'
               << std::setw(3) << (milliseconds % 1000);
        return stream.str();
    }

    std::string IsoTimestamp(std::chrono::system_clock::time_point time)
    {
        const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
        const std::chrono::system_clock::time_point base =
            std::chrono::system_clock::from_time_t(seconds);
        const long milliseconds = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(time - base).count());
        std::tm time_value;
        gmtime_s(&time_value, &seconds);

        std::ostringstream stream;
        stream << std::setfill('0') << std::setw(4) << time_value.tm_year + 1900 << '-'
               << std::setw(2) << time_value.tm_mon + 1 << '-'
               << std::setw(2) << time_value.tm_mday << 'T'
               << std::setw(2) << time_value.tm_hour << ':'
               << std::setw(2) << time_value.tm_min << ':'
               << std::setw(2) << time_value.tm_sec << '.'
               << std::setw(3) << milliseconds << 'Z';
        return stream.str();
    }

    std::string ThreadId()
    {
#ifdef _WIN32
        std::ostringstream stream;
        stream << std::setfill('0') << std::setw(4) << std::hex
               << static_cast<unsigned long>(GetCurrentThreadId());
        return stream.str();
#else
        std::ostringstream stream;
        stream << std::setfill('0') << std::setw(4) << std::hex
               << std::hash<std::thread::id>()(std::this_thread::get_id());
        return stream.str().substr(0, 4);
#endif
    }
}

FLog::FLog()
    : next_channel_(1), minimum_(Trace), console_enabled_(true),
      start_time_(std::chrono::system_clock::now())
{
}

FLog::~FLog()
{
    file_.close();
}

FLog::Channel FLog::RegisterLogGroup(const std::string& name,
                                     LogSeverity level)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const Channel channel = next_channel_++;
    ChannelInfo info;
    info.name = name;
    info.level = level;
    info.enabled = true;
    channels_[channel] = info;
    return channel;
}

void FLog::SetChannelLevel(Channel channel, LogSeverity level)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<Channel, ChannelInfo>::iterator it = channels_.find(channel);
    if (it != channels_.end())
        it->second.level = level;
}

void FLog::SetChannelEnabled(Channel channel, bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<Channel, ChannelInfo>::iterator it = channels_.find(channel);
    if (it != channels_.end())
        it->second.enabled = enabled;
}

bool FLog::IsEnabled(Channel channel, LogSeverity severity)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<Channel, ChannelInfo>::const_iterator it = channels_.find(channel);
    if (it == channels_.end())
        return severity >= minimum_;
    return it->second.enabled && severity >= minimum_ && severity >= it->second.level;
}

void FLog::SetMinimumSeverity(LogSeverity severity)
{
    std::lock_guard<std::mutex> lock(mutex_);
    minimum_ = severity;
}

void FLog::SetConsoleEnabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex_);
    console_enabled_ = enabled;
}

bool FLog::SetFile(const std::string& filename)
{
    std::lock_guard<std::mutex> lock(mutex_);
    file_.close();
    if (filename.empty())
        return true;
    file_.open(filename.c_str(), std::ios::out | std::ios::app);
    return file_.good();
}

void FLog::SetCallback(const LogCallback& callback)
{
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = callback;
}

void FLog::FastLog(Channel channel, LogSeverity severity,
                   const std::string& message)
{
    LogCallback callback;
    std::string channel_name;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::map<Channel, ChannelInfo>::const_iterator it = channels_.find(channel);
        if (it != channels_.end())
        {
            if (!it->second.enabled || severity < minimum_ || severity < it->second.level)
                return;
            channel_name = it->second.name;
        }
        else if (severity < minimum_)
        {
            return;
        }
        else
        {
            channel_name = "Default";
        }

        const std::uint64_t timestamp = NowMilliseconds();
        Record record;
        record.timestamp = timestamp;
        record.channel = channel;
        record.severity = severity;
        record.text = message;
        records_.push_back(record);
        if (records_.size() > kRecordLimit)
            records_.erase(records_.begin());

        const std::chrono::system_clock::time_point now =
            std::chrono::system_clock::now();
        const double elapsed = std::chrono::duration_cast<std::chrono::duration<double> >(
            now - start_time_).count();
        std::ostringstream stream;
        stream << IsoTimestamp(now) << ',' << std::fixed << std::setprecision(6)
               << elapsed << ',' << ThreadId() << ",6," << SeverityName(severity)
               << " [FLog::" << channel_name << "] " << message;
        const std::string line = stream.str();

        if (console_enabled_)
            std::fprintf(stderr, "%s\n", line.c_str());
        if (file_.is_open())
            file_ << line << std::endl;
        callback = callback_;
    }

    if (callback)
        callback(channel, severity, message);
}

void FLog::Output(const std::string& message)
{
    const std::string line = "[FLog::Output] " + message;
    std::lock_guard<std::mutex> lock(mutex_);
    if (console_enabled_)
        std::fprintf(stderr, "%s\n", line.c_str());
    if (file_.is_open())
        file_ << line << std::endl;
}

void FLog::Outputf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const std::string message = Format(format, args);
    va_end(args);
    Output(message);
}

void FLog::FastLogf(Channel channel, LogSeverity severity,
                    const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const std::string message = Format(format, args);
    va_end(args);
    FastLog(channel, severity, message);
}

std::vector<FLog::Record> FLog::Snapshot()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return records_;
}

const char* FLog::SeverityName(LogSeverity severity) const
{
    switch (severity)
    {
    case Trace: return "Trace";
    case Debug: return "Debug";
    case Info: return "Info";
    case Warning: return "Warning";
    case Error: return "Error";
    case Fatal: return "Fatal";
    default: return "Unknown";
    }
}

std::string FLog::ChannelName(Channel channel)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<Channel, ChannelInfo>::const_iterator it = channels_.find(channel);
    return it == channels_.end() ? "Default" : it->second.name;
}
