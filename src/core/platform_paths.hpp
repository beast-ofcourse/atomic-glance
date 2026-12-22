#pragma once

#include <string>
#include <vector>

namespace ag {

// User-writable configuration directory (e.g. ~/.config/atomic-glance on Linux).
std::string user_config_dir();

// User-writable data directory (bookmarks, persisted state).
std::string user_data_dir();

// Directory containing the running executable, if it can be determined.
std::string executable_dir();

// Bundled extension roots next to the executable or under an installed prefix.
std::vector<std::string> default_extension_paths();

// Default extensions directory for installing third-party extensions.
std::string user_extensions_dir();

std::string join_path(const std::string& a, const std::string& b);
std::string join_path(const std::string& a, const std::string& b, const std::string& c);

}  // namespace ag
