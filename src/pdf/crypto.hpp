#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "pdf/object.hpp"

namespace ag::pdf {

struct CryptError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::vector<std::uint8_t> md5_bytes(const std::uint8_t* data, std::size_t size);
std::vector<std::uint8_t> sha256_bytes(const std::uint8_t* data, std::size_t size);
std::vector<std::uint8_t> sha384_bytes(const std::uint8_t* data, std::size_t size);
std::vector<std::uint8_t> sha512_bytes(const std::uint8_t* data, std::size_t size);
void rc4_crypt(std::vector<std::uint8_t>& data, const std::uint8_t* key, std::size_t key_size);
std::vector<std::uint8_t> aes_cbc_decrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                                          const std::uint8_t* data, std::size_t size, bool strip_padding);

// Standard security handler. Immutable after construction; safe to share
// between threads.
class FileCrypt {
public:
    static std::shared_ptr<FileCrypt> from_encrypt_dict(const Dict& encrypt, const std::string& id_first);

    bool encrypted() const { return encrypted_; }
    bool accepts_empty_password() const;
    bool authenticate(const std::string& password);  // called once at load; not thread-safe
    bool authenticated() const { return authenticated_; }

    std::string decrypt_string(const std::string& bytes, int obj_num, int gen) const;
    std::vector<std::uint8_t> decrypt_stream(std::vector<std::uint8_t> bytes, int obj_num, int gen) const;

private:
    friend class CryptBuilder;
    bool encrypted_ = false;
    bool authenticated_ = false;
    int revision_ = 0;
    int version_ = 0;
    int key_bits_ = 40;
    bool encrypt_metadata_ = true;
    std::string filter_name_;
    std::string stm_method_ = "Identity";
    std::string str_method_ = "Identity";
    std::vector<std::uint8_t> o_;
    std::vector<std::uint8_t> u_;
    std::vector<std::uint8_t> oe_;
    std::vector<std::uint8_t> ue_;
    std::vector<std::uint8_t> perms_;
    std::vector<std::uint8_t> id_first_;
    std::int32_t permissions_ = 0;
    std::vector<std::uint8_t> key_;

    bool try_user_password(const std::vector<std::uint8_t>& padded, bool set_key);
    bool derive_key_r234(const std::vector<std::uint8_t>& padded_password, std::vector<std::uint8_t>& key) const;
    bool decrypt_with_key_method(std::vector<std::uint8_t>& bytes, int obj_num, int gen, bool is_string) const;
};

}  // namespace ag::pdf
