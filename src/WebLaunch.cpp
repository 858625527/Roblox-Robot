#include "WebLaunch.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <sstream>

namespace
{
using Fields = std::map<std::string, std::string>;
const char* kRedeem = "https://auth.roblox.com/v1/authentication-ticket/redeem";
// Retain the existing client's UA until a matching Windows build is verified.
const char* kUserAgent = "User-Agent: Mozilla/5.0 (3939MB; 1920x1080; 280x280; 1097x617; Xiaomi 2206123SC; 12) AppleWebKit/537.36 (KHTML, like Gecko)  ROBLOX Android App 2.746.1266 Tablet Hybrid()  GooglePlayStore RobloxApp/2.746.1266 (GlobalDist; GooglePlayStore)";

std::string Lower(std::string value)
{
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

bool SafeText(const std::string& value)
{
    for (unsigned char c : value) if (c < 32 || c == 127) return false;
    return true;
}

bool Decode(const std::string& input, std::string& output, bool form)
{
    output.clear();
    const std::string hex = "0123456789abcdef";
    for (size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] == '%')
        {
            if (i + 2 >= input.size()) return false;
            const auto a = hex.find(static_cast<char>(std::tolower(static_cast<unsigned char>(input[i + 1]))));
            const auto b = hex.find(static_cast<char>(std::tolower(static_cast<unsigned char>(input[i + 2]))));
            if (a == std::string::npos || b == std::string::npos) return false;
            output.push_back(static_cast<char>(a * 16 + b));
            i += 2;
        }
        else output.push_back(form && input[i] == '+' ? ' ' : input[i]);
    }
    return SafeText(output);
}

bool ParseFields(const std::string& text, char separator, char assignment,
    bool form, Fields& fields)
{
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = text.find(separator, start);
        const std::string item = text.substr(start, end == std::string::npos ? end : end - start);
        const size_t split = item.find(assignment);
        if (split == std::string::npos || split == 0) return false;
        std::string key, value;
        if (!Decode(item.substr(0, split), key, form) ||
            !Decode(item.substr(split + 1), value, form) ||
            !fields.emplace(Lower(key), value).second) return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return true;
}

bool PositiveId(const std::string& text, std::uint64_t& id)
{
    id = 0;
    if (text.empty()) return false;
    const auto maximum = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
    for (unsigned char c : text)
    {
        if (c < '0' || c > '9' || id > (maximum - (c - '0')) / 10) return false;
        id = id * 10 + (c - '0');
    }
    return id != 0;
}

std::string NewAttemptId()
{
    std::random_device random;
    const char* hex = "0123456789abcdef";
    std::string id;
    for (unsigned i = 0; i < 16; ++i)
    {
        unsigned byte = random() & 255;
        if (i == 6) byte = (byte & 15) | 64;
        if (i == 8) byte = (byte & 63) | 128;
        if (i == 4 || i == 6 || i == 8 || i == 10) id += '-';
        id += hex[byte >> 4];
        id += hex[byte & 15];
    }
    return id;
}

std::string Header(const std::string& headers, const std::string& name)
{
    std::istringstream stream(headers);
    std::string line, value;
    while (std::getline(stream, line))
    {
        if (line.compare(0, 5, "HTTP/") == 0) value.clear();
        const size_t colon = line.find(':');
        if (colon == std::string::npos || Lower(line.substr(0, colon)) != name) continue;
        const size_t first = line.find_first_not_of(" \t", colon + 1);
        const size_t last = line.find_last_not_of(" \t\r");
        value = first == std::string::npos || last < first ? "" : line.substr(first, last - first + 1);
    }
    return SafeText(value) ? value : "";
}

std::vector<std::string> Headers()
{
    return {"Content-Type: application/json", "Accept: application/json", kUserAgent};
}

bool TrustedScriptUrl(const std::string& url)
{
    if (!SafeText(url) || url.find('\\') != std::string::npos || url.find(' ') != std::string::npos ||
        url.compare(0, 8, "https://") != 0) return false;
    const auto end = url.find_first_of("/?#", 8);
    const std::string host = Lower(url.substr(8, end == std::string::npos ? end : end - 8));
    const std::string suffix = ".roblox.com";
    return host == "roblox.com" || (host.size() > suffix.size() &&
        host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0 &&
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") == std::string::npos);
}

bool AuthenticationUrl(const std::string& url)
{
    return url == kRedeem || url == std::string(kRedeem) + "/" ||
        url == "https://www.roblox.com/Login/Negotiate.ashx";
}
}

