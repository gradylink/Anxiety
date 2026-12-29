#include "pdos_zip.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>

namespace anxietycli {

namespace {

struct MemReadContext {
  const std::uint8_t *data;
  std::size_t size;
};

std::size_t memReadCallback(void *opaque, mz_uint64 fileOfs, void *buf, std::size_t n) {
  auto *ctx = static_cast<MemReadContext *>(opaque);
  if (fileOfs >= ctx->size) return 0;
  std::size_t available = ctx->size - static_cast<std::size_t>(fileOfs);
  std::size_t toCopy = std::min(n, available);
  std::memcpy(buf, ctx->data + fileOfs, toCopy);
  return toCopy;
}

class ZipReader {
public:
  explicit ZipReader(const std::string &path) : path_(path) {
    std::memset(&zip_, 0, sizeof(zip_));
    if (!mz_zip_reader_init_file(&zip_, path.c_str(), 0)) throw std::runtime_error(std::format("could not open zip '{}'", path));
  }
  ~ZipReader() { mz_zip_reader_end(&zip_); }
  ZipReader(const ZipReader &) = delete;
  ZipReader &operator=(const ZipReader &) = delete;

  mz_zip_archive *handle() { return &zip_; }
  const std::string &path() const { return path_; }

private:
  std::string path_;
  mz_zip_archive zip_;
};

std::vector<std::uint8_t> readLocalExtraField(const std::string &path, mz_uint64 localHeaderOfs) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error(std::format("could not open '{}'", path));

  f.seekg(static_cast<std::streamoff>(localHeaderOfs) + 26);
  unsigned char lenBuf[4];
  f.read(reinterpret_cast<char *>(lenBuf), 4);
  if (!f) throw std::runtime_error(std::format("could not read local header at offset {} in '{}'", localHeaderOfs, path));

  std::uint16_t filenameLen = static_cast<std::uint16_t>(lenBuf[0] | (lenBuf[1] << 8));
  std::uint16_t extraLen = static_cast<std::uint16_t>(lenBuf[2] | (lenBuf[3] << 8));

  std::vector<std::uint8_t> extra(extraLen);
  if (extraLen > 0) {
    f.seekg(static_cast<std::streamoff>(localHeaderOfs) + 30 + filenameLen);
    f.read(reinterpret_cast<char *>(extra.data()), extraLen);
    if (!f) throw std::runtime_error(std::format("could not read extra field at offset {} in '{}'", localHeaderOfs, path));
  }
  return extra;
}

} // namespace

std::optional<std::vector<std::uint8_t>> readZipEntry(const std::string &zipPath, const std::string &entryName) {
  ZipReader zip(zipPath);

  int index = mz_zip_reader_locate_file(zip.handle(), entryName.c_str(), nullptr, 0);
  if (index < 0) return std::nullopt;

  std::size_t size = 0;
  void *data = mz_zip_reader_extract_to_heap(zip.handle(), static_cast<mz_uint>(index), &size, 0);
  if (data == nullptr) throw std::runtime_error(std::format("failed to extract '{}' from '{}'", entryName, zipPath));

  std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t *>(data), static_cast<const std::uint8_t *>(data) + size);
  mz_free(data);
  return bytes;
}

void replaceZipEntries(const std::string &inPath, const std::string &outPath, const std::map<std::string, std::vector<std::uint8_t>> &replacements) {
  if (std::filesystem::absolute(inPath) == std::filesystem::absolute(outPath))
    throw std::runtime_error(std::format("won't write '{}' over itself -- the writer truncates it before the reader finishes; write to a different path instead", outPath));

  ZipReader reader(inPath);

  mz_zip_archive writer;
  std::memset(&writer, 0, sizeof(writer));
  if (!mz_zip_writer_init_file(&writer, outPath.c_str(), 0)) throw std::runtime_error(std::format("could not create zip '{}'", outPath));

  std::map<std::string, bool> replacedFlags;
  for (const auto &[name, data] : replacements) replacedFlags[name] = false;

  mz_uint fileCount = mz_zip_reader_get_num_files(reader.handle());
  for (mz_uint i = 0; i < fileCount; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(reader.handle(), i, &stat)) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("could not stat entry {} in '{}'", i, inPath));
    }

    auto it = replacements.find(stat.m_filename);
    if (it != replacements.end()) {
      MemReadContext ctx{it->second.data(), it->second.size()};
      std::vector<std::uint8_t> localExtra = readLocalExtraField(inPath, stat.m_local_header_ofs);
      if (!mz_zip_writer_add_read_buf_callback(
            &writer,
            stat.m_filename,
            memReadCallback,
            &ctx,
            it->second.size(),
            &stat.m_time,
            nullptr,
            0,
            static_cast<mz_uint>(MZ_DEFAULT_LEVEL) | static_cast<mz_uint>(MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE) | static_cast<mz_uint>(MZ_ZIP_FLAG_ASCII_FILENAME),
            reinterpret_cast<const char *>(localExtra.data()),
            static_cast<mz_uint>(localExtra.size()),
            nullptr,
            0
          )) {
        mz_zip_writer_end(&writer);
        throw std::runtime_error(std::format("could not write replacement entry '{}' into '{}'", it->first, outPath));
      }
      replacedFlags[it->first] = true;
    } else if (!mz_zip_writer_add_from_zip_reader(&writer, reader.handle(), i)) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("could not copy entry '{}' into '{}'", stat.m_filename, outPath));
    }
  }

  for (const auto &[name, done] : replacedFlags) {
    if (!done) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("'{}' has no entry named '{}'", inPath, name));
    }
  }

  if (!mz_zip_writer_finalize_archive(&writer)) {
    mz_zip_writer_end(&writer);
    throw std::runtime_error(std::format("could not finalize zip '{}'", outPath));
  }
  mz_zip_writer_end(&writer);
}

