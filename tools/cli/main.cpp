#include "anxiety/crypto.hpp"
#include "anxiety/firmware_image.hpp"
#include "anxiety/patch_container.hpp"
#include "anxiety/patch_vm.hpp"
#include "pdos_zip.hpp"

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

using anxiety::FirmwareImage;
using anxiety::PatchPackage;
using anxiety::PatchVm;

[[noreturn]] void fail(const std::string &message) {
  std::cerr << "error: " << message << "\n";
  std::exit(1);
}

std::uint32_t parseAddress(const std::string &text) {
  try {
    return static_cast<std::uint32_t>(std::stoul(text, nullptr, 0));
  } catch (const std::exception &) {
    fail(std::format("'{}' is not a valid address (use 0x-hex or decimal)", text));
  }
}

std::optional<std::string> takeFlag(std::vector<std::string> &args, const std::string &name) {
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args[i] == name) {
      if (i + 1 >= args.size()) fail(std::format("{} needs a value", name));
      std::string value = args[i + 1];
      args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
      return value;
    }
  }
  return std::nullopt;
}

std::vector<std::string> takeAllFlags(std::vector<std::string> &args, const std::string &name) {
  std::vector<std::string> values;
  while (auto v = takeFlag(args, name)) values.push_back(*v);
  return values;
}

std::vector<std::uint8_t> readFileBytes(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) fail(std::format("could not open '{}'", path));
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void writeFileBytes(const std::string &path, const std::vector<std::uint8_t> &bytes) {
  std::ofstream f(path, std::ios::binary);
  if (!f) fail(std::format("could not open '{}' for writing", path));
  f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

std::string readFileText(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) fail(std::format("could not open '{}'", path));
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

struct CipherInputs {
  std::vector<std::uint8_t> pdKey;
  std::string unlockKey;
};

CipherInputs takeCipherInputs(std::vector<std::string> &args) {
  std::optional<std::string> pdKeyPath = takeFlag(args, "--pdkey");
  std::optional<std::string> unlockKey = takeFlag(args, "--unlock-key");
  if (!pdKeyPath) fail("this command needs --pdkey <path>");
  if (!unlockKey) fail("this command needs --unlock-key <value>");
  return CipherInputs{readFileBytes(*pdKeyPath), *unlockKey};
}

void printUsage() {
  std::cout <<
    R"(anxiety -- a small toolkit for patching a decrypted pdfw.bin

Usage:
  anxiety inspect <firmware.bin>
  anxiety apply   <firmware.bin> <patch.anxp> -o <out.bin>
                  [--base-va 0xADDR] [--header-size 0xN] [--free-space START:END]
  anxiety pack    <manifest.lua> -o <out.anxp> [--blob name=path ...]
  anxiety unpack  <patch.anxp> -o <dir>
  anxiety decrypt <firmware.enc> -o <out.bin> --pdkey <path> --unlock-key <value>
  anxiety encrypt <firmware.bin> -o <out.enc> --pdkey <path> --unlock-key <value> --original <original.enc>

  anxiety pdos-extract <in.pdos> -o <out.bin> [--entry NAME]
                  Pulls one entry's raw bytes out of a .pdos zip (default entry: pdfw).
  anxiety pdos-replace <in.pdos> <new-entry-file> -o <out.pdos> [--entry NAME]
                  Writes a new .pdos with one entry's bytes swapped in; every
                  other entry is copied over untouched (default entry: pdfw).
  anxiety patch-pdos <in.pdos> <patch.anxp> -o <out.pdos> --pdkey <path> --unlock-key <value>
                  [--entry NAME] [--base-va 0xADDR] [--header-size 0xN] [--free-space START:END]
                  [--set-version VALUE] [--version-entry NAME]
                  Extracts pdfw from in.pdos, decrypts it, applies patch.anxp,
                  re-encrypts, and writes a new .pdos with everything else
                  copied over untouched. --set-version also overwrites the
                  "version" entry at the pdos root with VALUE, in the same
                  pass (default version entry name: version).
)";
}

int cmdInspect(std::vector<std::string> args) {
  if (args.empty()) fail("inspect needs a firmware path");
  FirmwareImage image = FirmwareImage::loadFromFile(args[0]);
  std::cout << std::format("file:        {}\n", args[0]);
  std::cout << std::format("size:        {} bytes\n", image.size());
  std::cout << std::format("base VA:     {:#010x}\n", image.baseVa());
  std::cout << std::format("header size: {:#x} bytes\n", image.headerSize());
  if (image.size() >= 8) {
    auto bytes = image.bytes();
    std::string tag(bytes.begin(), bytes.begin() + 8);
    std::cout << std::format("magic:       {}\n", tag);
  }
  return 0;
}