bool WebLaunchParams::Parse(const std::string& uri, WebLaunchParams& out, std::string& error)
{
    out = WebLaunchParams();
    error.clear();
    const std::string prefix = "roblox-player:1+";
    auto reject = [&](const char* message) { error = message; return false; };
    if (uri.size() > 32768 || uri.compare(0, prefix.size(), prefix) != 0)
        return reject("Expected one roblox-player:1+... launch URI");
    Fields outer;
    // Split outer '+' delimiters BEFORE decoding the embedded URL or ticket.
    if (!ParseFields(uri.substr(prefix.size()), '+', ':', false, outer))
        return reject("Malformed or duplicate protocol parameters");
    if (Lower(outer["launchmode"]) != "play") return reject("Only launchmode:play is supported");
    if (outer["gameinfo"].empty()) return reject("Missing gameinfo authentication ticket; launch from a logged-in web Play button");
    const std::string launcher = outer["placelauncherurl"];
    const size_t query = launcher.find('?');
    if (query == std::string::npos || Lower(launcher.substr(0, query)) !=
        "https://www.roblox.com/game/placelauncher.ashx" || launcher.find('#') != std::string::npos)
        return reject("Expected an HTTPS Roblox PlaceLauncher URL");
    Fields inner;
    if (!ParseFields(launcher.substr(query + 1), '&', '=', true, inner))
        return reject("Malformed or duplicate PlaceLauncher query parameters");
    const std::string request = Lower(inner["request"]);
    if (request != "requestgame" && request != "requestgamejob" && request != "requestfollowuser")
        return reject("Unsupported request type; supported: RequestGame, RequestGameJob, RequestFollowUser");
    if (!inner["isplaytogethergame"].empty() && Lower(inner["isplaytogethergame"]) != "false")
        return reject("PlayTogether joins are not implemented");
    WebLaunchParams parsed;
    if (request == "requestfollowuser")
    {
        if (!PositiveId(inner["userid"], parsed.user_id_to_follow))
            return reject("RequestFollowUser requires a valid positive userId");
        // joinGamePostSpecificUser includes placeId only when supplied.
        if (!inner["placeid"].empty() && !PositiveId(inner["placeid"], parsed.place_id))
            return reject("Invalid optional placeId for RequestFollowUser");
    }
    else if (!PositiveId(inner["placeid"], parsed.place_id)) return reject("Invalid or missing placeId");
    if (request == "requestgamejob")
    {
        parsed.game_id = inner["gameid"];
        if (parsed.game_id.empty()) return reject("RequestGameJob requires gameId");
    }
    parsed.ticket = outer["gameinfo"];
    parsed.browser_tracker_id = inner["browsertrackerid"].empty() ? outer["browsertrackerid"] : inner["browsertrackerid"];
    if (!inner["browsertrackerid"].empty() && !outer["browsertrackerid"].empty() &&
        inner["browsertrackerid"] != outer["browsertrackerid"])
        return reject("Conflicting browserTrackerId parameters");
    parsed.join_attempt_id = inner["joinattemptid"].empty() ? NewAttemptId() : inner["joinattemptid"];
    parsed.join_origin = inner["joinattemptorigin"];
    parsed.roblox_locale = outer["robloxlocale"];
    parsed.game_locale = outer["gamelocale"];
    parsed.launch_time = outer["launchtime"];
    out = std::move(parsed);
    return true;
}

