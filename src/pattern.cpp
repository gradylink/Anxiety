#include "anxiety/pattern.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace anxiety {

BytePattern parseBytePattern(const std::string &text) {
  BytePattern pattern;
  std::size_t i = 0;
  while (i < text.size()) {
    if (std::isspace(static_cast<unsigned char>(text[i]))) {
      ++i;
      continue;
    }
    if (text[i] == '?') {
      pattern.push_back(std::nullopt);
      ++i;
      if (i < text.size() && text[i] == '?') ++i;
      continue;
    }
    if (i + 1 >= text.size() || !std::isxdigit(static_cast<unsigned char>(text[i])) || !std::isxdigit(static_cast<unsigned char>(text[i + 1]))) {
      throw std::runtime_error("invalid byte pattern: expected two hex digits or '?' at position " + std::to_string(i));
    }
    pattern.push_back(static_cast<std::uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    i += 2;
  }
  if (pattern.empty()) throw std::runtime_error("byte pattern is empty");
  return pattern;
}

std::vector<std::uint32_t> findPattern(const FirmwareImage &image, const BytePattern &pattern) {
  std::vector<std::uint32_t> hits;
  const auto &bytes = image.bytes();
  if (pattern.empty() || bytes.size() < pattern.size()) return hits;

  for (std::size_t offset = image.headerSize(); offset + pattern.size() <= bytes.size(); ++offset) {
    bool matched = true;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
      if (pattern[i].has_value() && *pattern[i] != bytes[offset + i]) {
        matched = false;
        break;
      }
    }
    if (matched) hits.push_back(image.offsetToVa(offset));
  }
  return hits;
}

std::vector<std::uint32_t> findBytes(const FirmwareImage &image, std::span<const std::uint8_t> needle) {
  std::vector<std::uint32_t> hits;
  const auto &bytes = image.bytes();
  if (needle.empty() || bytes.size() < needle.size()) return hits;

  for (std::size_t offset = image.headerSize(); offset + needle.size() <= bytes.size(); ++offset) {
    if (std::equal(needle.begin(), needle.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset))) {
      hits.push_back(image.offsetToVa(offset));
    }
  }
  return hits;
}

std::vector<FreeSpaceRun> findFreeSpace(const FirmwareImage &image, std::uint32_t minLength) {
  std::vector<FreeSpaceRun> runs;
  const auto &bytes = image.bytes();
  std::size_t offset = image.headerSize();
  while (offset < bytes.size()) {
    std::uint8_t fill = bytes[offset];
    if ((fill != 0x00 && fill != 0xFF) || image.isReserved(image.offsetToVa(offset))) {
      ++offset;
      continue;
    }
    std::size_t start = offset;
    while (offset < bytes.size() && bytes[offset] == fill && !image.isReserved(image.offsetToVa(offset))) ++offset;
    std::size_t length = offset - start;
    if (length >= minLength) {
      runs.push_back({image.offsetToVa(start), static_cast<std::uint32_t>(length)});
    }
  }
  std::sort(runs.begin(), runs.end(), [](const FreeSpaceRun &a, const FreeSpaceRun &b) { return a.length > b.length; });
  return runs;
}

} // namespace anxiety
