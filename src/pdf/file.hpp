#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/document_types.hpp"
#include "pdf/crypto.hpp"
#include "pdf/object.hpp"

namespace ag::pdf {

struct ParserError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct XrefEntry {
    enum class Type : std::uint8_t { Free, InUse, Compressed };
    Type type = Type::Free;
    std::uint64_t offset = 0;
    int gen = 0;
    int stream_num = 0;
    int index = 0;
};

struct InheritedPageAttrs {
    Object media_box;
    Object crop_box;
    Object resources;
    Object rotate;
};

struct PageRef {
    int obj_num = -1;
    int gen = 0;
    InheritedPageAttrs inherited;
};

struct PageRecord {
    int obj_num = -1;
    int gen = 0;
    Object page_dict;
    Object resources;
    Rect crop_box;
    double width = 0.0;
    double height = 0.0;
    int rotate = 0;
};

struct ResolvedLocation {
    int page = -1;
    float x = 0.0F;
    float y = 0.0F;
};

class File {
public:
    static std::shared_ptr<File> open(const std::string& path, const std::string& password, std::string& error);
    ~File();

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool encrypted() const { return crypt_ != nullptr && crypt_->encrypted(); }
    bool needs_password() const { return needs_password_; }
    bool authenticated() const { return authenticated_; }
    bool unlock(const std::string& password, std::string& error);

    const std::string& path() const { return path_; }
    const DocumentInfo& info() const { return info_; }

    int page_count() const;
    PageRecord page(int index) const;
    PageSize page_size(int index) const;
    std::vector<PageSize> all_page_sizes() const;

    std::string page_label(int index) const;
    std::vector<OutlineItem> outline() const;
    std::vector<Link> links(int index) const;
    bool resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const;

    Object resolve(const Object& object) const;
    const Object& get_object(int num) const;
    std::shared_ptr<const std::vector<std::uint8_t>> decoded_stream(const Stream& stream) const;
    std::vector<std::uint8_t> decode_bytes_uncached(const Dict& dict, const std::vector<std::uint8_t>& raw) const;

    std::string decode_text(const PdfString& string) const;
    const FileCrypt* crypt() const { return crypt_.get(); }

private:
    File() = default;

    void load_xref_sections();
    void load_xref_at(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                      Dict& shared_trailer);
    void load_classic_xref(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                           Dict& shared_trailer);
    void load_xref_stream(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                          Dict& shared_trailer);
    void merge_trailer(const Dict& trailer, Dict& shared_trailer);
    void install_crypt(const Dict& encrypt_dict);
    void parse_xref_stream_data(const Stream& stream);
    void build_pages() const;
    void materialize_page(std::size_t index) const;
    bool has_kids_marker(const Ref& ref) const;
    void build_metadata() const;
    void build_named_dests() const;
    void build_label_ranges() const;
    void build_outline_recursive(const Object& first, int depth, std::vector<OutlineItem>& out, int& guard) const;
    std::optional<std::size_t> page_index_for_object(int obj_num) const;
    std::optional<ResolvedLocation> resolve_destination(const Object& dest) const;
    std::string destination_uri(const Object& dest, int current_page) const;
    Object load_object(int num) const;
    void decrypt_object(Object& object, int num, int gen) const;
    void decrypt_strings(Object& object, int num, int gen) const;

    mutable std::recursive_mutex mutex_;
    std::string path_;
    const std::uint8_t* data_ptr() const { return mapped_ != nullptr ? static_cast<const std::uint8_t*>(mapped_) : data_.data(); }
    std::size_t data_size() const { return mapped_ != nullptr ? mapped_size_ : data_.size(); }

    void* mapped_ = nullptr;
    std::size_t mapped_size_ = 0;
    std::vector<std::uint8_t> data_;
    DocumentInfo info_;

    mutable std::unordered_map<int, XrefEntry> xref_;
    mutable std::unordered_map<int, Object> object_cache_;
    mutable std::unordered_map<int, std::shared_ptr<const std::vector<std::uint8_t>>> stream_decode_cache_;
    mutable std::unordered_set<int> loading_objects_;

    Dict trailer_;
    int xref_size_ = 0;
    std::shared_ptr<FileCrypt> crypt_;
    bool authenticated_ = true;
    bool needs_password_ = false;
    mutable bool pages_built_ = false;
    mutable bool labels_built_ = false;
    mutable bool dests_built_ = false;
    mutable bool metadata_built_ = false;

    mutable std::vector<PageRef> page_refs_;
    mutable std::vector<PageRecord> pages_;
    mutable std::vector<bool> page_ready_;
    mutable std::unordered_map<int, std::size_t> page_index_;
    mutable std::vector<std::pair<int, Dict>> label_ranges_;
    mutable std::unordered_map<std::string, Object> named_dests_;
    mutable std::string title_;
    mutable std::string author_;
    mutable std::string subject_;
};

}  // namespace ag::pdf