bool WebLaunchParams::ParseArguments(const std::vector<std::string>& arguments,
    const std::string& executable_directory, WebLaunchParams& out, std::string& error)
{
    out = WebLaunchParams();
    error.clear();
    if (arguments.size() == 1 && arguments[0].compare(0, 14, "roblox-player:") == 0)
        return Parse(arguments[0], out, error);
    auto reject = [&](const char* message) { error = message; return false; };
    if (arguments.empty())
    {
        return reject("Expected a roblox-player URI, --ROBLOSECURITY <cookie-file> --game_id <placeId> [--instance_id <jobId>], or --config <response-file>");
    }
    Fields options;
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        const size_t separator = arguments[i].find('=');
        const std::string name = arguments[i].substr(0, separator);
        if (name != "--ROBLOSECURITY" && name != "--game_id" && name != "--instance_id" && name != "--config")
        {
            return reject("Unknown launch option; expected --ROBLOSECURITY, --game_id, --instance_id or --config");
        }
        std::string value;
        if (separator != std::string::npos) value = arguments[i].substr(separator + 1);
        else if (i + 1 < arguments.size()) value = arguments[++i];
        if (value.empty()) return reject("Launch option requires a value");
        if (!options.emplace(name, value).second) return reject("Duplicate launch option");
    }
    if (options.count("--config"))
    {
        if (options.size() != 1) return reject("--config cannot be combined with cookie or game options");
        const std::string& path = options.at("--config");
        std::ifstream file(path, std::ios::binary);
        const bool absolute = path[0] == '/' || path[0] == '\\' || (path.size() > 1 && path[1] == ':');
        if (!file.is_open() && !absolute && !executable_directory.empty())
        {
            file.clear();
            file.open(executable_directory + "\\" + path, std::ios::binary);
        }
        if (!file.is_open())
            return reject("Cannot open config file; relative paths are checked in the working directory, then beside the executable");
        const size_t limit = 16 * 1024 * 1024;
        std::vector<char> buffer(limit + 1);
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (file.bad()) return reject("Could not read config file");
        if (static_cast<size_t>(file.gcount()) > limit) return reject("Config file exceeds 16 MiB");
        std::string response(buffer.data(), static_cast<size_t>(file.gcount()));
        if (response.compare(0, 3, "\xEF\xBB\xBF") == 0) response.erase(0, 3);
        if (response.find_first_not_of(" \t\r\n") == std::string::npos)
            return reject("Config file is empty; expected a join-game JSON response body");
        out.config_response = std::move(response);
        return true;
    }
    const std::string cookie_path = options["--ROBLOSECURITY"];
    const std::string place = options["--game_id"];
    WebLaunchParams parsed;
    if (cookie_path.empty()) return reject("--ROBLOSECURITY requires a cookie file path");
    if (!PositiveId(place, parsed.place_id)) return reject("--game_id requires a positive numeric placeId");

    if (options.count("--instance_id") != 0)
    {
        parsed.game_id = options.at("--instance_id");
        if (parsed.game_id.size() != 36)
        {
            return reject("--instance_id requires a server JobId in UUID format");
        }
        for (size_t i = 0; i < parsed.game_id.size(); ++i)
        {
            const unsigned char c = static_cast<unsigned char>(parsed.game_id[i]);
            const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
            if ((separator && c != '-') || (!separator && !std::isxdigit(c)))
            {
                return reject("--instance_id requires a server JobId in UUID format");
            }
        }
        parsed.join_origin = "publicServerListJoin";
    }

    std::ifstream file(cookie_path, std::ios::binary);
    const bool absolute = cookie_path[0] == '/' || cookie_path[0] == '\\' ||
        (cookie_path.size() > 1 && cookie_path[1] == ':');
    if (!file.is_open() && !absolute && !executable_directory.empty())
    {
        file.clear();
        file.open(executable_directory + "\\" + cookie_path, std::ios::binary);
    }
    if (!file.is_open())
        return reject("Cannot open cookie file; relative paths are checked in the working directory, then beside the executable");
    char buffer[65537];
    file.read(buffer, sizeof(buffer));
    if (file.bad()) return reject("Could not read cookie file");
    if (file.gcount() > 65536) return reject("Cookie file exceeds 64 KiB");
    std::string cookie(buffer, static_cast<size_t>(file.gcount()));
    if (cookie.compare(0, 3, "\xEF\xBB\xBF") == 0) cookie.erase(0, 3);
    const auto first = cookie.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return reject("Cookie file is empty");
    cookie = cookie.substr(first, cookie.find_last_not_of(" \t\r\n") - first + 1);
    if (cookie.find_first_of("\r\n") != std::string::npos)
        return reject("Cookie file must contain a single Cookie line or raw .ROBLOSECURITY value");
    const bool cookie_header = Lower(cookie.substr(0, 7)) == "cookie:";
    if (cookie_header) cookie.erase(0, 7);
    std::string security_value;
    bool found_security = false;
    std::istringstream cookie_parts(cookie);
    std::string part;
    while (std::getline(cookie_parts, part, ';'))
    {
        const auto assignment = part.find('=');
        if (assignment == std::string::npos) continue;
        std::string name = part.substr(0, assignment);
        const auto name_start = name.find_first_not_of(" \t");
        if (name_start == std::string::npos) continue;
        name = name.substr(name_start, name.find_last_not_of(" \t") - name_start + 1);
        if (name != ".ROBLOSECURITY") continue;
        if (found_security) return reject("Cookie file contains duplicate .ROBLOSECURITY values");
        found_security = true;
        security_value = part.substr(assignment + 1);
    }
    if (found_security) cookie = std::move(security_value);
    else if (cookie_header || cookie.find(';') != std::string::npos)
        return reject("Cookie header does not contain .ROBLOSECURITY");
    if (cookie.empty()) return reject("Cookie file contains an empty .ROBLOSECURITY value");
    for (unsigned char c : cookie)
        if (c < 33 || c > 126 || c == ';' || c == ',' || c == '"' || c == '\\')
            return reject(".ROBLOSECURITY contains invalid characters; expected a raw value or a single Cookie header line");
    parsed.security_cookie = std::move(cookie);
    parsed.join_attempt_id = NewAttemptId();
    out = std::move(parsed);
    return true;
}

