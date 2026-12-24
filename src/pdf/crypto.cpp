#include "pdf/crypto.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace ag::pdf {
namespace {

constexpr std::array<std::uint8_t, 32> kPadding = {
    0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08,
    0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A,
};


constexpr std::array<std::uint32_t, 64> kMd5K = {
    0xD76AA478U, 0xE8C7B756U, 0x242070DBU, 0xC1BDCEEEU, 0xF57C0FAFU, 0x4787C62AU, 0xA8304613U, 0xFD469501U,
    0x698098D8U, 0x8B44F7AFU, 0xFFFF5BB1U, 0x895CD7BEU, 0x6B901122U, 0xFD987193U, 0xA679438EU, 0x49B40821U,
    0xF61E2562U, 0xC040B340U, 0x265E5A51U, 0xE9B6C7AAU, 0xD62F105DU, 0x02441453U, 0xD8A1E681U, 0xE7D3FBC8U,
    0x21E1CDE6U, 0xC33707D6U, 0xF4D50D87U, 0x455A14EDU, 0xA9E3E905U, 0xFCEFA3F8U, 0x676F02D9U, 0x8D2A4C8AU,
    0xFFFA3942U, 0x8771F681U, 0x6D9D6122U, 0xFDE5380CU, 0xA4BEEA44U, 0x4BDECFA9U, 0xF6BB4B60U, 0xBEBFBC70U,
    0x289B7EC6U, 0xEAA127FAU, 0xD4EF3085U, 0x04881D05U, 0xD9D4D039U, 0xE6DB99E5U, 0x1FA27CF8U, 0xC4AC5665U,
    0xF4292244U, 0x432AFF97U, 0xAB9423A7U, 0xFC93A039U, 0x655B59C3U, 0x8F0CCC92U, 0xFFEFF47DU, 0x85845DD1U,
    0x6FA87E4FU, 0xFE2CE6E0U, 0xA3014314U, 0x4E0811A1U, 0xF7537E82U, 0xBD3AF235U, 0x2AD7D2BBU, 0xEB86D391U,
};
constexpr std::array<int, 64> kMd5S = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

std::array<std::uint8_t, 16> md5_raw(const std::uint8_t* data, std::size_t size) {
    std::uint32_t a = 0x67452301U, b = 0xEFCDAB89U, c = 0x98BADCFEU, d = 0x10325476U;
    auto block = [&](const std::uint8_t* p) {
        std::uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = static_cast<std::uint32_t>(p[i * 4]) | (static_cast<std::uint32_t>(p[i * 4 + 1]) << 8) |
                   (static_cast<std::uint32_t>(p[i * 4 + 2]) << 16) |
                   (static_cast<std::uint32_t>(p[i * 4 + 3]) << 24);
        }
        std::uint32_t aa = a, bb = b, cc = c, dd = d;
        for (int i = 0; i < 64; ++i) {
            std::uint32_t f = 0;
            int g = 0;
            if (i < 16) { f = (bb & cc) | (~bb & dd); g = i; }
            else if (i < 32) { f = (dd & bb) | (~dd & cc); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = bb ^ cc ^ dd; g = (3 * i + 5) % 16; }
            else { f = cc ^ (bb | ~dd); g = (7 * i) % 16; }
            const std::uint32_t sum = aa + f + kMd5K[static_cast<std::size_t>(i)] + m[static_cast<std::size_t>(g)];
            const int shift = kMd5S[static_cast<std::size_t>(i)];
            aa = dd;
            dd = cc;
            cc = bb;
            bb += (sum << shift) | (sum >> (32 - shift));
        }
        a += aa;
        b += bb;
        c += cc;
        d += dd;
    };
    std::size_t full = size / 64;
    for (std::size_t i = 0; i < full; ++i) block(data + i * 64);
    const std::size_t tail = size % 64;
    std::array<std::uint8_t, 128> buffer{};
    if (tail > 0) std::memcpy(buffer.data(), data + full * 64, tail);
    buffer[tail] = 0x80;
    const std::size_t pad_end = tail < 56 ? 64 : 128;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8ULL;
    for (int i = 0; i < 8; ++i) buffer[pad_end - 8 + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((bits >> (i * 8)) & 0xFFU);
    block(buffer.data());
    if (pad_end == 128) block(buffer.data() + 64);
    std::array<std::uint8_t, 16> out{};
    const std::array<std::uint32_t, 4> state{a, b, c, d};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) out[static_cast<std::size_t>(i * 4 + j)] =
            static_cast<std::uint8_t>((state[static_cast<std::size_t>(i)] >> (j * 8)) & 0xFFU);
    }
    return out;
}

