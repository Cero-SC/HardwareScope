#pragma once

#include <filesystem>
#include <string_view>

namespace hardwarescope {

[[nodiscard]] constexpr bool AcceptInstallerSignature(long trust_status,
    std::wstring_view leaf_subject, std::wstring_view pinned_subject) noexcept {
    return trust_status == 0 && !pinned_subject.empty() && leaf_subject == pinned_subject;
}

#ifdef HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER
[[nodiscard]] bool VerifyInstallerSignatureWithPin(const std::filesystem::path& installer,
    std::wstring_view pin, long* trust_status = nullptr) noexcept;
[[nodiscard]] bool VerifyInstallerSignature(const std::filesystem::path& installer) noexcept;
#else
[[nodiscard]] inline bool VerifyInstallerSignature(const std::filesystem::path&) noexcept {
    return true;
}
#endif

} // namespace hardwarescope
