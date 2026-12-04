#pragma once

#include <string>
#include <fstream>
#include <sstream>

class FileUtil
{
public:
    static int ReadAllText(std::string path, std::string& content)
    {
        std::ifstream file(path, std::ios::binary);

        if (!file.is_open())
            return -1;

        std::stringstream stream;
        stream << file.rdbuf();

        if (file.bad())
            return -2;

        content = stream.str();
        return 0;
    }
};