std::vector<std::uint8_t> digest(const EVP_MD* md, const std::uint8_t* data, std::size_t size) {
    thread_local EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    std::vector<std::uint8_t> out(static_cast<std::size_t>(EVP_MD_size(md)));
    unsigned int length = 0;
    const bool ok = ctx != nullptr && EVP_DigestInit_ex(ctx, md, nullptr) == 1 &&
                    EVP_DigestUpdate(ctx, data, size) == 1 && EVP_DigestFinal_ex(ctx, out.data(), &length) == 1;
    if (!ok) throw CryptError("digest failed");
    out.resize(length);
    return out;
}

std::vector<std::uint8_t> bytes_of(const std::string& value) {
    return std::vector<std::uint8_t>(value.begin(), value.end());
}

std::vector<std::uint8_t> pad_password(const std::string& password) {
    std::vector<std::uint8_t> out;
    out.reserve(32);
    const std::size_t count = std::min<std::size_t>(password.size(), 32);
    for (std::size_t i = 0; i < count; ++i) out.push_back(static_cast<std::uint8_t>(password[i]));
    for (std::size_t i = count; i < 32; ++i) out.push_back(kPadding[i - count]);
    return out;
}

std::vector<std::uint8_t> obj_key(const std::vector<std::uint8_t>& file_key, int obj_num, int gen, bool aes) {
    std::vector<std::uint8_t> material = file_key;
    material.push_back(static_cast<std::uint8_t>(obj_num & 0xFF));
    material.push_back(static_cast<std::uint8_t>((obj_num >> 8) & 0xFF));
    material.push_back(static_cast<std::uint8_t>((obj_num >> 16) & 0xFF));
    material.push_back(static_cast<std::uint8_t>(gen & 0xFF));
    material.push_back(static_cast<std::uint8_t>((gen >> 8) & 0xFF));
    if (aes) {
        material.insert(material.end(), {'s', 'A', 'l', 'T'});
    }
    auto hash = md5_bytes(material.data(), material.size());
    const std::size_t key_len = std::min<std::size_t>(file_key.size() + 5, 16);
    hash.resize(key_len);
    return hash;
}


