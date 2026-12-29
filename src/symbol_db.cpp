#include "anxiety/symbol_db.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <unordered_map>
#include <vector>

namespace anxiety {

namespace {

struct Statement {
  sqlite3_stmt *stmt = nullptr;

  Statement(sqlite3 *db, const char *sql) {
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      throw SymbolDbError(std::format("symbols.db: failed to prepare query: {}", sqlite3_errmsg(db)));
    }
  }
  ~Statement() { sqlite3_finalize(stmt); }
  Statement(const Statement &) = delete;
  Statement &operator=(const Statement &) = delete;
};

std::string namespaceTagForPath(const std::string &path) {
  if (path.empty() || path == "OS") return "";
  std::filesystem::path p(path);
  std::string stem = p.stem().string();
  return stem.empty() ? p.filename().string() : stem;
}

} // namespace

std::map<std::string, std::uint32_t> loadSymbolDb(const std::string &path, std::uint32_t hwId) {
  sqlite3 *db = nullptr;
  if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
    std::string message = sqlite3_errmsg(db);
    sqlite3_close(db);
    throw SymbolDbError(std::format("could not open symbols.db at '{}': {}", path, message));
  }

  struct LineEntry {
    std::uint32_t low;
    std::int64_t fileId;
  };
  std::vector<LineEntry> lines;
  {
    Statement q(db, "SELECT low, file_id FROM lines WHERE hw_id=? ORDER BY low ASC");
    sqlite3_bind_int64(q.stmt, 1, hwId);
    while (sqlite3_step(q.stmt) == SQLITE_ROW) {
      lines.push_back({static_cast<std::uint32_t>(sqlite3_column_int64(q.stmt, 0)), sqlite3_column_int64(q.stmt, 1)});
    }
  }

  std::unordered_map<std::int64_t, std::string> filePaths;
  {
    Statement q(db, "SELECT id, path FROM files");
    while (sqlite3_step(q.stmt) == SQLITE_ROW) {
      const unsigned char *text = sqlite3_column_text(q.stmt, 1);
      filePaths[sqlite3_column_int64(q.stmt, 0)] = text != nullptr ? reinterpret_cast<const char *>(text) : "";
    }
  }

  std::map<std::string, std::uint32_t> symbols;
  {
    Statement q(db, "SELECT name, low FROM functions WHERE hw_id=? AND name != 'hidden'");
    sqlite3_bind_int64(q.stmt, 1, hwId);
    while (sqlite3_step(q.stmt) == SQLITE_ROW) {
      const unsigned char *nameText = sqlite3_column_text(q.stmt, 0);
      if (nameText == nullptr) continue;
      std::string name = reinterpret_cast<const char *>(nameText);
      auto low = static_cast<std::uint32_t>(sqlite3_column_int64(q.stmt, 1));

      std::string tag;
      auto it = std::upper_bound(lines.begin(), lines.end(), low, [](std::uint32_t addr, const LineEntry &e) { return addr < e.low; });
      if (it != lines.begin()) {
        --it;
        auto pathIt = filePaths.find(it->fileId);
        if (pathIt != filePaths.end()) tag = namespaceTagForPath(pathIt->second);
      }

      std::string key = tag.empty() ? name : std::format("{}::{}", tag, name);
      symbols[key] = low;
    }
  }

  sqlite3_close(db);
  return symbols;
}

} // namespace anxiety
