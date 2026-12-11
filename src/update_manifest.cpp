#include "hardwarescope/update_manifest.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <stdexcept>
#include <utility>
#include <set>
#include <vector>
#include <nlohmann/json.hpp>

namespace hardwarescope {
namespace {

bool ParseComponent(const std::string_view text, std::uint32_t& value) noexcept {
    if (text.empty() || text.size() > 10U) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

std::wstring WidenAscii(const std::string_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (const auto character : text) result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(character)));
    return result;
}

} // namespace

std::optional<SemanticVersion> ParseSemanticVersion(std::string_view text) noexcept {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1U);
    const auto first = text.find('.');
    const auto second = first == std::string_view::npos ? std::string_view::npos : text.find('.', first + 1U);
    if (first == std::string_view::npos || second == std::string_view::npos || text.find('.', second + 1U) != std::string_view::npos) return std::nullopt;
    SemanticVersion version{};
    if (!ParseComponent(text.substr(0U, first), version.major)
        || !ParseComponent(text.substr(first + 1U, second - first - 1U), version.minor)
        || !ParseComponent(text.substr(second + 1U), version.patch)) return std::nullopt;
    return version;
}

bool IsTrustedInstallerUrl(const std::wstring_view url, const SemanticVersion& version) noexcept {
    constexpr std::wstring_view current_prefix = L"https://github.com/Cero-SC/HardwareScope/releases/download/";
    // HardwareScope 2.0.4 and earlier only trust this exact pre-rename path.
    // Keep accepting it so the public manifest can bridge those installations
    // to versions that know the current repository owner.
    constexpr std::wstring_view legacy_prefix = L"https://github.com/Aydren1/HardwareScope/releases/download/";
    try {
        const auto number = std::to_wstring(version.major) + L"." + std::to_wstring(version.minor)
            + L"." + std::to_wstring(version.patch);
        const auto path = L"v" + number + L"/HardwareScope-Setup-" + number + L"-x64.exe";
        return (url.starts_with(current_prefix) && url.substr(current_prefix.size()) == path)
            || (url.starts_with(legacy_prefix) && url.substr(legacy_prefix.size()) == path);
    } catch (...) {
        return false;
    }
}

std::optional<UpdateManifest> ParseUpdateManifest(const std::string_view json) noexcept {
    if (json.size() > 64U * 1024U) return std::nullopt;
    try {
        using Json = nlohmann::json;
        std::vector<std::set<std::string>> object_keys;
        const auto document = Json::parse(json.begin(), json.end(),
            [&object_keys](const int depth, const Json::parse_event_t event, Json& value) {
                // Throw to abort parsing immediately, rather than filtering invalid subtrees.
                if (depth > 32) throw std::invalid_argument("Manifest nesting limit");
                if (event == Json::parse_event_t::object_start) object_keys.emplace_back();
                else if (event == Json::parse_event_t::object_end) object_keys.pop_back();
                else if (event == Json::parse_event_t::key &&
                    !object_keys.back().insert(value.get<std::string>()).second)
                    throw std::invalid_argument("Duplicate manifest key");
                return true;
            });
        if (!document.is_object()) return std::nullopt;
        for (const auto* field : {"version", "channel", "installer", "sha256"}) {
            if (!document.contains(field) || !document.at(field).is_string()) return std::nullopt;
        }
        if (!document.contains("size") || !document.at("size").is_number_unsigned()) return std::nullopt;
        const auto& version_text = document.at("version").get_ref<const std::string&>();
        const auto& channel = document.at("channel").get_ref<const std::string&>();
        const auto& installer = document.at("installer").get_ref<const std::string&>();
        const auto& sha256 = document.at("sha256").get_ref<const std::string&>();
        const auto size = document.at("size").get<std::uint64_t>();
        if (channel != "stable") return std::nullopt;
        // WinHTTP consumes a URL; reject decoded control/non-ASCII characters explicitly.
        if (!std::all_of(installer.begin(), installer.end(), [](const unsigned char c) { return c >= 0x21U && c <= 0x7eU; })) return std::nullopt;
        const auto version = ParseSemanticVersion(version_text);
        if (!version || size == 0U || size > 512ULL * 1024ULL * 1024ULL || sha256.size() != 64U) return std::nullopt;
        if (!std::all_of(sha256.begin(), sha256.end(), [](const char character) { return std::isxdigit(static_cast<unsigned char>(character)) != 0; })) return std::nullopt;
        auto url = WidenAscii(installer);
        if (!IsTrustedInstallerUrl(url, *version)) return std::nullopt;
        std::string normalized_hash{sha256};
        std::transform(normalized_hash.begin(), normalized_hash.end(), normalized_hash.begin(), [](const char character) { return static_cast<char>(std::toupper(static_cast<unsigned char>(character))); });
        return UpdateManifest{*version, std::move(url), std::move(normalized_hash), size};
    } catch (...) {
        // Includes malformed JSON, duplicate keys, excessive nesting, and allocation errors.
        return std::nullopt;
    }
}

} // namespace hardwarescope
