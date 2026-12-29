#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>

namespace anxiety {

class SymbolDbError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

std::map<std::string, std::uint32_t> loadSymbolDb(const std::string &path, std::uint32_t hwId = 1);

} // namespace anxiety
