#include "hardwarescope/update_client.hpp"

#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    const bool download = (argc == 2 || argc == 3) && std::string_view{argv[1]} == "--download";
    if (argc != 1 && !download) return 2;
    const hardwarescope::SemanticVersion installed{
        HARDWARESCOPE_VERSION_MAJOR,
        HARDWARESCOPE_VERSION_MINOR,
        HARDWARESCOPE_VERSION_PATCH};
    const auto result = hardwarescope::CheckStableUpdate(installed);
    if (result.status == hardwarescope::UpdateCheckStatus::failed) {
        std::cerr << "FAIL: stable update manifest could not be downloaded or verified; error=" << result.system_error << '\n';
        return 1;
    }
    std::cout << "OK: verified stable manifest version "
              << result.manifest.version.major << '.'
              << result.manifest.version.minor << '.'
              << result.manifest.version.patch
              << (result.status == hardwarescope::UpdateCheckStatus::available ? " is available\n" : " does not supersede this build\n");
    if (download) {
        const auto version = std::to_string(result.manifest.version.major) + "."
            + std::to_string(result.manifest.version.minor) + "." + std::to_string(result.manifest.version.patch);
        if (argc == 3 && version != argv[2]) {
            std::cerr << "FAIL: public feed has not advertised expected version " << argv[2] << '\n';
            return 1;
        }
        const auto installer = hardwarescope::DownloadVerifiedInstaller(result.manifest);
        if (!installer) {
            std::cerr << "FAIL: public installer download or size/SHA-256 verification failed\n";
            return 1;
        }
        std::cout << "OK: production update client downloaded and verified the advertised installer\n";
    }
    return 0;
}
