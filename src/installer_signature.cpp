#include "hardwarescope/installer_signature.hpp"

#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <string>

namespace hardwarescope {
namespace {

// Set from the approved SignPath leaf certificate (see RELEASING.md).
constexpr std::wstring_view kPinnedPublisherSubject = L"";

std::wstring LeafSubject(HANDLE state) {
    // Read the actual verified signer, never a timestamp or a separately parsed signature.
    auto* provider = WTHelperProvDataFromStateData(state);
    if (!provider) return {};
    auto* signer = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0);
    if (!signer || signer->dwError != ERROR_SUCCESS) return {};
    auto* leaf = WTHelperGetProvCertFromChain(signer, 0);
    if (!leaf || !leaf->pCert || !leaf->pCert->pCertInfo) return {};

    auto* subject = &leaf->pCert->pCertInfo->Subject;
    constexpr DWORD format = CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG;
    const DWORD length = CertNameToStrW(X509_ASN_ENCODING, subject, format, nullptr, 0);
    if (length <= 1) return {};
    std::wstring name(length, L'\0');
    if (CertNameToStrW(X509_ASN_ENCODING, subject, format, name.data(), length) != length) return {};
    name.pop_back();
    return name;
}

} // namespace

bool VerifyInstallerSignature(const std::filesystem::path& installer) noexcept {
    return VerifyInstallerSignatureWithPin(installer, kPinnedPublisherSubject);
}

bool VerifyInstallerSignatureWithPin(const std::filesystem::path& installer,
    std::wstring_view pin, long* trust_status) noexcept {
    if (pin.empty()) {
        if (trust_status) *trust_status = E_INVALIDARG;
        return false;
    }

    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = installer.c_str();
    WINTRUST_DATA trust{};
    trust.cbStruct = sizeof(trust);
    trust.dwUIChoice = WTD_UI_NONE;
    trust.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    trust.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN;
    trust.dwUnionChoice = WTD_CHOICE_FILE;
    trust.pFile = &file;
    trust.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(nullptr, &action, &trust);
    if (trust_status) *trust_status = status;
    bool accepted = false;
    try {
        if (status == ERROR_SUCCESS && trust.hWVTStateData) {
            accepted = AcceptInstallerSignature(status, LeafSubject(trust.hWVTStateData), pin);
        }
    } catch (...) {
        // A failure to read the subject must still release provider state.
    }
    trust.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &trust);
    return accepted;
}

} // namespace hardwarescope
