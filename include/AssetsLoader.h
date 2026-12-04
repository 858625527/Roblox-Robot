#pragma once

#include <memory>
#include <string>
#include <vector>

class AssetsLoader
{
public:
    explicit AssetsLoader(const std::string& containerName);
    virtual ~AssetsLoader();

    virtual bool Exists(const std::string& fileName) const;
    virtual std::vector<unsigned char> getFile(const std::string& fileName) const;

private:
    std::wstring ResolveFile(const std::string& fileName) const;
    std::wstring m_rootDirectory;
};

// Replace this factory when containers need a different storage backend.
std::unique_ptr<AssetsLoader> CreateAssetsLoader(const std::string& containerName);
