// Program.cpp: 定义应用程序的入口点。
//

#define NOMINMAX
#include <winsock2.h>
#include <Windows.h>

#include "RBXClient.h"
#include "LuaVM.h"

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace
{
bool GetExecutableDirectory(std::string& directory)
{
	std::vector<char> path(32768, '\0');
	const DWORD length = GetModuleFileNameA(0, path.data(),
		static_cast<DWORD>(path.size()));
	if (length == 0 || length >= path.size())
		return false;

	const std::string executable(path.data(), length);
	const std::size_t separator = executable.find_last_of("\\/");
	if (separator == std::string::npos)
		return false;
	directory.assign(executable, 0, separator);
	return true;
}

std::string JoinPath(const std::string& directory, const char* name)
{
	return directory + "\\" + name;
}
}

int main(int argc, char* argv[]) {
	std::string executableDirectory;
	if (!GetExecutableDirectory(executableDirectory))
	{
		std::cerr << "Could not determine executable directory.\n";
		return 1;
	}
	const FLog::Channel log = gLogger.RegisterLogGroup("Client", FLog::Info);
	const std::string logDirectory = JoinPath(executableDirectory, "logs");
	bool logDirectoryReady = CreateDirectoryA(logDirectory.c_str(), nullptr) != 0;
	if (!logDirectoryReady && GetLastError() == ERROR_ALREADY_EXISTS)
	{
		const DWORD attributes = GetFileAttributesA(logDirectory.c_str());
		logDirectoryReady = attributes != INVALID_FILE_ATTRIBUTES &&
			(attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
	}
	if (logDirectoryReady)
	{
		SYSTEMTIME startupTime;
		GetSystemTime(&startupTime);
		char timestamp[32];
		std::snprintf(timestamp, sizeof(timestamp), "%04u%02u%02uT%02u%02u%02uZ",
			static_cast<unsigned int>(startupTime.wYear), static_cast<unsigned int>(startupTime.wMonth),
			static_cast<unsigned int>(startupTime.wDay), static_cast<unsigned int>(startupTime.wHour),
			static_cast<unsigned int>(startupTime.wMinute), static_cast<unsigned int>(startupTime.wSecond));
		unsigned int collisionIndex = 0;
		for (;;)
		{
			std::string filename = timestamp;
			if (collisionIndex != 0)
			{
				filename += "_" + std::to_string(collisionIndex);
			}
			filename += "_Robot.log";
			const std::string logPath = JoinPath(logDirectory, filename.c_str());
			// Reserve a new name atomically so simultaneous launches never share a log.
			const HANDLE logFile = CreateFileA(logPath.c_str(), GENERIC_WRITE,
				FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (logFile != INVALID_HANDLE_VALUE)
			{
				CloseHandle(logFile);
				if (!gLogger.SetFile(logPath))
				{
					std::cerr << "Could not open log file: " << logPath << '\n';
				}
				break;
			}
			const DWORD error = GetLastError();
			if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
			{
				std::cerr << "Could not create log file: " << logPath << " (error " << error << ")\n";
				break;
			}
			++collisionIndex;
		}
	}
	else
	{
		std::cerr << "Could not create logs directory: " << logDirectory << '\n';
	}
	gLogger.FastLog(log, FLog::Info, "RBlox client starting");
	if (!LuaVM::Init(executableDirectory)) {
		return 1;
	};
	gLogger.FastLogf(log, FLog::Debug, "executable directory: %s",executableDirectory.c_str());
	gLogger.FastLogf(log, FLog::Debug, "launch arguments received: argc=%d, first-argument-length=%u",argc, argc > 1 && argv[1] ? static_cast<unsigned>(strlen(argv[1])) : 0U);
	//std::cin.get();
	try
	{
		WebLaunchParams params;
		std::string error;
		const std::vector<std::string> arguments(argv + 1, argv + argc);
		if (!WebLaunchParams::ParseArguments(arguments, executableDirectory, params, error))
		{
			gLogger.FastLog(log, FLog::Error, error);
			return 2;
		}
		RBXClient client;
		client.SetSslPath(JoinPath(executableDirectory, "ssl\\cacert.pem"));
		if (client.Initialize(std::move(params)) != 0) return 1;
		return client.Run();
	}
	catch (const std::exception&)
	{
		// Exception messages from parsers may include input credentials.
		gLogger.FastLog(log, FLog::Error, "Launch failed with an internal exception; see the last completed stage above");
		return 1;
	}
}