std::string WebLaunchParams::JoinPath() const
{
    if (user_id_to_follow != 0) return "/v1/play-with-user";
    return game_id.empty() ? "/v1/join-game" : "/v1/join-game-instance";
}

Json::Value WebLaunchParams::JoinBody() const
{
    // GameJoinUtil::joinGamePostStandard / joinGamePostGameInstance /
    // joinGamePostSpecificUser (0.735).
    Json::Value body(Json::objectValue);
    if (place_id != 0) body["placeId"] = Json::UInt64(place_id);
    if (user_id_to_follow != 0) body["userIdToFollow"] = Json::UInt64(user_id_to_follow);
    body["gameJoinAttemptId"] = join_attempt_id;
    if (!join_origin.empty()) body["joinOrigin"] = join_origin;
    if (!browser_tracker_id.empty()) body["browserTrackerId"] = browser_tracker_id;
    if (!game_id.empty())
    {
        body["gameId"] = game_id;
        body["isPlayTogetherGame"] = false;
    }
    return body;
}

WebLaunchFlow::WebLaunchFlow(Transport transport, FLog& log, Ready ready)
    : transport_(std::move(transport)), log_(log),
      channel_(log.RegisterLogGroup("WebLaunch", FLog::Info)), ready_(std::move(ready)) {}

void WebLaunchFlow::Fail(const std::string& reason)
{
    failed_ = true;
    waiting_ = false;
    params_.ticket.clear();
    params_.security_cookie.clear();
    params_.config_response.clear();
    m_joinGameResponseJson.clear();
    log_.FastLog(channel_, FLog::Error, reason);
}

bool WebLaunchFlow::Check(const char* stage, const Response& response)
{
    log_.FastLogf(channel_, FLog::Info, "%s: HTTP=%ld; curl=%d; response_bytes=%zu",
        stage, response.status_code, static_cast<int>(response.curl_code), response.body.size());
    if (response.curl_code != CURLE_OK || response.status_code != 200)
    {
        // Do not log bodies, URLs with queries, or raw headers: all may carry credentials.
        Json::Value error;
        Json::Reader reader;
        if (reader.parse(response.body, error, false) && error.isObject())
        {
            if (error["code"].isInt())
                log_.FastLogf(channel_, FLog::Error, "%s: API error code=%d", stage, error["code"].asInt());
            if (error["errors"].isArray() && !error["errors"].empty() && error["errors"][0].isObject() &&
                error["errors"][0]["code"].isInt())
                log_.FastLogf(channel_, FLog::Error, "%s: API error code=%d", stage, error["errors"][0]["code"].asInt());
        }
        Fail(std::string(stage) + (cookie_launch_ ? " failed; check the cookie file and join target" :
            " failed; launch again from the web to obtain a fresh ticket"));
        return false;
    }
    return true;
}

