#include "core/persistence.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/platform_paths.hpp"

namespace ag {
namespace {

namespace fs = std::filesystem;

std::string encode(const std::string& value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size());
    for (unsigned char ch : value) {
        const bool plain = std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == '.' || ch == '/' || ch == ':' ||
                           ch == '~';
        if (plain) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}

int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string decode(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const int hi = hex_value(value[i + 1]);
            const int lo = hex_value(value[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(value[i]);
    }
    return out;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return parts;
}

std::string bookmarks_path() { return join_path(user_data_dir(), "bookmarks.tsv"); }
std::string recent_path() { return join_path(user_data_dir(), "recent.txt"); }
std::string settings_path() { return join_path(user_data_dir(), "settings.tsv"); }

void ensure_data_dir() {
    std::error_code ec;
    fs::create_directories(user_data_dir(), ec);
}

void write_lines_atomic(const std::string& path, const std::vector<std::string>& lines) {
    ensure_data_dir();
    const fs::path target(path);
    const fs::path temp = path + ".tmp";
    {
        std::ofstream file(temp, std::ios::trunc);
        if (!file) return;
        for (const auto& line : lines) file << line << '\n';
    }
    std::error_code ec;
    fs::rename(temp, target, ec);
}

}  // namespace

std::vector<Bookmark> load_bookmarks(const std::string& document_path) {
    std::vector<Bookmark> result;
    std::ifstream file(bookmarks_path());
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        const auto parts = split_tabs(line);
        if (parts.size() < 4) continue;
        if (decode(parts[0]) != document_path) continue;
        Bookmark bookmark;
        try {
            bookmark.page = std::stoi(parts[1]);
            bookmark.created = std::stoll(parts[3]);
        } catch (...) {
            continue;
        }
        if (bookmark.page < 0) continue;
        bookmark.title = decode(parts[2]);
        result.push_back(std::move(bookmark));
    }
    std::sort(result.begin(), result.end(), [](const Bookmark& a, const Bookmark& b) {
        if (a.page != b.page) return a.page < b.page;
        return a.created < b.created;
    });
    return result;
}

void save_bookmarks(const std::string& document_path, const std::vector<Bookmark>& bookmarks) {
    std::vector<std::string> lines;
    {
        std::ifstream file(bookmarks_path());
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line.front() == '#') continue;
            const auto parts = split_tabs(line);
            if (parts.size() < 4 || decode(parts[0]) == document_path) continue;
            lines.push_back(line);
        }
    }
    for (const auto& bookmark : bookmarks) {
        lines.push_back(encode(document_path) + "\t" + std::to_string(bookmark.page) + "\t" +
                        encode(bookmark.title) + "\t" + std::to_string(bookmark.created));
    }
    write_lines_atomic(bookmarks_path(), lines);
}

std::vector<std::string> load_recent_files() {
    std::vector<std::string> result;
    std::ifstream file(recent_path());
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        const std::string path = decode(line);
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        if (std::find(result.begin(), result.end(), path) == result.end()) result.push_back(path);
    }
    return result;
}

void add_recent_file(const std::string& path) {
    if (path.empty()) return;
    std::vector<std::string> recent = load_recent_files();
    std::erase(recent, path);
    recent.insert(recent.begin(), path);
    if (recent.size() > 12) recent.resize(12);
    std::vector<std::string> lines;
    lines.reserve(recent.size());
    for (const auto& item : recent) lines.push_back(encode(item));
    write_lines_atomic(recent_path(), lines);
}

std::string load_setting(const std::string& key, const std::string& fallback) {
    std::ifstream file(settings_path());
    std::string line;
    while (std::getline(file, line)) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        if (decode(line.substr(0, tab)) == key) return decode(line.substr(tab + 1));
    }
    return fallback;
}

void save_setting(const std::string& key, const std::string& value) {
    std::vector<std::string> lines;
    {
        std::ifstream file(settings_path());
        std::string line;
        while (std::getline(file, line)) {
            const auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            if (decode(line.substr(0, tab)) == key) continue;
            lines.push_back(line);
        }
    }
    lines.push_back(encode(key) + "\t" + encode(value));
    write_lines_atomic(settings_path(), lines);
}

}  // namespace ag
