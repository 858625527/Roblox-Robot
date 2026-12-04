#ifndef BASE64CPP_H
#define BASE64CPP_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <stdexcept>

/**
 * Base64Cpp —— 单头文件 Base64 编解码工具（C++14）
 *
 * 特性:
 *   - 支持字符串 (std::string) 与二进制 (std::vector<std::uint8_t> / 裸指针)
 *   - 标准 Base64（带 '=' 填充）与 URL-safe Base64（'-' '_'，无填充）
 *   - 解码时容忍空白字符、允许省略填充；同时接受标准与 URL-safe 字母表
 *   - 提供 "bool 返回失败" 与 "异常抛出" 两套接口
 *
 * 用法:
 *   std::string  enc = Base64Cpp::encode("hello");        // aGVsbG8=
 *   std::string  dec = Base64Cpp::decodeToString(enc);    // hello
 *   auto         bin = Base64Cpp::decode(enc);            // 失败抛异常
 *
 *   std::vector<std::uint8_t> data = {0x00, 0xFF};
 *   std::string  b64 = Base64Cpp::encode(data);
 *   std::vector<std::uint8_t> out;
 *   if (!Base64Cpp::decode(b64, out)) { * 处理错误 * }
 */
class Base64Cpp {
public:
    // ==================== 编码 ====================

    /** 标准 Base64 编码（带 '=' 填充） */
    static std::string encode(const std::uint8_t* data, std::size_t size) {
        return encodeImpl(data, size, false);
    }

    static std::string encode(const std::vector<std::uint8_t>& data) {
        return encodeImpl(data.empty() ? nullptr : data.data(), data.size(), false);
    }

    static std::string encode(const std::string& data) {
        return encodeImpl(reinterpret_cast<const std::uint8_t*>(data.data()),
            data.size(), false);
    }

    /** URL-safe Base64 编码（使用 '-' 和 '_'，不带填充） */
    static std::string encodeUrlSafe(const std::uint8_t* data, std::size_t size) {
        return encodeImpl(data, size, true);
    }

    static std::string encodeUrlSafe(const std::vector<std::uint8_t>& data) {
        return encodeImpl(data.empty() ? nullptr : data.data(), data.size(), true);
    }

    static std::string encodeUrlSafe(const std::string& data) {
        return encodeImpl(reinterpret_cast<const std::uint8_t*>(data.data()),
            data.size(), true);
    }

    // ==================== 解码 ====================

    /**
     * 解码为二进制数据。
     * @return true 成功；false 输入非法（此时 out 的内容无意义，请勿使用）。
     */
    static bool decode(const char* data, std::size_t size,
        std::vector<std::uint8_t>& out) {
        return decodeImpl(data, size, out);
    }

    static bool decode(const std::string& in, std::vector<std::uint8_t>& out) {
        return decodeImpl(in.data(), in.size(), out);
    }

    static bool decodeToString(const std::string& in, std::string& out) {
        std::vector<std::uint8_t> bytes;
        if (!decodeImpl(in.data(), in.size(), bytes)) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return true;
    }

    /** 解码为二进制数据；输入非法时抛出 std::invalid_argument。 */
    static std::vector<std::uint8_t> decode(const std::string& in) {
        std::vector<std::uint8_t> out;
        if (!decodeImpl(in.data(), in.size(), out)) {
            throw std::invalid_argument("Base64Cpp::decode: invalid base64 input");
        }
        return out;
    }

    /** 解码为字符串；输入非法时抛出 std::invalid_argument。 */
    static std::string decodeToString(const std::string& in) {
        std::string out;
        if (!decodeToString(in, out)) {
            throw std::invalid_argument("Base64Cpp::decodeToString: invalid base64 input");
        }
        return out;
    }

