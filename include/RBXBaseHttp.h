
#pragma once

#include <string>
#include <vector>
#include <deque>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <sstream>
#include <ctime>
#include "curl/curl.h"
#include "FLog.h"

class RBXBaseHttp
{
public:
	struct HttpResponse
	{
		long status_code;
		std::string body;
		// Raw response header blocks, including status lines and repeated headers.
		std::string headers;
		CURLcode curl_code;
		long tls_verify_result;
		std::string error;
		std::string error_detail;
		bool has_gamejoin_auth_cookie = false;

		HttpResponse() : status_code(0), curl_code(CURLE_OK), tls_verify_result(0) {}
	};

	typedef std::function<void(const HttpResponse&)> HttpCallback;

private:
	struct HttpRequest
	{
		std::string url;
		std::string body;
		std::vector<std::string> headers;
		HttpCallback callback;
		bool post;
	};

	struct HttpResult
	{
		HttpResponse response;
		HttpCallback callback;
	};

	CURL* curl;
	std::string ssl_path;
	FLog* logger;
	FLog::Channel http_log;

	std::deque<HttpRequest> request_queue;
	std::deque<HttpResult> result_queue;

	std::mutex request_mutex;
	std::mutex result_mutex;
	std::condition_variable request_condition;

	std::thread worker;
	bool stopping;
	bool initialized;

	static const char* ErrorName(CURLcode code)
	{
		switch (code)
		{
		case CURLE_PEER_FAILED_VERIFICATION:
		case CURLE_SSL_ISSUER_ERROR:
		case CURLE_SSL_PINNEDPUBKEYNOTMATCH:
		case CURLE_SSL_INVALIDCERTSTATUS:
			return "TlsVerificationFail";
		case CURLE_SSL_CACERT_BADFILE:
		case CURLE_SSL_CRL_BADFILE:
			return "TlsCaCertificateFail";
		case CURLE_SSL_CONNECT_ERROR:
		case CURLE_SSL_CERTPROBLEM:
		case CURLE_SSL_CIPHER:
		case CURLE_SSL_CLIENTCERT:
			return "TlsHandshakeFail";
		default:
			return "RequestFail";
		}
	}

	static size_t WriteCallback(char* data, size_t size, size_t count, void* userdata)
	{
		std::string* response = (std::string*)userdata;

		size_t length = size * count;
		if (length > 16 * 1024 * 1024 || response->size() > 16 * 1024 * 1024 - length)
			return 0;
		response->append(data, length);

		return length;
	}

	bool HasGameJoinAuthCookie()
	{
		curl_slist* cookies = nullptr;
		curl_easy_getinfo(curl, CURLINFO_COOKIELIST, &cookies);
		bool found = false;
		for (auto entry = cookies; entry; entry = entry->next)
		{
			std::string line(entry->data);
			if (line.compare(0, 10, "#HttpOnly_") == 0) line.erase(0, 10);
			std::istringstream stream(line);
			std::vector<std::string> parts;
			std::string part;
			while (std::getline(stream, part, '\t')) parts.push_back(part);
			if (parts.size() != 7 || parts[5] != ".ROBLOSECURITY" || parts[6].empty()) continue;
			const bool domain = ((parts[0] == ".roblox.com" || parts[0] == "roblox.com") && parts[1] == "TRUE") ||
				parts[0] == "gamejoin.roblox.com" || parts[0] == ".gamejoin.roblox.com";
			std::istringstream expiry(parts[4]);
			long long expires = -1;
			expiry >> expires;
			if (domain && parts[2] == "/" && (expires == 0 || expires > static_cast<long long>(std::time(nullptr))))
				found = true;
		}
		curl_slist_free_all(cookies);
		return found;
	}

	void Worker()
	{
		while (true)
		{
			HttpRequest request;

			{
				std::unique_lock<std::mutex> lock(request_mutex);

				request_condition.wait(lock, [this]() {
					return stopping || !request_queue.empty();
					});

				if (stopping && request_queue.empty())
				{
					break;
				}

				request = request_queue.front();
				request_queue.pop_front();
			}

			HttpResult result;
			result.callback = request.callback;
			char error_buffer[CURL_ERROR_SIZE] = {};

			curl_easy_reset(curl);
			// reset preserves the in-memory cookie engine, including the initial
			// cookie-file login or cookies received from ticket redemption.
			curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
			curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");

			curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
			if (!ssl_path.empty())
				curl_easy_setopt(curl, CURLOPT_CAINFO, ssl_path.c_str());
			curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buffer);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result.response.body);
			curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, WriteCallback);
			curl_easy_setopt(curl, CURLOPT_HEADERDATA, &result.response.headers);
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

			struct curl_slist* header_list = NULL;

			for (size_t i = 0; i < request.headers.size(); i++)
			{
				header_list = curl_slist_append(header_list, request.headers[i].c_str());
			}

			if (header_list)
			{
				curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
			}

			if (request.post)
			{
				curl_easy_setopt(curl, CURLOPT_POST, 1L);
				curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.c_str());
				curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)request.body.size());
			}
			else
			{
				curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
			}

			result.response.curl_code = curl_easy_perform(curl);
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.response.status_code);
			curl_easy_getinfo(curl, CURLINFO_SSL_VERIFYRESULT, &result.response.tls_verify_result);
			result.response.has_gamejoin_auth_cookie = HasGameJoinAuthCookie();
			if (result.response.curl_code != CURLE_OK)
			{
				result.response.error = ErrorName(result.response.curl_code);
				result.response.error_detail = error_buffer[0] ? error_buffer :
					curl_easy_strerror(result.response.curl_code);
			}

			if (header_list)
			{
				curl_slist_free_all(header_list);
			}

			{
				std::lock_guard<std::mutex> lock(result_mutex);
				result_queue.push_back(result);
			}
		}
	}