std::vector<std::uint8_t> r6_hash(const std::string& password, const std::uint8_t* salt, std::size_t salt_len,
                                  const std::vector<std::uint8_t>& user_key) {
    std::vector<std::uint8_t> input;
    input.insert(input.end(), password.begin(), password.end());
    input.insert(input.end(), salt, salt + salt_len);
    input.insert(input.end(), user_key.begin(), user_key.end());

    std::vector<std::uint8_t> k = sha256_bytes(input.data(), input.size());
    std::vector<std::uint8_t> e;
    std::uint8_t round = 0;
    for (int iteration = 0; iteration < 64 || static_cast<std::uint8_t>(e.back()) > round - 32; ++iteration) {
        std::vector<std::uint8_t> k1;
        k1.reserve(k.size() * 64);
        for (int j = 0; j < 64; ++j) k1.insert(k1.end(), k.begin(), k.end());
        e.assign(k1.size(), 0);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        if (ctx == nullptr) throw CryptError("AES allocation failed");
        int out_len = 0;
        int final_len = 0;
        const bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, k.data(), k.data() + 16) == 1 &&
                        EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
                        EVP_EncryptUpdate(ctx, e.data(), &out_len, k1.data(), static_cast<int>(k1.size())) == 1 &&
                        EVP_EncryptFinal_ex(ctx, e.data() + out_len, &final_len) == 1;
        EVP_CIPHER_CTX_free(ctx);
        if (!ok) throw CryptError("AES encryption failed");
        unsigned sum = 0;
        for (int j = 0; j < 16; ++j) sum += e[static_cast<std::size_t>(j)];
        const std::uint8_t selector = static_cast<std::uint8_t>(sum % 3);
        const EVP_MD* md = selector == 0 ? EVP_sha256() : (selector == 1 ? EVP_sha384() : EVP_sha512());
        k = digest(md, e.data(), e.size());
        round = static_cast<std::uint8_t>(round + 1);
        if (iteration >= 63 && static_cast<std::uint8_t>(e.back()) <= round - 32) break;
    }
    std::vector<std::uint8_t> result(k.begin(), k.begin() + 32);
    return result;
}

}  // namespace

std::vector<std::uint8_t> md5_bytes(const std::uint8_t* data, std::size_t size) {
    auto raw = md5_raw(data, size);
    return std::vector<std::uint8_t>(raw.begin(), raw.end());
}

std::vector<std::uint8_t> sha256_bytes(const std::uint8_t* data, std::size_t size) {
    return digest(EVP_sha256(), data, size);
}

std::vector<std::uint8_t> sha384_bytes(const std::uint8_t* data, std::size_t size) {
    return digest(EVP_sha384(), data, size);
}

std::vector<std::uint8_t> sha512_bytes(const std::uint8_t* data, std::size_t size) {
    return digest(EVP_sha512(), data, size);
}

void rc4_crypt(std::vector<std::uint8_t>& data, const std::uint8_t* key, std::size_t key_size) {
    if (key_size == 0) return;
    std::array<std::uint8_t, 256> s{};
    for (int i = 0; i < 256; ++i) s[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    std::uint8_t j = 0;
    for (int i = 0; i < 256; ++i) {
        j = static_cast<std::uint8_t>(j + s[static_cast<std::size_t>(i)] + key[static_cast<std::size_t>(i) % key_size]);
        std::swap(s[static_cast<std::size_t>(i)], s[j]);
    }
    std::uint8_t i = 0;
    j = 0;
    for (std::uint8_t& byte : data) {
        i = static_cast<std::uint8_t>(i + 1);
        j = static_cast<std::uint8_t>(j + s[i]);
        std::swap(s[i], s[j]);
        const std::uint8_t k = s[static_cast<std::uint8_t>(s[i] + s[j])];
        byte = static_cast<std::uint8_t>(byte ^ k);
    }
}

std::vector<std::uint8_t> aes_cbc_decrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                                          const std::uint8_t* data, std::size_t size, bool strip_padding) {
    if (size == 0) return {};
    const EVP_CIPHER* cipher = key_size == 32 ? EVP_aes_256_cbc() : EVP_aes_128_cbc();
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) throw CryptError("AES allocation failed");
    std::vector<std::uint8_t> out(size + 16);
    int len = 0;
    int final_len = 0;
    const bool ok = EVP_DecryptInit_ex(ctx, cipher, nullptr, key, iv) == 1 &&
                    EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
                    EVP_DecryptUpdate(ctx, out.data(), &len, data, static_cast<int>(size)) == 1 &&
                    EVP_DecryptFinal_ex(ctx, out.data() + len, &final_len) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) return {};
    out.resize(static_cast<std::size_t>(len + final_len));
    if (strip_padding && !out.empty()) {
        const std::uint8_t pad = out.back();
        if (pad >= 1 && pad <= 16 && pad <= out.size()) out.resize(out.size() - pad);
    }
    return out;
}

