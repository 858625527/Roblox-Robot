#include "AssetsLoader.h"
#include <fstream>
#include <limits>
#include <stdexcept>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace
{
    std::wstring RelativePath(const std::string& name)
    {
        if (name.empty() || name.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
            name.find('\0') != std::string::npos || name.find(':') != std::string::npos ||
            name.find_first_of("*?\"<>|") != std::string::npos || name[0] == '/' || name[0] == '\\')
        {
            throw std::runtime_error("Expected a relative asset path");
        }

        std::string normalized = name;
        for (std::size_t index = 0; index < normalized.size(); ++index)
        {
            if (normalized[index] == '/')
            {
                normalized[index] = '\\';
            }
        }
        std::size_t start = 0;
        while (start < normalized.size())
        {
            std::size_t end = normalized.find('\\', start);
            if (end == std::string::npos)
            {
                end = normalized.size();
            }
            const std::string component = normalized.substr(start, end - start);
            if (component.empty() || component == "." || component == ".." ||
                component.back() == '.' || component.back() == ' ')
            {
                throw std::runtime_error("Invalid asset path component");
            }
            start = end + 1;
        }
        if (normalized.back() == '\\')
        {
            throw std::runtime_error("Expected a file or container name");
        }

        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            normalized.data(), static_cast<int>(normalized.size()), nullptr, 0);
        if (length == 0)
        {
            throw std::runtime_error("Asset path is not valid UTF-8");
        }
        std::wstring result(static_cast<std::size_t>(length), L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, normalized.data(),
            static_cast<int>(normalized.size()), &result[0], length) == 0)
        {
            throw std::runtime_error("Could not convert asset path");
        }
        return result;
    }

    std::wstring ExecutableDirectory()
    {
        std::vector<wchar_t> buffer(32768);
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0 || length >= buffer.size())
        {
            throw std::runtime_error("Could not locate executable directory");
        }
        const std::wstring path(buffer.data(), length);
        const std::size_t separator = path.find_last_of(L"\\/");
        if (separator == std::wstring::npos)
        {
            throw std::runtime_error("Executable directory is unavailable");
        }
        return path.substr(0, separator);
    }
}

AssetsLoader::AssetsLoader(const std::string& containerName)
{
    if (containerName.find_first_of("/\\") != std::string::npos)
    {
        throw std::runtime_error("Container must be a single directory name");
    }
    m_rootDirectory = ExecutableDirectory() + L"\\" + RelativePath(containerName);
}

AssetsLoader::~AssetsLoader()
{
}

std::wstring AssetsLoader::ResolveFile(const std::string& fileName) const
{
    return m_rootDirectory + L"\\" + RelativePath(fileName);
}

bool AssetsLoader::Exists(const std::string& fileName) const
{
    const std::wstring path = ResolveFile(fileName);
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        {
            return false;
        }
        throw std::runtime_error("Could not inspect asset file");
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::vector<unsigned char> AssetsLoader::getFile(const std::string& fileName) const
{
    const std::wstring path = ResolveFile(fileName);
    // MSVC's wide-path overload keeps UTF-8 Lua paths usable on Windows.
    std::ifstream file(path.c_str(), std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        throw std::runtime_error("Could not open asset file");
    }
    const std::streamoff length = file.tellg();
    if (length < 0 || static_cast<unsigned long long>(length) >
        static_cast<unsigned long long>((std::numeric_limits<std::streamsize>::max)()) ||
        static_cast<unsigned long long>(length) >
        static_cast<unsigned long long>((std::numeric_limits<std::size_t>::max)()))
    {
        throw std::runtime_error("Could not determine asset file size");
    }
    std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
    file.seekg(0, std::ios::beg);
    if (!file)
    {
        throw std::runtime_error("Could not seek asset file");
    }
    if (!bytes.empty())
    {
        file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length));
        if (!file)
        {
            throw std::runtime_error("Could not read complete asset file");
        }
    }
    return bytes;
}

std::unique_ptr<AssetsLoader> CreateAssetsLoader(const std::string& containerName)
{
    return std::unique_ptr<AssetsLoader>(new AssetsLoader(containerName));
}
