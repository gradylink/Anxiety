#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class PatchContainerError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

struct PatchMetadata {
  std::string id;
  std::string name;
  std::string description;
  std::string version;
  std::vector<std::string> dependencies;
};

class PatchPackage {
public:
  std::string manifestSource;
  std::map<std::string, std::vector<std::uint8_t>> blobs;
  std::optional<PatchMetadata> metadata;

  static PatchPackage loadFromFile(const std::string &path);
  void saveToFile(const std::string &path) const;
};

} // namespace anxiety
