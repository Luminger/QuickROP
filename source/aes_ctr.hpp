#pragma once

#include <cstddef>
#include <cstdint>

#ifdef __SWITCH__
#include <switch.h>
#else
#include <openssl/evp.h>
#endif

namespace quickrop::crypto {

// AES-128-CTR over the 16-byte counter block NSZ stores: the block's low 8
// bytes are the big-endian block index. libnx and OpenSSL both increment that
// index the same way for the payload sizes involved here.
class Aes128Ctr {
public:
    Aes128Ctr() = default;
    ~Aes128Ctr() { reset(); }
    Aes128Ctr(const Aes128Ctr&) = delete;
    Aes128Ctr& operator=(const Aes128Ctr&) = delete;

    bool init(const std::uint8_t* key, const std::uint8_t* counter) {
        reset();
#ifdef __SWITCH__
        aes128CtrContextCreate(&context_, key, counter);
        ready_ = true;
        return true;
#else
        context_ = EVP_CIPHER_CTX_new();
        if (!context_) return false;
        if (EVP_EncryptInit_ex(context_, EVP_aes_128_ctr(), nullptr, key, counter) != 1 ||
            EVP_CIPHER_CTX_set_padding(context_, 0) != 1) {
            reset();
            return false;
        }
        ready_ = true;
        return true;
#endif
    }

    void reset() {
        ready_ = false;
#ifndef __SWITCH__
        if (context_) EVP_CIPHER_CTX_free(context_);
        context_ = nullptr;
#endif
    }

    bool crypt(std::uint8_t* data, std::size_t size) {
        if (!ready_) return false;
        if (size == 0) return true;
#ifdef __SWITCH__
        aes128CtrCrypt(&context_, data, data, size);
        return true;
#else
        int produced = 0;
        if (EVP_EncryptUpdate(context_, data, &produced, data,
                              static_cast<int>(size)) != 1) {
            return false;
        }
        return static_cast<std::size_t>(produced) == size;
#endif
    }

private:
#ifdef __SWITCH__
    Aes128CtrContext context_{};
#else
    EVP_CIPHER_CTX* context_ = nullptr;
#endif
    bool ready_ = false;
};

} // namespace quickrop::crypto
