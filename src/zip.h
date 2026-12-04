#pragma once

// A minimal .zip writer and reader for memory snapshots. Entries are stored uncompressed, so any
// tool can open them; the reader accepts only such entries and checks their CRC.

#include <windows.h>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

namespace os1e {

inline uint32_t Crc32(const std::string& data) {
    static const struct Table {
        uint32_t v[256];
        Table() {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                v[i] = c;
            }
        }
    } table;
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char c : data) crc = table.v[(crc ^ c) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// The archive bytes for name -> content. Names are plain ASCII file names; total below 4 GB.
inline std::string ZipBytes(const std::map<std::string, std::string>& files) {
    std::string out, central;
    auto put = [](std::string& to, uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) to += static_cast<char>(v >> (8 * i));
    };
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const unsigned time = (now.wHour << 11) | (now.wMinute << 5) | (now.wSecond / 2);
    const unsigned date = ((now.wYear - 1980) << 9) | (now.wMonth << 5) | now.wDay;
    for (const auto& file : files) {
        const uint32_t offset = static_cast<uint32_t>(out.size()), crc = Crc32(file.second);
        // version, flags, method 0, time, date, crc, sizes, name length, extra length
        std::string common;
        put(common, 20, 2); put(common, 0, 2); put(common, 0, 2); put(common, time, 2); put(common, date, 2);
        put(common, crc, 4); put(common, file.second.size(), 4); put(common, file.second.size(), 4);
        put(common, file.first.size(), 2); put(common, 0, 2);
        put(out, 0x04034b50, 4);
        out += common + file.first + file.second;
        put(central, 0x02014b50, 4);
        put(central, 20, 2);
        central += common;
        put(central, 0, 2); put(central, 0, 2); put(central, 0, 2); put(central, 0, 4); put(central, offset, 4);
        central += file.first;
    }
    const size_t at = out.size();
    out += central;
    put(out, 0x06054b50, 4); put(out, 0, 2); put(out, 0, 2); put(out, files.size(), 2); put(out, files.size(), 2);
    put(out, central.size(), 4); put(out, at, 4); put(out, 0, 2);
    return out;
}

// False for anything damaged, compressed or not a zip; `files` is then not to be used.
inline bool ZipParse(const std::string& zip, std::map<std::string, std::string>& files) {
    files.clear();
    auto get = [&](size_t at, int bytes) {
        uint64_t v = 0;
        for (int i = 0; i < bytes && at + i < zip.size(); ++i) {
            v |= static_cast<uint64_t>(static_cast<unsigned char>(zip[at + i])) << (8 * i);
        }
        return static_cast<size_t>(v);
    };
    if (zip.size() < 22) return false;
    size_t end = zip.size() - 22;
    while (end > 0 && get(end, 4) != 0x06054b50) --end;
    if (get(end, 4) != 0x06054b50) return false;
    const size_t count = get(end + 10, 2);
    size_t at = get(end + 16, 4);
    for (size_t i = 0; i < count; ++i) {
        if (at + 46 > zip.size() || get(at, 4) != 0x02014b50 || get(at + 10, 2) != 0) return false;
        const size_t crc = get(at + 16, 4), size = get(at + 20, 4), name_len = get(at + 28, 2), local = get(at + 42, 4);
        if (at + 46 + name_len > zip.size() || local + 30 > zip.size() || get(local, 4) != 0x04034b50) return false;
        const size_t data = local + 30 + get(local + 26, 2) + get(local + 28, 2);
        if (data > zip.size() || size > zip.size() - data) return false;
        std::string content = zip.substr(data, size);
        if (Crc32(content) != crc) return false;
        files[zip.substr(at + 46, name_len)] = std::move(content);
        at += 46 + name_len + get(at + 30, 2) + get(at + 32, 2);
    }
    return true;
}

} // namespace os1e