std::shared_ptr<FileCrypt> FileCrypt::from_encrypt_dict(const Dict& encrypt, const std::string& id_first) {
    auto crypt = std::make_shared<FileCrypt>();
    crypt->encrypted_ = true;
    crypt->filter_name_ = std::string(dict_get(encrypt, "Filter") != nullptr ? dict_get(encrypt, "Filter")->as_name()
                                                                             : std::string_view{});
    if (crypt->filter_name_ != "Standard") throw CryptError("unsupported security handler: " + crypt->filter_name_);
    crypt->version_ = dict_int(encrypt, "V", 0);
    crypt->revision_ = dict_int(encrypt, "R", 0);
    crypt->key_bits_ = dict_int(encrypt, "Length", crypt->version_ == 1 ? 40 : 128);
    crypt->encrypt_metadata_ = dict_bool(encrypt, "EncryptMetadata", true);
    crypt->permissions_ = static_cast<std::int32_t>(dict_int(encrypt, "P", 0));
    crypt->id_first_ = bytes_of(id_first);

    auto read_bytes = [&](const char* key) {
        const Object* value = encrypt.find(key);
        if (value == nullptr || value->as_string() == nullptr) return std::vector<std::uint8_t>{};
        const std::string& bytes = value->as_string()->bytes;
        return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
    };
    crypt->o_ = read_bytes("O");
    crypt->u_ = read_bytes("U");
    crypt->oe_ = read_bytes("OE");
    crypt->ue_ = read_bytes("UE");
    crypt->perms_ = read_bytes("Perms");

    crypt->str_method_ = "Identity";
    crypt->stm_method_ = "Identity";
    if (crypt->version_ >= 4) {
        const auto name_or = [&](const char* key, const char* fallback) {
            const Object* value = encrypt.find(key);
            if (value != nullptr && value->is_name()) return std::string(value->as_name());
            return std::string(fallback);
        };
        crypt->str_method_ = name_or("StrF", crypt->revision_ >= 5 ? "StdCF" : "Identity");
        crypt->stm_method_ = name_or("StmF", crypt->revision_ >= 5 ? "StdCF" : "Identity");
        const Object* cf_obj = encrypt.find("CF");
        const Dict* cf = cf_obj != nullptr ? cf_obj->as_dict() : nullptr;
        if (cf != nullptr) {
            const auto resolve_method = [&](std::string method) -> std::string {
                if (method == "Identity") return method;
                const Object* entry = cf->find(method);
                if (entry == nullptr) return method;
                const Dict* method_dict = entry->as_dict();
                if (method_dict == nullptr) return method;
                const Object* cfm = method_dict->find("CFM");
                return cfm != nullptr ? std::string(cfm->as_name("V2")) : std::string("V2");
            };
            if (crypt->version_ == 4) {
                crypt->str_method_ = resolve_method(crypt->str_method_);
                crypt->stm_method_ = resolve_method(crypt->stm_method_);
            }
        }
    }
    if (crypt->version_ <= 2) {
        crypt->str_method_ = "V2";
        crypt->stm_method_ = "V2";
    }
    return crypt;
}

bool FileCrypt::derive_key_r234(const std::vector<std::uint8_t>& padded_password, std::vector<std::uint8_t>& key) const {
    const std::size_t key_len = static_cast<std::size_t>(std::clamp(key_bits_, 40, 128) / 8);
    std::vector<std::uint8_t> input = padded_password;
    input.insert(input.end(), o_.begin(), o_.end());
    input.push_back(static_cast<std::uint8_t>(permissions_ & 0xFF));
    input.push_back(static_cast<std::uint8_t>((permissions_ >> 8) & 0xFF));
    input.push_back(static_cast<std::uint8_t>((permissions_ >> 16) & 0xFF));
    input.push_back(static_cast<std::uint8_t>((permissions_ >> 24) & 0xFF));
    input.insert(input.end(), id_first_.begin(), id_first_.end());
    if (revision_ >= 4 && !encrypt_metadata_) {
        input.insert(input.end(), {0xFF, 0xFF, 0xFF, 0xFF});
    }
    std::array<std::uint8_t, 16> hash = md5_raw(input.data(), input.size());
    if (revision_ >= 3) {
        for (int i = 0; i < 50; ++i) hash = md5_raw(hash.data(), std::min(key_len, hash.size()));
    }
    key.assign(hash.begin(), hash.begin() + static_cast<std::ptrdiff_t>(std::min(key_len, hash.size())));
    return true;
}

