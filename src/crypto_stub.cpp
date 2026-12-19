#include "anxiety/crypto.hpp"

namespace anxiety {

namespace {

// The person who discovered this has not given me permission to redistribute this, reimplement it yourself, Anxiety's CMake config will auto-load source/crypto.cpp if it
// exists instead of this file.

class UnimplementedFirmwareCipher final : public FirmwareCipher {
public:
  std::vector<std::uint8_t> decrypt(std::span<const std::uint8_t> /*rawContainer*/, std::span<const std::uint8_t> /*pdKey*/, const std::string & /*unlockKey*/) override {
    throw NotImplementedError(
      "anxiety::FirmwareCipher::decrypt is not implemented. Implement your own FirmwareCipher and return it from createFirmwareCipher() in src/crypto.cpp."
    );
  }

  std::vector<std::uint8_t> encrypt(
    std::span<const std::uint8_t> /*decryptedBody*/,
    std::span<const std::uint8_t> /*originalContainer*/,
    std::span<const std::uint8_t> /*pdKey*/,
    const std::string & /*unlockKey*/
  ) override {
    throw NotImplementedError(
      "anxiety::FirmwareCipher::encrypt is not implemented. Implement your own FirmwareCipher and return it from createFirmwareCipher() in src/crypto.cpp."
    );
  }
};

} // namespace

std::unique_ptr<FirmwareCipher> createFirmwareCipher() { return std::make_unique<UnimplementedFirmwareCipher>(); }

} // namespace anxiety
