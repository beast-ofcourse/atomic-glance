#include "core/platform_paths.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace ag {
namespace {

std::string env_or(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && *value != '\0') ? std::string(value) : fallback;
}

std::filesystem::path home_path() {
    return std::filesystem::path(env_or("HOME", "."));
}

}  // namespace

std::string user_config_dir() {
#if defined(_WIN32)
    return (std::filesystem::path(env_or("APPDATA", ".")) / "atomic-glance").generic_string();
#elif defined(__APPLE__)
    return (home_path() / "Library" / "Application Support" / "atomic-glance").generic_string();
#else
    return (std::filesystem::path(env_or("XDG_CONFIG_HOME", (home_path() / ".config").generic_string())) /
            "atomic-glance")
        .generic_string();
#endif
}

std::string user_data_dir() {
#if defined(_WIN32)
    return (std::filesystem::path(env_or("LOCALAPPDATA", ".")) / "atomic-glance").generic_string();
#elif defined(__APPLE__)
    return (home_path() / "Library" / "Application Support" / "atomic-glance").generic_string();
#else
    return (std::filesystem::path(env_or("XDG_DATA_HOME", (home_path() / ".local/share").generic_string())) /
            "atomic-glance")
        .generic_string();
#endif
}

std::string executable_dir() {
    std::error_code ec;
#if defined(_WIN32)
    // GetModuleFileNameW is the only reliable source on Windows.
    wchar_t buffer[32768];
    const auto length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));  // NOLINT
    if (length == 0) return {};
    return std::filesystem::path(std::wstring(buffer, length)).parent_path().generic_string();
#else
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return exe.parent_path().generic_string();
#if defined(__APPLE__)
    // _NSGetExecutablePath
    char buffer[4096];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0) {
        return std::filesystem::weakly_canonical(buffer, ec).parent_path().generic_string();
    }
#endif
    return {};
#endif
}

std::vector<std::string> default_extension_paths() {
    std::vector<std::string> paths;
    const auto add = [&paths](const std::string& candidate) {
        std::error_code ec;
        if (!candidate.empty() && std::filesystem::is_directory(candidate, ec)) {
            for (const auto& existing : paths) {
                if (existing == candidate) return;
            }
            paths.push_back(candidate);
        }
    };

    const auto exe_dir = executable_dir();
    if (!exe_dir.empty()) {
        add(join_path(exe_dir, "extensions"));
        add(join_path(exe_dir, "..", "share/atomic-glance/extensions"));
        add(join_path(exe_dir, "..", "Resources/extensions"));
    }
    add(user_extensions_dir());
    return paths;
}

std::string user_extensions_dir() { return join_path(user_config_dir(), "extensions"); }

std::string join_path(const std::string& a, const std::string& b) {
    return (std::filesystem::path(a) / b).generic_string();
}

std::string join_path(const std::string& a, const std::string& b, const std::string& c) {
    return (std::filesystem::path(a) / b / c).generic_string();
}

}  // namespace ag
