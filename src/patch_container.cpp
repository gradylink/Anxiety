#include "anxiety/patch_container.hpp"

#include <array>
#include <cstdio>
#include <format>

namespace anxiety {

namespace {

constexpr std::array<char, 4> magic = {'A', 'N', 'X', 'P'};
constexpr std::uint16_t version = 2;
constexpr std::uint8_t recordManifest = 1;
constexpr std::uint8_t recordBlob = 2;
constexpr std::uint8_t recordMetadata = 3;
constexpr std::uint8_t recordFileOp = 4;

class FileReader {
public:
  explicit FileReader(const std::string &path) : path_(path) {
    f_ = std::fopen(path.c_str(), "rb");
    if (f_ == nullptr) throw PatchContainerError(std::format("could not open '{}' for reading", path));
  }
  ~FileReader() {
    if (f_ != nullptr) std::fclose(f_);
  }
  FileReader(const FileReader &) = delete;
  FileReader &operator=(const FileReader &) = delete;

  bool atEof() {
    int c = std::fgetc(f_);
    if (c == EOF) return true;
    std::ungetc(c, f_);
    return false;
  }

  void readBytes(void *dst, std::size_t count) {
    if (count == 0) return;
    std::size_t got = std::fread(dst, 1, count, f_);
    if (got != count) throw PatchContainerError(std::format("unexpected end of file in '{}'", path_));
  }

  std::uint8_t readU8() {
    std::uint8_t v = 0;
    readBytes(&v, 1);
    return v;
  }

  std::uint16_t readU16() {
    std::uint8_t b[2];
    readBytes(b, 2);
    return static_cast<std::uint16_t>(b[0] | (b[1] << 8));
  }

  std::uint32_t readU32() {
    std::uint8_t b[4];
    readBytes(b, 4);
    return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) | (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
  }

  std::string readString(std::size_t length) {
    std::string s(length, '\0');
    readBytes(s.data(), length);
    return s;
  }

  std::vector<std::uint8_t> readBlob(std::size_t length) {
    std::vector<std::uint8_t> v(length);
    readBytes(v.data(), length);
    return v;
  }

  std::string readLenString() { return readString(readU32()); }

private:
  std::string path_;
  std::FILE *f_ = nullptr;
};

class FileWriter {
public:
  explicit FileWriter(const std::string &path) : path_(path) {
    f_ = std::fopen(path.c_str(), "wb");
    if (f_ == nullptr) throw PatchContainerError(std::format("could not open '{}' for writing", path));
  }
  ~FileWriter() {
    if (f_ != nullptr) std::fclose(f_);
  }
  FileWriter(const FileWriter &) = delete;
  FileWriter &operator=(const FileWriter &) = delete;

  void writeBytes(const void *src, std::size_t count) {
    if (count == 0) return;
    std::size_t put = std::fwrite(src, 1, count, f_);
    if (put != count) throw PatchContainerError(std::format("short write to '{}'", path_));
  }

  void writeU8(std::uint8_t v) { writeBytes(&v, 1); }

  void writeU16(std::uint16_t v) {
    std::uint8_t b[2] = {static_cast<std::uint8_t>(v & 0xff), static_cast<std::uint8_t>((v >> 8) & 0xff)};
    writeBytes(b, 2);
  }

  void writeU32(std::uint32_t v) {
    std::uint8_t b[4] = {
      static_cast<std::uint8_t>(v & 0xff),
      static_cast<std::uint8_t>((v >> 8) & 0xff),
      static_cast<std::uint8_t>((v >> 16) & 0xff),
      static_cast<std::uint8_t>((v >> 24) & 0xff)
    };
    writeBytes(b, 4);
  }

  void writeLenString(const std::string &s) {
    writeU32(static_cast<std::uint32_t>(s.size()));
    writeBytes(s.data(), s.size());
  }

private:
  std::string path_;
  std::FILE *f_ = nullptr;
};

} // namespace

PatchPackage PatchPackage::loadFromFile(const std::string &path) {
  FileReader r(path);

  std::array<char, 4> fileMagic{};
  r.readBytes(fileMagic.data(), fileMagic.size());
  if (fileMagic != magic) throw PatchContainerError(std::format("'{}' is not an anxiety patch package (bad magic)", path));

  std::uint16_t fileVersion = r.readU16();
  if (fileVersion != version) throw PatchContainerError(std::format("'{}' uses patch format version {}, this build only reads version {}", path, fileVersion, version));
  r.readU16(); // reserved

  PatchPackage package;

  while (!r.atEof()) {
    std::uint8_t kind = r.readU8();
    if (kind == recordManifest) {
      std::uint32_t length = r.readU32();
      package.manifestSource = r.readString(length);
    } else if (kind == recordBlob) {
      std::uint16_t nameLen = r.readU16();
      std::string name = r.readString(nameLen);
      std::uint32_t dataLen = r.readU32();
      package.blobs[name] = r.readBlob(dataLen);
    } else if (kind == recordMetadata) {
      PatchMetadata metadata;
      metadata.id = r.readLenString();
      metadata.name = r.readLenString();
      metadata.description = r.readLenString();
      metadata.version = r.readLenString();
      std::uint16_t depCount = r.readU16();
      metadata.dependencies.reserve(depCount);
      for (std::uint16_t i = 0; i < depCount; ++i) metadata.dependencies.push_back(r.readLenString());
      package.metadata = std::move(metadata);
    } else if (kind == recordFileOp) {
      auto op = static_cast<PdosFileOpKind>(r.readU8());
      std::string entryPath = r.readLenString();
      std::string blobName = r.readLenString();
      package.fileOps.push_back(PdosFileOp{op, std::move(entryPath), std::move(blobName)});
    } else {
      throw PatchContainerError(std::format("'{}' has an unknown record kind ({})", path, kind));
    }
  }

  return package;
}

void PatchPackage::saveToFile(const std::string &path) const {
  FileWriter w(path);
  w.writeBytes(magic.data(), magic.size());
  w.writeU16(version);
  w.writeU16(0); // reserved

  w.writeU8(recordManifest);
  w.writeU32(static_cast<std::uint32_t>(manifestSource.size()));
  w.writeBytes(manifestSource.data(), manifestSource.size());

  for (const auto &[name, data] : blobs) {
    w.writeU8(recordBlob);
    w.writeU16(static_cast<std::uint16_t>(name.size()));
    w.writeBytes(name.data(), name.size());
    w.writeU32(static_cast<std::uint32_t>(data.size()));
    w.writeBytes(data.data(), data.size());
  }

  if (metadata) {
    w.writeU8(recordMetadata);
    w.writeLenString(metadata->id);
    w.writeLenString(metadata->name);
    w.writeLenString(metadata->description);
    w.writeLenString(metadata->version);
    w.writeU16(static_cast<std::uint16_t>(metadata->dependencies.size()));
    for (const std::string &dep : metadata->dependencies) w.writeLenString(dep);
  }

  for (const PdosFileOp &fileOp : fileOps) {
    w.writeU8(recordFileOp);
    w.writeU8(static_cast<std::uint8_t>(fileOp.op));
    w.writeLenString(fileOp.path);
    w.writeLenString(fileOp.blobName);
  }
}

} // namespace anxiety