    /** 判断是否为合法的 Base64 文本（容忍空白与缺失的填充）。 */
    static bool isValid(const std::string& in) {
        std::vector<std::uint8_t> tmp;
        return decodeImpl(in.data(), in.size(), tmp);
    }

private:
    // -------------------- 编码实现 --------------------
    static std::string encodeImpl(const std::uint8_t* data, std::size_t size,
        bool urlSafe) {
        static const char kStd[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        static const char kUrl[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        const char* table = urlSafe ? kUrl : kStd;

        std::string out;
        out.reserve((size + 2) / 3 * 4);

        std::size_t i = 0;
        while (i + 3 <= size) {
            const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                static_cast<std::uint32_t>(data[i + 2]);
            out.push_back(table[(v >> 18) & 0x3F]);
            out.push_back(table[(v >> 12) & 0x3F]);
            out.push_back(table[(v >> 6) & 0x3F]);
            out.push_back(table[v & 0x3F]);
            i += 3;
        }

        const std::size_t rem = size - i;
        if (rem == 1) {
            const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
            out.push_back(table[(v >> 18) & 0x3F]);
            out.push_back(table[(v >> 12) & 0x3F]);
            if (!urlSafe) {
                out.append("==");
            }
        }
        else if (rem == 2) {
            const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                (static_cast<std::uint32_t>(data[i + 1]) << 8);
            out.push_back(table[(v >> 18) & 0x3F]);
            out.push_back(table[(v >> 12) & 0x3F]);
            out.push_back(table[(v >> 6) & 0x3F]);
            if (!urlSafe) {
                out.push_back('=');
            }
        }
        return out;
    }

    // -------------------- 解码查表 --------------------
    static const std::int8_t* decodeTable() {
        struct Table {
            std::int8_t v[256];
            Table() {
                for (int i = 0; i < 256; ++i) {
                    v[i] = -1;
                }
                const char* alpha =
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                for (int i = 0; i < 64; ++i) {
                    v[static_cast<unsigned char>(alpha[i])] =
                        static_cast<std::int8_t>(i);
                }
                // URL-safe 字母表
                v[static_cast<unsigned char>('-')] = 62;
                v[static_cast<unsigned char>('_')] = 63;
            }
        };
        static const Table table;  // C++11 起局部静态初始化线程安全
        return table.v;
    }

    // -------------------- 解码实现 --------------------
    static bool decodeImpl(const char* data, std::size_t size,
        std::vector<std::uint8_t>& out) {
        out.clear();
        if (size == 0) {
            return true;
        }

        const std::int8_t* table = decodeTable();
        out.reserve(size / 4 * 3 + 3);

        std::uint32_t buf = 0;      // 位缓冲
        int           bits = 0;     // 缓冲中有效的 bit 数 (0..7)
        std::size_t   dataChars = 0;// 有效数据字符数（不含 '=' 和空白）
        int           padCount = 0; // 已遇到的 '=' 数量

        for (std::size_t i = 0; i < size; ++i) {
            const unsigned char c = static_cast<unsigned char>(data[i]);

            // 忽略空白字符（支持 MIME 换行等）
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                continue;
            }

            if (c == '=') {
                if (++padCount > 2) {
                    return false;   // 填充最多两个
                }
                continue;
            }

            if (padCount > 0) {
                return false;       // '=' 之后不允许再出现数据字符
            }

            const std::int8_t v = table[c];
            if (v < 0) {
                return false;       // 非法字符
            }

            buf = ((buf << 6) | static_cast<std::uint32_t>(v)) & 0xFFFFFFu;
            bits += 6;
            ++dataChars;

            if (bits >= 8) {
                bits -= 8;
                out.push_back(static_cast<std::uint8_t>((buf >> bits) & 0xFF));
            }
        }

        // 只剩 1 个字符（6 bit）无法构成任何字节 → 非法
        if (dataChars % 4 == 1) {
            return false;
        }
        // 若存在填充，则 (数据字符 + 填充) 必须是 4 的倍数
        if (padCount > 0 && (dataChars + padCount) % 4 != 0) {
            return false;
        }

        return true;
    }
};

#endif // BASE64CPP_H