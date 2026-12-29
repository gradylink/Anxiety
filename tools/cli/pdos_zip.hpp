#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace anxietycli {

std::optional<std::vector<std::uint8_t>> readZipEntry(const std::string &zipPath, const std::string &entryName);

void replaceZipEntries(const std::string &inPath, const std::string &outPath, const std::map<std::string, std::vector<std::uint8_t>> &replacements);

void replaceZipEntry(const std::string &inPath, const std::string &outPath, const std::string &entryName, const std::vector<std::uint8_t> &newData);

struct PdosEdit {
  enum class Op { Add, Remove, Replace };
  Op op;
  std::string path;
  std::vector<std::uint8_t> data;
};

void applyPdosEdits(const std::string &inPath, const std::string &outPath, const std::vector<PdosEdit> &edits);

} // namespace anxietycli