bool FileCrypt::try_user_password(const std::vector<std::uint8_t>& padded, bool set_key) {
    std::vector<std::uint8_t> key;
    derive_key_r234(padded, key);
    if (revision_ == 2) {
        std::vector<std::uint8_t> test(kPadding.begin(), kPadding.end());
        rc4_crypt(test, key.data(), key.size());
        if (test.size() <= u_.size() && std::equal(test.begin(), test.end(), u_.begin())) {
            if (set_key) key_ = key;
            return true;
        }
        return false;
    }
    std::vector<std::uint8_t> hash_input(kPadding.begin(), kPadding.end());
    hash_input.insert(hash_input.end(), id_first_.begin(), id_first_.end());
    auto hash = md5_bytes(hash_input.data(), hash_input.size());
    std::vector<std::uint8_t> value = hash;
    rc4_crypt(value, key.data(), key.size());
    for (std::uint8_t i = 1; i <= 19; ++i) {
        std::vector<std::uint8_t> step_key(key.size());
        for (std::size_t j = 0; j < key.size(); ++j) step_key[j] = static_cast<std::uint8_t>(key[j] ^ i);
        rc4_crypt(value, step_key.data(), step_key.size());
    }
    if (value.size() <= u_.size() && std::equal(value.begin(), value.end(), u_.begin())) {
        if (set_key) key_ = key;
        return true;
    }
    return false;
}

bool FileCrypt::accepts_empty_password() const {
    if (!encrypted_ || authenticated_) return true;
    // Authentication is performed at open; report based on current state.
    return authenticated_;
}