void WebLaunchFlow::Post(const std::string& stage, const std::string& url,
    const std::string& body, bool negotiate, Callback callback, const std::string& csrf, bool retried)
{
    auto headers = Headers();
    if (negotiate) headers.push_back("RBXAuthenticationNegotiation: https://www.roblox.com");
    else
    {
        headers.push_back("Requester: Client");
        headers.push_back("PlayerCount: 1");
        headers.push_back("IsFtsThumbAccepted: true");
    }
    if (!csrf.empty()) headers.push_back("X-CSRF-TOKEN: " + csrf);
    if (transport_(true, url, body, headers,
        [this, stage, url, body, negotiate, callback, retried](const Response& response) {
            if (failed_) return;
            const std::string token = Header(response.headers, "x-csrf-token");
            if (response.curl_code == CURLE_OK && response.status_code == 403 && !retried && !token.empty())
            {
                log_.FastLogf(channel_, FLog::Info, "%s: CSRF challenge; retrying once", stage.c_str());
                Post(stage, url, body, negotiate, callback, token, true);
                return;
            }
            callback(response);
        }) != 0) Fail(stage + ": could not queue HTTP request");
}

void WebLaunchFlow::Start(WebLaunchParams params)
{
    if (started_) { Fail("Launch flow cannot be reused"); return; }
    started_ = true;
    params_ = std::move(params);
    config_launch_ = !params_.config_response.empty();
    if (config_launch_)
    {
        if (!params_.ticket.empty() || !params_.security_cookie.empty() || params_.place_id != 0 ||
            params_.user_id_to_follow != 0 || !params_.game_id.empty())
        { Fail("Config launch cannot be combined with authentication or target overrides"); return; }
        log_.FastLog(channel_, FLog::Info, "launch: source=config-file; parsing saved join-game response; HTTP skipped");
        Response response;
        response.body = std::move(params_.config_response);
        OnJoin(response);
        return;
    }
    cookie_launch_ = !params_.security_cookie.empty();
    if ((!cookie_launch_ && params_.ticket.empty()) || (cookie_launch_ && !params_.ticket.empty()) ||
        (params_.place_id == 0 && params_.user_id_to_follow == 0))
    { Fail("Missing launch credentials or target"); return; }
    log_.FastLogf(channel_, FLog::Info, "launch: placeId=%llu; userIdToFollow=%llu; instance=%s; authentication=%s; join API=%s",
        static_cast<unsigned long long>(params_.place_id), static_cast<unsigned long long>(params_.user_id_to_follow),
        params_.game_id.empty() ? "no" : "yes", cookie_launch_ ? "cookie-file" : "gameinfo", params_.JoinPath().c_str());
    if (cookie_launch_)
    {
        // RBXClient seeded the HTTP session before starting this flow.
        params_.security_cookie.clear();
        Join();
        return;
    }
    Json::Value body(Json::objectValue);
    body["authenticationTicket"] = params_.ticket;
    params_.ticket.clear();
    // WebLoginProtocol + WebLoginController. Windows gameinfo -> ticket mapping
    // is confirmed by the browser capture; this redeem endpoint is inferred from symbols.
    Post("redeem", kRedeem, Json::FastWriter().write(body), true, [this](const Response& response) {
        if (!Check("redeem", response)) return;
        if (!response.has_gamejoin_auth_cookie)
        {
            Fail("redeem returned HTTP 200 but no usable .ROBLOSECURITY cookie for gamejoin; cannot establish the launch session");
            return;
        }
        log_.FastLog(channel_, FLog::Info, "redeem: authenticated Cookie available in memory");
        Join();
    });
}

