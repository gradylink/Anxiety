#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class PatchContainerError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class PatchPackage {
public:
  std::string manifestSource;
  std::map<std::string, std::vector<std::uint8_t>> blobs;

  static PatchPackage loadFromFile(const std::string &path);
  void saveToFile(const std::string &path) const;
};

} // namespace anxiety
