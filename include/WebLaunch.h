#pragma once

#include "RBXBaseHttp.h"
#include "json/json.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

struct WebLaunchParams
{
    std::string ticket;
    std::string security_cookie;
    std::string config_response;
    std::uint64_t place_id = 0;
    std::uint64_t user_id_to_follow = 0;
    std::string game_id;
    std::string browser_tracker_id;
    std::string join_attempt_id;
    std::string join_origin;
    std::string roblox_locale;
    std::string game_locale;
    std::string launch_time;

    // Error strings never contain argument values (in particular, gameinfo).
    static bool Parse(const std::string& uri, WebLaunchParams& out, std::string& error);
    static bool ParseArguments(const std::vector<std::string>& arguments,
        const std::string& executable_directory, WebLaunchParams& out, std::string& error);
    std::string JoinPath() const;
    Json::Value JoinBody() const;
};

// The transport is injectable so the complete launch sequence can be tested
// without contacting Roblox, redeeming real tickets, or opening a UDP socket.
class WebLaunchFlow
{
public:
    using Response = RBXBaseHttp::HttpResponse;
    using Callback = RBXBaseHttp::HttpCallback;
    using Transport = std::function<int(bool, const std::string&, const std::string&,
        const std::vector<std::string>&, Callback)>;
    using Ready = std::function<void(const std::string&)>;
    using Clock = std::chrono::steady_clock;

    WebLaunchFlow(Transport transport, FLog& log, Ready ready);
    void Start(WebLaunchParams params);
    void Update(Clock::time_point now = Clock::now());
    bool Failed() const { return failed_; }
    const std::string& GetJoinGameResponseJson() const { return m_joinGameResponseJson; }

private:
    void Post(const std::string& stage, const std::string& url,
        const std::string& body, bool negotiate, Callback callback,
        const std::string& csrf = "", bool retried = false);
    void Join();
    void OnJoin(const Response& response);
    void FetchJoinScript(const std::string& url);
    bool Check(const char* stage, const Response& response);
    void Fail(const std::string& reason);
    void Deliver(const std::string& script);

    Transport transport_;
    FLog& log_;
    FLog::Channel channel_;
    Ready ready_;
    WebLaunchParams params_;
    bool started_ = false;
    bool failed_ = false;
    bool complete_ = false;
    bool cookie_launch_ = false;
    bool config_launch_ = false;
    bool waiting_ = false;
    unsigned join_requests_ = 0;
    Clock::time_point retry_at_;
    std::string m_joinGameResponseJson;
};