void WebLaunchFlow::Join()
{
    if (++join_requests_ > 30) { Fail("join: server allocation retry limit reached (30)"); return; }
    Post("join", "https://gamejoin.roblox.com" + params_.JoinPath(),
        Json::FastWriter().write(params_.JoinBody()), false,
        [this](const Response& response) { OnJoin(response); });
}

void WebLaunchFlow::OnJoin(const Response& response)
{
    if (!config_launch_ && !Check("join", response)) return;
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(response.body, root, false) || !root.isObject() || !root["status"].isInt())
    { Fail("join: expected a JSON object with numeric status"); return; }
    const int status = root["status"].asInt();
    log_.FastLogf(channel_, FLog::Info, "join: status=%d; attempt=%u", status, join_requests_);
    if (config_launch_ && status != 2)
    { Fail("config: expected join status 2; saved responses cannot be polled or refreshed"); return; }
    // GameJoinUtil::processPlaceLauncherResponse retries states 0, 1 and 6.
    if (status == 0 || status == 1 || status == 6)
    {
        if (join_requests_ >= 30) { Fail("join: server allocation retry limit reached (30)"); return; }
        unsigned seconds = 2;
        const auto wait = Header(response.headers, "minimum-retry-wait-seconds");
        std::uint64_t parsed;
        if (!wait.empty() && wait != "0")
        {
            if (!PositiveId(wait, parsed) || parsed > 60)
            { Fail("join: unsupported minimum-retry-wait-seconds"); return; }
            seconds = (std::max)(seconds, static_cast<unsigned>(parsed));
        }
        retry_at_ = Clock::now() + std::chrono::seconds(seconds);
        waiting_ = true;
        log_.FastLogf(channel_, FLog::Info, "join: waiting %u seconds before retry", seconds);
        return;
    }
    if (status != 2) { Fail("join: terminal server status (see status above)"); return; }
    m_joinGameResponseJson = response.body;
    if (root["joinScript"].isObject()) { Deliver(Json::FastWriter().write(root["joinScript"])); return; }
    if (root["joinScript"].isString() && !root["joinScript"].asString().empty())
    { Deliver(root["joinScript"].asString()); return; }
    if (config_launch_)
    { Fail("config: response must include inline joinScript; joinScriptUrl alone requires HTTP and is not supported in config mode"); return; }
    if (!root["joinScriptUrl"].isString() || !TrustedScriptUrl(root["joinScriptUrl"].asString()))
    { Fail("join: missing joinScript or supported HTTPS Roblox joinScriptUrl"); return; }
    const auto url = root["joinScriptUrl"].asString();
    // Only the URL branch needs the optional top-level HTTP authentication pair.
    // It must never replace joinScript.ClientTicket, which belongs to RakNet.
    if (root["authenticationTicket"].isString() && !root["authenticationTicket"].asString().empty())
    {
        if (!root["authenticationUrl"].isString() || !AuthenticationUrl(root["authenticationUrl"].asString()))
        { Fail("join: unsupported authenticationUrl for joinScriptUrl"); return; }
        Json::Value auth(Json::objectValue);
        auth["authenticationTicket"] = root["authenticationTicket"];
        Post("join-script-auth", root["authenticationUrl"].asString(), Json::FastWriter().write(auth), true,
            [this, url](const Response& result) { if (Check("join-script-auth", result)) FetchJoinScript(url); });
    }
    else FetchJoinScript(url);
}

void WebLaunchFlow::FetchJoinScript(const std::string& url)
{
    if (transport_(false, url, "", Headers(), [this](const Response& response) {
        if (!failed_ && Check("join-script", response)) Deliver(response.body);
    }) != 0) Fail("join-script: could not queue HTTP request");
}

void WebLaunchFlow::Deliver(const std::string& script)
{
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(script, root, false) || !root.isObject())
    { Fail("join-script: expected JSON configuration; executable/signed Lua is not supported"); return; }
    if (complete_ || failed_) return;
    complete_ = true;
    log_.FastLog(channel_, FLog::Info, "join-script: configuration ready; handing off to RakNet");
    ready_(script);
}

void WebLaunchFlow::Update(Clock::time_point now)
{
    if (waiting_ && !failed_ && !complete_ && now >= retry_at_)
    {
        waiting_ = false;
        Join();
    }
}
