#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace utts {

// SHA-256 (FIPS 180-4). Used to check a downloaded model against the digest in the catalog.
class Sha256 {
public:
    Sha256();
    void update(const void * data, size_t size);
    // Finishes and returns the digest as lowercase hex. The object is not to be used afterwards.
    std::string hex();

private:
    void compress(const uint8_t * block);

    std::array<uint32_t, 8> state_;
    std::array<uint8_t, 64> buffer_{};
    size_t buffered_ = 0;
    uint64_t total_bytes_ = 0;
};

}  // namespace utts