bool FileCrypt::authenticate(const std::string& password) {
    if (!encrypted_) {
        authenticated_ = true;
        return true;
    }
    if (revision_ >= 5) {
        std::string pwd = password;
        if (pwd.size() > 127) pwd.resize(127);
        auto hash_for = [&](const std::uint8_t* salt, std::size_t salt_len,
                            const std::vector<std::uint8_t>& udata) -> std::vector<std::uint8_t> {
            if (revision_ == 5) {
                std::vector<std::uint8_t> input(pwd.begin(), pwd.end());
                input.insert(input.end(), salt, salt + salt_len);
                input.insert(input.end(), udata.begin(), udata.end());
                return sha256_bytes(input.data(), input.size());
            }
            return r6_hash(pwd, salt, salt_len, udata);
        };

        const std::vector<std::uint8_t> empty_user;
        if (u_.size() >= 48) {
            auto hash = hash_for(u_.data() + 32, 8, empty_user);
            if (hash.size() >= 32 && std::equal(hash.begin(), hash.begin() + 32, u_.begin())) {
                auto intermediate = hash_for(u_.data() + 40, 8, empty_user);
                if (intermediate.size() >= 32) {
                    const std::vector<std::uint8_t> zero_iv(16, 0);
                    const auto decrypted = aes_cbc_decrypt(intermediate.data(), 32, zero_iv.data(), ue_.data(), ue_.size(), false);
                    if (decrypted.size() == 32) {
                        key_ = decrypted;
                        authenticated_ = true;
                        return true;
                    }
                }
            }
        }
        if (o_.size() >= 48 && u_.size() >= 48) {
            const std::vector<std::uint8_t> u48(u_.begin(), u_.begin() + 48);
            auto hash = hash_for(o_.data() + 32, 8, u48);
            if (hash.size() >= 32 && std::equal(hash.begin(), hash.begin() + 32, o_.begin())) {
                auto intermediate = hash_for(o_.data() + 40, 8, u48);
                if (intermediate.size() >= 32) {
                    const std::vector<std::uint8_t> zero_iv(16, 0);
                    const auto decrypted = aes_cbc_decrypt(intermediate.data(), 32, zero_iv.data(), oe_.data(), oe_.size(), false);
                    if (decrypted.size() == 32) {
                        key_ = decrypted;
                        authenticated_ = true;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    std::vector<std::uint8_t> padded = pad_password(password);
    if (try_user_password(padded, true)) {
        authenticated_ = true;
        return true;
    }

    // Try as owner password: recover padded user password from /O.
    std::vector<std::uint8_t> owner_pad = pad_password(password);
    std::array<std::uint8_t, 16> hash = md5_raw(owner_pad.data(), owner_pad.size());
    const std::size_t key_len = static_cast<std::size_t>(std::clamp(key_bits_, 40, 128) / 8);
    if (revision_ >= 3) {
        for (int i = 0; i < 50; ++i) hash = md5_raw(hash.data(), std::min(key_len, hash.size()));
    }
    std::vector<std::uint8_t> owner_key(hash.begin(),
                                        hash.begin() + static_cast<std::ptrdiff_t>(std::min(key_len, hash.size())));
    std::vector<std::uint8_t> recovered = o_;
    if (revision_ == 2) {
        rc4_crypt(recovered, owner_key.data(), owner_key.size());
    } else {
        for (int i = 19; i >= 0; --i) {
            std::vector<std::uint8_t> step_key(owner_key.size());
            for (std::size_t j = 0; j < owner_key.size(); ++j) {
                step_key[j] = static_cast<std::uint8_t>(owner_key[j] ^ static_cast<std::uint8_t>(i));
            }
            rc4_crypt(recovered, step_key.data(), step_key.size());
        }
    }
    recovered.resize(32);
    if (try_user_password(recovered, true)) {
        authenticated_ = true;
        return true;
    }
    return false;
}

bool FileCrypt::decrypt_with_key_method(std::vector<std::uint8_t>& bytes, int obj_num, int gen, bool is_string) const {
    if (!encrypted_) return true;
    const std::string& method = is_string ? str_method_ : stm_method_;
    if (method == "Identity") return true;
    if (method == "V2") {
        const auto key = obj_key(key_, obj_num, gen, false);
        rc4_crypt(bytes, key.data(), key.size());
        return true;
    }
    if (method == "AESV2" || method == "AESV3") {
        const bool aes256 = method == "AESV3";
        std::vector<std::uint8_t> key;
        if (aes256) {
            key = key_;
        } else {
            key = obj_key(key_, obj_num, gen, true);
        }
        if (bytes.size() < 16) {
            bytes.clear();
            return false;
        }
        std::vector<std::uint8_t> iv(bytes.begin(), bytes.begin() + 16);
        const std::size_t cipher_len = (bytes.size() - 16) & ~static_cast<std::size_t>(15);
        const auto decrypted =
            aes_cbc_decrypt(key.data(), aes256 ? 32 : 16, iv.data(), bytes.data() + 16, cipher_len, true);
        bytes = decrypted;
        return true;
    }
    return false;
}

std::string FileCrypt::decrypt_string(const std::string& bytes, int obj_num, int gen) const {
    if (!encrypted_ || bytes.empty()) return bytes;
    std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
    if (!decrypt_with_key_method(data, obj_num, gen, true)) return {};
    return std::string(data.begin(), data.end());
}

std::vector<std::uint8_t> FileCrypt::decrypt_stream(std::vector<std::uint8_t> bytes, int obj_num, int gen) const {
    if (!encrypted_) return bytes;
    decrypt_with_key_method(bytes, obj_num, gen, false);
    return bytes;
}

}  // namespace ag::pdf