public:
	bool IsInitialized() const { return initialized; }
	RBXBaseHttp()
	{
		curl = NULL;
		stopping = false;
		initialized = false;
		logger = NULL;
		http_log = 0;
	}

	~RBXBaseHttp()
	{
		Shutdown();
	}

	void Initialize(std::string ca_path, FLog& log, const std::string& security_cookie = "")
	{
		if (initialized)
		{
			return;
		}

		logger = &log;
		http_log = logger->RegisterLogGroup("Http", FLog::Info);
		const CURLcode init_code = curl_global_init(CURL_GLOBAL_ALL);
		if (init_code != CURLE_OK)
		{
			logger->FastLogf(http_log, FLog::Error, "HttpError: InitFail; %s",
				curl_easy_strerror(init_code));
			return;
		}

		curl = curl_easy_init();

		if (!curl)
		{
			logger->FastLog(http_log, FLog::Error, "HttpError: InitFail; curl_easy_init failed");
			curl_global_cleanup();
			return;
		}

		if (!security_cookie.empty())
		{
			// Seed before starting the worker. Curl applies domain/path/secure
			// rules to later requests and retains Set-Cookie updates across resets.
			const std::string entry = ".roblox.com\tTRUE\t/\tTRUE\t0\t.ROBLOSECURITY\t" + security_cookie;
			if (curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "") != CURLE_OK ||
				curl_easy_setopt(curl, CURLOPT_COOKIELIST, entry.c_str()) != CURLE_OK || !HasGameJoinAuthCookie())
			{
				logger->FastLog(http_log, FLog::Error, "HttpError: InitFail; could not load login cookie into HTTP session");
				curl_easy_cleanup(curl);
				curl = nullptr;
				curl_global_cleanup();
				return;
			}
		}
		ssl_path = std::move(ca_path);
		stopping = false;
		initialized = true;

		worker = std::thread(&RBXBaseHttp::Worker, this);
	}

	void Shutdown()
	{
		if (!initialized)
		{
			return;
		}

		{
			std::lock_guard<std::mutex> lock(request_mutex);
			stopping = true;
		}

		request_condition.notify_one();

		if (worker.joinable())
		{
			worker.join();
		}

		curl_easy_cleanup(curl);
		curl = NULL;

		curl_global_cleanup();

		initialized = false;
	}

	int PostAsync(
		std::string host,
		std::string url,
		std::string body,
		std::vector<std::string> headers,
		HttpCallback callback)
	{
		if (!initialized || stopping)
		{
			return -1;
		}

		HttpRequest request;

		request.url = host + url;
		request.body = body;
		request.headers = headers;
		request.callback = callback;
		request.post = true;

		{
			std::lock_guard<std::mutex> lock(request_mutex);
			request_queue.push_back(request);
		}

		request_condition.notify_one();

		return 0;
	}

	int GetAsync(
		std::string host,
		std::string url,
		std::vector<std::string> headers,
		HttpCallback callback)
	{
		if (!initialized || stopping)
		{
			return -1;
		}

		HttpRequest request;

		request.url = host + url;
		request.headers = headers;
		request.callback = callback;
		request.post = false;

		{
			std::lock_guard<std::mutex> lock(request_mutex);
			request_queue.push_back(request);
		}

		request_condition.notify_one();

		return 0;
	}

	void Update()
	{
		// Called each frame; deliver callbacks on the main thread.
		while (true)
		{
			HttpResult result;

			{
				std::lock_guard<std::mutex> lock(result_mutex);

				if (result_queue.empty())
				{
					break;
				}

				result = result_queue.front();
				result_queue.pop_front();
			}

			if (result.response.curl_code != CURLE_OK)
				logger->FastLogf(http_log, FLog::Error,
					"HttpError: %s; HTTP status code: %ld; curl=%d; TLS verify=%ld; %s",
					result.response.error.c_str(), result.response.status_code,
					(int)result.response.curl_code, result.response.tls_verify_result,
					curl_easy_strerror(result.response.curl_code));

			if (result.callback)
			{
				result.callback(result.response);
			}
		}
	}
};