int cmdApply(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> baseVaStr = takeFlag(args, "--base-va");
  std::optional<std::string> headerSizeStr = takeFlag(args, "--header-size");
  std::optional<std::string> freeSpaceStr = takeFlag(args, "--free-space");

  if (args.size() < 2) fail("apply needs <firmware.bin> <patch.anxp> -o <out.bin>");
  if (!out) fail("apply needs -o <out.bin>");

  std::uint32_t baseVa = baseVaStr ? parseAddress(*baseVaStr) : FirmwareImage::defaultBaseVa;
  std::uint32_t headerSize = headerSizeStr ? parseAddress(*headerSizeStr) : FirmwareImage::defaultHeaderSize;

  FirmwareImage image = FirmwareImage::loadFromFile(args[0], baseVa, headerSize);

  if (freeSpaceStr) {
    auto colon = freeSpaceStr->find(':');
    if (colon == std::string::npos) fail("--free-space wants START:END, e.g. --free-space 0x240e8200:0x24100000");
    image.setFreeSpaceRange(parseAddress(freeSpaceStr->substr(0, colon)), parseAddress(freeSpaceStr->substr(colon + 1)));
  }

  PatchPackage package = PatchPackage::loadFromFile(args[1]);

  PatchVm vm(image, package, [](const std::string &line) { std::cout << "[patch] " << line << "\n"; });
  vm.run();

  image.saveToFile(*out);
  std::cout << std::format("wrote {} ({} bytes)\n", *out, image.size());
  return 0;
}

int cmdPack(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::vector<std::string> blobSpecs = takeAllFlags(args, "--blob");

  if (args.empty()) fail("pack needs <manifest.lua> -o <out.anxp>");
  if (!out) fail("pack needs -o <out.anxp>");

  PatchPackage package;
  package.manifestSource = readFileText(args[0]);

  for (const std::string &spec : blobSpecs) {
    auto eq = spec.find('=');
    if (eq == std::string::npos) fail(std::format("--blob wants name=path, got '{}'", spec));
    std::string name = spec.substr(0, eq);
    std::string path = spec.substr(eq + 1);
    package.blobs[name] = readFileBytes(path);
  }

  package.saveToFile(*out);
  std::cout << std::format("wrote {} (manifest: {} bytes, {} blob(s))\n", *out, package.manifestSource.size(), package.blobs.size());
  return 0;
}

int cmdUnpack(std::vector<std::string> args) {
  std::optional<std::string> outDir = takeFlag(args, "-o");
  if (!outDir) outDir = takeFlag(args, "--out");
  if (args.empty()) fail("unpack needs <patch.anxp> -o <dir>");
  if (!outDir) fail("unpack needs -o <dir>");

  PatchPackage package = PatchPackage::loadFromFile(args[0]);

  std::filesystem::create_directories(*outDir);
  std::filesystem::create_directories(*outDir + "/blobs");

  std::ofstream manifestOut(*outDir + "/manifest.lua", std::ios::binary);
  manifestOut << package.manifestSource;
  manifestOut.close();

  for (const auto &[name, data] : package.blobs) writeFileBytes(*outDir + "/blobs/" + name, data);

  std::cout << std::format("unpacked {} manifest + {} blob(s) into {}\n", 1, package.blobs.size(), *outDir);
  return 0;
}

int cmdDecrypt(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  CipherInputs cipherInputs = takeCipherInputs(args);
  if (args.empty()) fail("decrypt needs <firmware.enc> -o <out.bin> --pdkey <path> --unlock-key <value>");
  if (!out) fail("decrypt needs -o <out.bin>");

  std::vector<std::uint8_t> rawContainer = readFileBytes(args[0]);
  auto cipher = anxiety::createFirmwareCipher();
  std::vector<std::uint8_t> decrypted = cipher->decrypt(rawContainer, cipherInputs.pdKey, cipherInputs.unlockKey);
  writeFileBytes(*out, decrypted);
  std::cout << std::format("wrote {} ({} bytes)\n", *out, decrypted.size());
  return 0;
}

int cmdEncrypt(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> originalPath = takeFlag(args, "--original");
  CipherInputs cipherInputs = takeCipherInputs(args);
  if (args.empty()) fail("encrypt needs <firmware.bin> -o <out.enc> --pdkey <path> --unlock-key <value> --original <original-encrypted-container>");
  if (!out) fail("encrypt needs -o <out.enc>");
  if (!originalPath) fail("encrypt needs --original <original-encrypted-container>");

  std::vector<std::uint8_t> decryptedBody = readFileBytes(args[0]);
  std::vector<std::uint8_t> originalContainer = readFileBytes(*originalPath);
  auto cipher = anxiety::createFirmwareCipher();
  std::vector<std::uint8_t> rawContainer = cipher->encrypt(decryptedBody, originalContainer, cipherInputs.pdKey, cipherInputs.unlockKey);
  writeFileBytes(*out, rawContainer);
  std::cout << std::format("wrote {} ({} bytes)\n", *out, rawContainer.size());
  return 0;
}