void replaceZipEntry(const std::string &inPath, const std::string &outPath, const std::string &entryName, const std::vector<std::uint8_t> &newData) {
  replaceZipEntries(inPath, outPath, {{entryName, newData}});
}

void applyPdosEdits(const std::string &inPath, const std::string &outPath, const std::vector<PdosEdit> &edits) {
  if (std::filesystem::absolute(inPath) == std::filesystem::absolute(outPath))
    throw std::runtime_error(std::format("won't write '{}' over itself -- the writer truncates it before the reader finishes; write to a different path instead", outPath));

  ZipReader reader(inPath);
  mz_uint fileCount = mz_zip_reader_get_num_files(reader.handle());

  std::map<std::string, const PdosEdit *> removes;
  std::map<std::string, const PdosEdit *> replaces;
  std::vector<const PdosEdit *> adds;
  for (const PdosEdit &edit : edits) {
    if (edit.op == PdosEdit::Op::Remove) removes[edit.path] = &edit;
    else if (edit.op == PdosEdit::Op::Replace) replaces[edit.path] = &edit;
    else adds.push_back(&edit);
  }

  std::map<std::string, bool> existing;
  for (mz_uint i = 0; i < fileCount; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(reader.handle(), i, &stat)) throw std::runtime_error(std::format("could not stat entry {} in '{}'", i, inPath));
    existing[stat.m_filename] = true;
  }

  for (const auto &[name, edit] : removes) {
    if (!existing.count(name)) throw std::runtime_error(std::format("'{}' has no entry named '{}' to remove", inPath, name));
  }
  for (const auto &[name, edit] : replaces) {
    if (!existing.count(name)) throw std::runtime_error(std::format("'{}' has no entry named '{}' to replace", inPath, name));
  }
  for (const PdosEdit *edit : adds) {
    if (existing.count(edit->path)) throw std::runtime_error(std::format("'{}' already has an entry named '{}' -- use replace, not add", inPath, edit->path));
  }

  mz_zip_archive writer;
  std::memset(&writer, 0, sizeof(writer));
  if (!mz_zip_writer_init_file(&writer, outPath.c_str(), 0)) throw std::runtime_error(std::format("could not create zip '{}'", outPath));

  for (mz_uint i = 0; i < fileCount; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(reader.handle(), i, &stat)) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("could not stat entry {} in '{}'", i, inPath));
    }

    if (removes.count(stat.m_filename)) continue;

    auto replaceIt = replaces.find(stat.m_filename);
    if (replaceIt != replaces.end()) {
      const std::vector<std::uint8_t> &data = replaceIt->second->data;
      MemReadContext ctx{data.data(), data.size()};
      std::vector<std::uint8_t> localExtra = readLocalExtraField(inPath, stat.m_local_header_ofs);
      if (!mz_zip_writer_add_read_buf_callback(
            &writer,
            stat.m_filename,
            memReadCallback,
            &ctx,
            data.size(),
            &stat.m_time,
            nullptr,
            0,
            static_cast<mz_uint>(MZ_DEFAULT_LEVEL) | static_cast<mz_uint>(MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE) | static_cast<mz_uint>(MZ_ZIP_FLAG_ASCII_FILENAME),
            reinterpret_cast<const char *>(localExtra.data()),
            static_cast<mz_uint>(localExtra.size()),
            nullptr,
            0
          )) {
        mz_zip_writer_end(&writer);
        throw std::runtime_error(std::format("could not write replacement entry '{}' into '{}'", stat.m_filename, outPath));
      }
      continue;
    }

    if (!mz_zip_writer_add_from_zip_reader(&writer, reader.handle(), i)) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("could not copy entry '{}' into '{}'", stat.m_filename, outPath));
    }
  }

  for (const PdosEdit *edit : adds) {
    if (!mz_zip_writer_add_mem(&writer, edit->path.c_str(), edit->data.data(), edit->data.size(), static_cast<mz_uint>(MZ_DEFAULT_LEVEL))) {
      mz_zip_writer_end(&writer);
      throw std::runtime_error(std::format("could not add new entry '{}' into '{}'", edit->path, outPath));
    }
  }

  if (!mz_zip_writer_finalize_archive(&writer)) {
    mz_zip_writer_end(&writer);
    throw std::runtime_error(std::format("could not finalize zip '{}'", outPath));
  }
  mz_zip_writer_end(&writer);
}

} // namespace anxietycli
