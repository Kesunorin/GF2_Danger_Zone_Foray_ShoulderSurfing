#pragma once
#include <windows.h>
#include "BindingMigration.h"
#include "BindingShape.h"
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
namespace runtime {
// Length-prefixed UTF-8; no code, addresses or declaration-order heuristics.
// The profile is issued for one process lifetime, never reused after restart.
struct BindingProfile {
    static constexpr size_t maxBytes = 4 * 1024 * 1024;
    static constexpr const char *baselineIdentity = "41c2c3a4d515416eeba6fdd87c992a86ea026547684392f0103d9060b3780fc6";
    std::deque<std::string> strings;
    std::vector<MigrationType> types;
    std::vector<MigrationField> fields;
    std::vector<MigrationMethod> methods;
    std::string assemblyHash;
    BindingProfile() = default;
    BindingProfile(const BindingProfile &) = delete;
    BindingProfile &operator=(const BindingProfile &) = delete;
    static uint64_t processBirth() {
        FILETIME birth{}, exit{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &birth, &exit, &kernel, &user))
            throw std::runtime_error("Cannot verify binding profile process lifetime");
        return (uint64_t(birth.dwHighDateTime) << 32) | birth.dwLowDateTime;
    }
    static std::unique_ptr<BindingProfile> parse(const std::vector<unsigned char> &bytes,
                                                uint32_t pid, uint64_t birth) {
        if (bytes.size() > maxBytes || bytes.size() < 24)
            throw std::runtime_error("Binding profile size invalid");
        size_t cursor{};
        auto take = [&](size_t n) {
            if (n > bytes.size() - cursor)
                throw std::runtime_error("Truncated binding profile");
            auto p = bytes.data() + cursor;
            cursor += n;
            return p;
        };
        auto u32 = [&]() { uint32_t value{}; std::memcpy(&value, take(4), 4); return value; };
        auto u64 = [&]() { uint64_t value{}; std::memcpy(&value, take(8), 8); return value; };
        if (std::memcmp(take(8), "GF2BIND1", 8) || u32() != 1)
            throw std::runtime_error("Unsupported binding profile format");
        if (u32() != pid || u64() != birth)
            throw std::runtime_error("Binding profile belongs to another process lifetime");
        auto result = std::make_unique<BindingProfile>();
        auto text = [&](bool empty = false, bool multiline = false) {
            auto n = u32();
            if (n > 512 * 1024 || (!empty && !n))
                throw std::runtime_error("Binding profile text bound exceeded");
            std::string s(reinterpret_cast<const char *>(take(n)), n);
            for (unsigned char c : s)
                if (!c || c == 127 || (c < 32 && !(multiline && c == '\n')))
                    throw std::runtime_error("Invalid binding profile text");
            if (n && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(n), nullptr, 0))
                throw std::runtime_error("Invalid binding profile UTF-8");
            result->strings.push_back(std::move(s));
            return result->strings.back().c_str();
        };
        if (std::string(text()) != baselineIdentity)
            throw std::runtime_error("Binding profile baseline differs from this mod");
        result->assemblyHash = text();
        if (result->assemblyHash.size() != 64 ||
            result->assemblyHash.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("Invalid managed assembly identity");
        auto nt = u32(), nf = u32(), nm = u32();
        if (nt != std::size(migrationTypes) || nf != std::size(migrationFields) || nm != std::size(migrationMethods))
            throw std::runtime_error("Incomplete binding profile scope");
        std::set<std::string> logical, targets;
        for (uint32_t i{}; i < nt; ++i) {
            MigrationType t{}; t.name = text(); t.target = text(); t.image = text(); t.shape = text(false, true);
            bool known{};
            for (const auto &expected : migrationTypes)
                if (!std::strcmp(expected.name, t.name) && !std::strcmp(expected.image, t.image)) known = true;
            if (!known || !logical.insert(t.name).second || !targets.insert(std::string(t.image) + ":" + t.target).second)
                throw std::runtime_error("Unknown or duplicate binding profile type");
            result->types.push_back(t);
        }
        logical.clear(); targets.clear();
        for (uint32_t i{}; i < nf; ++i) {
            MigrationField f{}; f.owner = text(); f.name = text(); f.target = text(); f.type = text();
            auto flags = u32(), offset = u32();
            if (flags > 65535 || offset > 0x1000000)
                throw std::runtime_error("Invalid binding profile field layout");
            f.flags = int(flags); f.offset = int(offset);
            bool known{};
            for (const auto &expected : migrationFields)
                if (!std::strcmp(expected.owner, f.owner) && !std::strcmp(expected.name, f.name)) known = true;
            if (!known || !logical.insert(std::string(f.owner) + ":" + f.name).second ||
                !targets.insert(std::string(f.owner) + ":" + f.target).second)
                throw std::runtime_error("Unknown or duplicate binding profile field");
            result->fields.push_back(f);
        }
        logical.clear(); targets.clear();
        for (uint32_t i{}; i < nm; ++i) {
            MigrationMethod m{}; m.owner = text(); m.name = text(); m.target = text(); m.result = text(); m.params = text(true);
            m.flags = u32();
            bool known{};
            for (const auto &expected : migrationMethods)
                if (!std::strcmp(expected.owner, m.owner) && !std::strcmp(expected.name, m.name) &&
                    bindingParameters(expected.params).size() == bindingParameters(m.params).size()) known = true;
            if (!known || m.flags > 65535 ||
                !logical.insert(std::string(m.owner) + ":" + m.name + ":" + std::to_string(bindingParameters(m.params).size())).second ||
                !targets.insert(std::string(m.owner) + ":" + m.target + ":" + m.result + ":" + m.params).second)
                throw std::runtime_error("Unknown or duplicate binding profile method");
            result->methods.push_back(m);
        }
        if (cursor != bytes.size())
            throw std::runtime_error("Trailing binding profile data");
        return result;
    }
    static std::unique_ptr<BindingProfile> load(const std::filesystem::path &path) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() < 0 || uint64_t(file.tellg()) > maxBytes)
            throw std::runtime_error("Missing or oversized binding profile; use the startup launcher");
        std::vector<unsigned char> bytes(static_cast<size_t>(file.tellg()));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size())))
            throw std::runtime_error("Cannot read binding profile");
        return parse(bytes, GetCurrentProcessId(), processBirth());
    }
};
} // namespace runtime
