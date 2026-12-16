#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "model_digest.hpp"
#include "models.hpp"
#include <array>
#include <fstream>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace transcribe {
namespace {
class Digest {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm_{};
    BCRYPT_HASH_HANDLE hash_{};
    std::vector<unsigned char> object_;
#else
    EVP_MD_CTX* context_ = EVP_MD_CTX_new();
#endif
public:
    explicit Digest(bool git_blob) {
#ifdef _WIN32
        if (BCryptOpenAlgorithmProvider(&algorithm_, git_blob ? BCRYPT_SHA1_ALGORITHM : BCRYPT_SHA256_ALGORITHM,
                                        nullptr, 0) < 0) throw ModelSetupError("Cannot initialize model digest.");
        DWORD length{}, received{};
        if (BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length),
                              sizeof(length), &received, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            throw ModelSetupError("Cannot initialize model digest.");
        }
        try { object_.resize(length); }
        catch (...) { BCryptCloseAlgorithmProvider(algorithm_, 0); throw; }
        if (BCryptCreateHash(algorithm_, &hash_, object_.data(), length, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            throw ModelSetupError("Cannot initialize model digest.");
        }
#else
        if (!context_ || EVP_DigestInit_ex(context_, git_blob ? EVP_sha1() : EVP_sha256(), nullptr) != 1) {
            EVP_MD_CTX_free(context_);
            throw ModelSetupError("Cannot initialize model digest.");
        }
#endif
    }
    Digest(const Digest&) = delete;
    Digest& operator=(const Digest&) = delete;
    ~Digest() {
#ifdef _WIN32
        BCryptDestroyHash(hash_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
#else
        EVP_MD_CTX_free(context_);
#endif
    }
    void update(std::string_view bytes) {
#ifdef _WIN32
        if (BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                           static_cast<ULONG>(bytes.size()), 0) < 0)
#else
        if (EVP_DigestUpdate(context_, bytes.data(), bytes.size()) != 1)
#endif
            throw ModelSetupError("Cannot compute model digest.");
    }
    std::string finish(bool git_blob) {
        std::array<unsigned char, 32> bytes{};
#ifdef _WIN32
        const auto count = git_blob ? 20u : 32u;
        if (BCryptFinishHash(hash_, bytes.data(), count, 0) < 0)
            throw ModelSetupError("Cannot finish model digest.");
#else
        unsigned count{};
        (void)git_blob;
        if (EVP_DigestFinal_ex(context_, bytes.data(), &count) != 1)
            throw ModelSetupError("Cannot finish model digest.");
#endif
        constexpr char hex[] = "0123456789abcdef";
        std::string text;
        for (unsigned i = 0; i < count; ++i) {
            text += hex[bytes[i] >> 4]; text += hex[bytes[i] & 15];
        }
        return text;
    }
};
void prefix(Digest& digest, std::uintmax_t size, bool git_blob) {
    if (git_blob) {
        const auto header = "blob " + std::to_string(size) + std::string(1, '\0');
        digest.update(header);
    }
}
} // namespace

std::string model_file_digest(const std::filesystem::path& file, bool git_blob,
    const std::function<void()>& check_cancelled) {
    if (check_cancelled) check_cancelled();
    Digest digest(git_blob);
    prefix(digest, std::filesystem::file_size(file), git_blob);
    std::ifstream input(file, std::ios::binary);
    if (!input) throw ModelSetupError("Cannot read model file for verification.");
    std::array<char, 65536> buffer{};
    while (input.read(buffer.data(), buffer.size()) || input.gcount()) {
        if (check_cancelled) check_cancelled();
        digest.update(std::string_view(buffer.data(), static_cast<std::size_t>(input.gcount())));
    }
    if (!input.eof()) throw ModelSetupError("Cannot read complete model file for verification.");
    return digest.finish(git_blob);
}
std::string model_bytes_digest(std::string_view bytes, bool git_blob) {
    Digest digest(git_blob); prefix(digest, bytes.size(), git_blob); digest.update(bytes);
    return digest.finish(git_blob);
}
} // namespace transcribe
