#include "hardwarescope/installer_signature.hpp"

#include <iostream>

#ifdef HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER
#include <windows.h>
#include <wincrypt.h>

#include <fstream>
#include <vector>

namespace {
namespace fs = std::filesystem;

// Read the embedded message independently of the WinVerifyTrust provider state.
std::wstring EmbeddedSubject(const fs::path& path) {
    HCERTSTORE store{};
    HCRYPTMSG message{};
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(),
            CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_BINARY,
            0, nullptr, nullptr, nullptr, &store, &message, nullptr)) return {};

    std::wstring subject;
    DWORD size{};
    if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &size)) {
        std::vector<BYTE> info(size);
        if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, info.data(), &size)) {
            const auto cert = CertFindCertificateInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                0, CERT_FIND_SUBJECT_CERT, info.data(), nullptr);
            if (cert) {
                wchar_t name[1024]{};
                if (CertNameToStrW(X509_ASN_ENCODING, &cert->pCertInfo->Subject,
                        CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, name, 1024) > 1) {
                    subject = name;
                }
                CertFreeCertificateContext(cert);
            }
        }
    }
    CryptMsgClose(message);
    CertCloseStore(store, 0);
    return subject;
}

int CheckSignature(std::string_view scenario, const fs::path& executable) {
    using hardwarescope::VerifyInstallerSignatureWithPin;
    constexpr int skipped = 77;
    constexpr auto test_pin = L"CN=Test Publisher";
    if (scenario == "Unsigned") return VerifyInstallerSignatureWithPin(executable, test_pin) ? 1 : 0;
    if (scenario == "Missing") {
        const fs::path missing = executable.wstring() + L".missing";
        if (fs::exists(missing)) return 2;
        return VerifyInstallerSignatureWithPin(missing, test_pin) ? 1 : 0;
    }

    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) return 2;
    for (const auto name : {L"MRT.exe", L"msiexec.exe", L"wusa.exe", L"WindowsPowerShell\\v1.0\\powershell.exe"}) {
        const auto file = fs::path(system) / name;
        const auto pin = EmbeddedSubject(file);
        if (pin.empty()) continue;
        std::wcout << file << L" signed by " << pin << std::endl;
        if (scenario == "CorrectPin") {
            long status{};
            if (VerifyInstallerSignatureWithPin(file, pin, &status)) return 0;
            if (status == CRYPT_E_REVOCATION_OFFLINE || status == CERT_E_REVOCATION_FAILURE) {
                std::cout << "SKIPPED (offline) certificate revocation unavailable, status 0x"
                          << std::hex << status << '\n';
                return skipped;
            }
            std::cerr << "Correct pin rejected, WinVerifyTrust status 0x" << std::hex << status << '\n';
            return 1;
        }
        if (scenario == "WrongPin") return VerifyInstallerSignatureWithPin(file, test_pin) ? 1 : 0;
        if (scenario == "EmptyPin") return VerifyInstallerSignatureWithPin(file, L"") ? 1 : 0;
        if (scenario == "Tampered") {
            const auto dir = fs::current_path() / (L"signature-test-" + std::to_wstring(GetCurrentProcessId()));
            if (!fs::create_directory(dir)) return 2;
            struct Cleanup {
                const fs::path& directory;
                ~Cleanup() { std::error_code ec; fs::remove_all(directory, ec); }
            } cleanup{dir};
            const auto copy = dir / L"tampered.exe";
            fs::copy_file(file, copy);
            std::fstream stream(copy, std::ios::binary | std::ios::in | std::ios::out);
            // The DOS stub is hashed and precedes the PE checksum and certificate table.
            char byte{};
            stream.seekg(0x40).get(byte);
            stream.seekp(0x40).put(static_cast<char>(byte ^ 1));
            stream.close();
            if (!stream) return 2;
            return VerifyInstallerSignatureWithPin(copy, pin) ? 1 : 0;
        }
        return 2;
    }
    std::cout << "SKIPPED (no System32 candidate with an embedded Authenticode signature)\n";
    return skipped;
}
} // namespace
#endif

int main(int argc, char** argv) {
    using namespace std::literals;
#ifdef HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER
    if (argc == 3 && argv[1] == "ON"sv) return CheckSignature(argv[2], argv[0]);
#endif
    if (argc != 2 || (argv[1] != "OFF"sv && argv[1] != "ON"sv)) return 2;
    // This locally built test executable is an unsigned PE file.
    if (hardwarescope::VerifyInstallerSignature(argv[0]) != (argv[1] == "OFF"sv)) {
        std::cerr << "Unexpected unsigned installer decision with enforcement " << argv[1] << '\n';
        return 1;
    }
    constexpr auto pin = L"CN=HardwareScope, O=Test Publisher"sv;
    struct Case {
        long trust_status;
        std::wstring_view subject;
        std::wstring_view expected;
        bool allow;
    };
    constexpr Case cases[]{
        {0, pin, pin, true},
        {-1, pin, pin, false},
        {1, pin, pin, false}, // WinVerifyTrust requires exactly zero.
        {0, L"", pin, false},
        {0, pin, L"", false},
        {0, L"", L"", false},
        {0, L"CN=HardwareScope, O=Other Publisher", pin, false},
        {0, L"CN=HardwareScope, O=Test Publisher, C=US", pin, false},
        {0, L"CN=HardwareScope, O=test publisher", pin, false},
    };
    for (const auto& test : cases) {
        if (hardwarescope::AcceptInstallerSignature(test.trust_status, test.subject, test.expected) != test.allow) {
            std::wcerr << L"Unexpected installer decision for status " << test.trust_status
                       << L", subject [" << test.subject << L"], pin [" << test.expected << L"]\n";
            return 1;
        }
    }
    return 0;
}