int cmdPdosExtract(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> entry = takeFlag(args, "--entry");
  if (args.empty()) fail("pdos-extract needs <in.pdos> -o <out.bin>");
  if (!out) fail("pdos-extract needs -o <out.bin>");

  std::string entryName = entry.value_or("pdfw");
  auto data = anxietycli::readZipEntry(args[0], entryName);
  if (!data) fail(std::format("'{}' has no entry named '{}'", args[0], entryName));

  writeFileBytes(*out, *data);
  std::cout << std::format("wrote {} ({} bytes, from '{}' in {})\n", *out, data->size(), entryName, args[0]);
  return 0;
}

int cmdPdosReplace(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> entry = takeFlag(args, "--entry");
  if (args.size() < 2) fail("pdos-replace needs <in.pdos> <new-entry-file> -o <out.pdos>");
  if (!out) fail("pdos-replace needs -o <out.pdos>");

  std::string entryName = entry.value_or("pdfw");
  std::vector<std::uint8_t> newData = readFileBytes(args[1]);
  anxietycli::replaceZipEntry(args[0], *out, entryName, newData);
  std::cout << std::format("wrote {} (replaced '{}' with {} bytes)\n", *out, entryName, newData.size());
  return 0;
}

int cmdPatchPdos(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> entry = takeFlag(args, "--entry");
  std::optional<std::string> baseVaStr = takeFlag(args, "--base-va");
  std::optional<std::string> headerSizeStr = takeFlag(args, "--header-size");
  std::optional<std::string> freeSpaceStr = takeFlag(args, "--free-space");
  std::optional<std::string> setVersion = takeFlag(args, "--set-version");
  std::optional<std::string> versionEntry = takeFlag(args, "--version-entry");
  CipherInputs cipherInputs = takeCipherInputs(args);

  if (args.size() < 2) fail("patch-pdos needs <in.pdos> <patch.anxp> -o <out.pdos> --pdkey <path> --unlock-key <value>");
  if (!out) fail("patch-pdos needs -o <out.pdos>");

  std::string entryName = entry.value_or("pdfw");

  auto rawContainer = anxietycli::readZipEntry(args[0], entryName);
  if (!rawContainer) fail(std::format("'{}' has no entry named '{}'", args[0], entryName));

  auto cipher = anxiety::createFirmwareCipher();
  std::vector<std::uint8_t> decryptedBytes = cipher->decrypt(*rawContainer, cipherInputs.pdKey, cipherInputs.unlockKey);

  std::uint32_t baseVa = baseVaStr ? parseAddress(*baseVaStr) : FirmwareImage::defaultBaseVa;
  std::uint32_t headerSize = headerSizeStr ? parseAddress(*headerSizeStr) : FirmwareImage::defaultHeaderSize;
  FirmwareImage image(std::move(decryptedBytes), baseVa, headerSize);

  if (freeSpaceStr) {
    auto colon = freeSpaceStr->find(':');
    if (colon == std::string::npos) fail("--free-space wants START:END, e.g. --free-space 0x240e8200:0x24100000");
    image.setFreeSpaceRange(parseAddress(freeSpaceStr->substr(0, colon)), parseAddress(freeSpaceStr->substr(colon + 1)));
  }

  PatchPackage package = PatchPackage::loadFromFile(args[1]);
  PatchVm vm(image, package, [](const std::string &line) { std::cout << "[patch] " << line << "\n"; });
  vm.run();

  std::vector<std::uint8_t> reEncrypted = cipher->encrypt(image.bytes(), *rawContainer, cipherInputs.pdKey, cipherInputs.unlockKey);

  std::map<std::string, std::vector<std::uint8_t>> replacements = {{entryName, reEncrypted}};
  if (setVersion) {
    std::string versionEntryName = versionEntry.value_or("version");
    replacements[versionEntryName] = std::vector<std::uint8_t>(setVersion->begin(), setVersion->end());
  }

  anxietycli::replaceZipEntries(args[0], *out, replacements);
  std::cout << std::format("wrote {} ({} byte '{}' entry, from a {} byte decrypted image", *out, reEncrypted.size(), entryName, image.size());
  if (setVersion) std::cout << std::format(", version set to '{}'", *setVersion);
  std::cout << ")\n";
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  if (args.empty()) {
    printUsage();
    return 1;
  }

  std::string command = args[0];
  args.erase(args.begin());

  try {
    if (command == "inspect") return cmdInspect(args);
    if (command == "apply") return cmdApply(args);
    if (command == "pack") return cmdPack(args);
    if (command == "unpack") return cmdUnpack(args);
    if (command == "decrypt") return cmdDecrypt(args);
    if (command == "encrypt") return cmdEncrypt(args);
    if (command == "pdos-extract") return cmdPdosExtract(args);
    if (command == "pdos-replace") return cmdPdosReplace(args);
    if (command == "patch-pdos") return cmdPatchPdos(args);
    if (command == "help" || command == "--help" || command == "-h") {
      printUsage();
      return 0;
    }
    fail(std::format("unknown command '{}' (try 'anxiety help')", command));
  } catch (const anxiety::NotImplementedError &e) {
    fail(e.what());
  } catch (const std::exception &e) {
    fail(e.what());
  }
  return 0;
}
