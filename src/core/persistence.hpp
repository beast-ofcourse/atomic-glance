#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ag {

struct Bookmark {
    int page = 0;
    std::string title;
    std::int64_t created = 0;
};

std::vector<Bookmark> load_bookmarks(const std::string& document_path);
void save_bookmarks(const std::string& document_path, const std::vector<Bookmark>& bookmarks);

std::vector<std::string> load_recent_files();
void add_recent_file(const std::string& path);

std::string load_setting(const std::string& key, const std::string& fallback);
void save_setting(const std::string& key, const std::string& value);

}  // namespace ag
