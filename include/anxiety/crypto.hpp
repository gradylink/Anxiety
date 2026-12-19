#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class NotImplementedError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class FirmwareCipher {
public:
  virtual ~FirmwareCipher() = default;

  virtual std::vector<std::uint8_t> decrypt(std::span<const std::uint8_t> rawContainer, std::span<const std::uint8_t> pdKey, const std::string &unlockKey) = 0;

  virtual std::vector<std::uint8_t>
  encrypt(std::span<const std::uint8_t> decryptedBody, std::span<const std::uint8_t> originalContainer, std::span<const std::uint8_t> pdKey, const std::string &unlockKey) = 0;
};

std::unique_ptr<FirmwareCipher> createFirmwareCipher();

} // namespace anxiety
