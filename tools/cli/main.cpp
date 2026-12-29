#include "anxiety/crypto.hpp"
#include "anxiety/firmware_image.hpp"
#include "anxiety/patch_container.hpp"
#include "anxiety/patch_vm.hpp"
#include "anxiety/runtime_helpers.hpp"
#include "anxiety/symbol_db.hpp"
#include "pdos_zip.hpp"

#include <toml++/toml.hpp>

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace {

using anxiety::FirmwareImage;
using anxiety::PatchMetadata;
using anxiety::PatchPackage;
using anxiety::PatchVm;
using anxiety::PdosFileOp;
using anxiety::PdosFileOpKind;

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

bool takeBoolFlag(std::vector<std::string> &args, const std::string &name) {
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args[i] == name) {
      args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
      return true;
    }
  }
  return false;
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

struct SubprocessResult {
  int exitCode;
  std::string output;
};

SubprocessResult runSubprocess(const std::vector<std::string> &argv) {
  int pipefd[2];
  if (pipe(pipefd) != 0) fail("pipe() failed");

  pid_t pid = fork();
  if (pid < 0) fail("fork() failed");

  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);

    std::vector<char *> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto &s : argv) cargv.push_back(const_cast<char *>(s.c_str()));
    cargv.push_back(nullptr);

    execvp(cargv[0], cargv.data());
    _exit(127);
  }

  close(pipefd[1]);
  std::string output;
  char buf[4096];
  ssize_t n;
  while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, static_cast<std::size_t>(n));
  close(pipefd[0]);

  int status = 0;
  waitpid(pid, &status, 0);
  int exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return {exitCode, output};
}

constexpr const char *kCompiledModuleLinkerScript = R"(
SECTIONS {
  . = 0x0;
  .text : { *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.comment) *(.ARM.attributes) *(.note*) }
}
)";

struct SectionInfo {
  std::uint64_t size;
  std::uint64_t vma;
};

std::map<std::string, SectionInfo> parseSectionInfo(const std::string &objdumpHeadersOutput) {
  static const std::regex sectionLine(R"(^\s*\d+\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s)");
  std::map<std::string, SectionInfo> sections;
  std::istringstream lines(objdumpHeadersOutput);
  std::string line;
  while (std::getline(lines, line)) {
    std::smatch m;
    if (!std::regex_search(line, m, sectionLine)) continue;
    sections[m[1].str()] = SectionInfo{std::stoull(m[2].str(), nullptr, 16), std::stoull(m[3].str(), nullptr, 16)};
  }
  return sections;
}

void checkNoInitializedDataSection(const std::map<std::string, SectionInfo> &sections, const std::string &modulePath) {
  auto it = sections.find(".data");
  if (it != sections.end() && it->second.size != 0) {
    fail(
      std::format(
        "compiled module has a non-zero-initialized global/static ('.data' is {} byte(s) in {}) -- globals and "
        "statics are supported only without an initializer (plain 'static int x;', not 'static int x = 5;'), "
        "since a patched module has no startup step to copy initial values into RAM before it first runs",
        it->second.size,
        modulePath
      )
    );
  }
}

std::string insertLtorgBeforeFunctions(const std::string &asmText) {
  static const std::regex thumbFuncDirective(R"(^\s*\.thumb_func\s*$)");
  std::ostringstream out;
  std::istringstream lines(asmText);
  std::string line;
  while (std::getline(lines, line)) {
    if (std::regex_match(line, thumbFuncDirective)) out << ".ltorg\n";
    out << line << "\n";
  }
  return out.str();
}

struct Relocation {
  std::string section;
  std::uint64_t sectionOffset;
  std::string type;
  std::string symbol;
};

std::vector<Relocation> parseRelocations(const std::string &objdumpRelocOutput) {
  static const std::regex sectionHeader(R"(^RELOCATION RECORDS FOR \[(\S+)\]:)");
  static const std::regex relocLine(R"(^([0-9a-fA-F]+)\s+(\S+)\s+(\S+)\s*$)");
  std::vector<Relocation> relocations;
  std::string currentSection;
  std::istringstream lines(objdumpRelocOutput);
  std::string line;
  while (std::getline(lines, line)) {
    std::smatch m;
    if (std::regex_search(line, m, sectionHeader)) {
      currentSection = m[1].str();
      continue;
    }
    if (currentSection.empty()) continue;
    if (!std::regex_search(line, m, relocLine)) continue;
    std::string valueField = m[3].str();
    std::string symbol = valueField;
    auto plus = valueField.find_last_of("+-");
    if (plus != std::string::npos && plus != 0) {
      symbol = valueField.substr(0, plus);
      std::string addendStr = valueField.substr(plus);
      long addend = std::strtol(addendStr.c_str(), nullptr, 0);
      if (addend != 0) {
        fail(
          std::format(
            "relocation against '{}' has a non-zero addend ({}) -- FW_ADDR/FW_CALL references must be plain, "
            "unoffset symbol loads",
            symbol,
            addendStr
          )
        );
      }
    }
    relocations.push_back(Relocation{currentSection, std::stoull(m[1].str(), nullptr, 16), m[2].str(), symbol});
  }
  return relocations;
}

std::map<std::string, std::uint32_t> readGlobalFunctionSymbols(const std::string &nmOutput) {
  std::map<std::string, std::uint32_t> symbols;
  std::istringstream lines(nmOutput);
  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream parts(line);
    std::string addrStr, type, name;
    if (!(parts >> addrStr >> type >> name)) continue;
    if (type != "T") continue;
    symbols[name] = static_cast<std::uint32_t>(std::stoul(addrStr, nullptr, 16));
  }
  return symbols;
}

struct TomlTable {
  std::map<std::string, std::string> strings;
  std::map<std::string, std::vector<std::string>> arrays;

  std::string requireString(const std::string &key, const std::string &context) const {
    auto it = strings.find(key);
    if (it == strings.end()) fail(std::format("{}: missing required key '{}'", context, key));
    return it->second;
  }

  std::string getString(const std::string &key, const std::string &fallback) const {
    auto it = strings.find(key);
    return it != strings.end() ? it->second : fallback;
  }

  std::vector<std::string> getArray(const std::string &key) const {
    auto it = arrays.find(key);
    return it != arrays.end() ? it->second : std::vector<std::string>{};
  }
};

struct TomlDocument {
  TomlTable patch;
  std::vector<TomlTable> blobs;
  std::vector<TomlTable> cFiles;
  std::vector<TomlTable> files;
};

TomlTable tomlTableFrom(const toml::table &table, const std::string &path, const std::string &context) {
  TomlTable out;
  for (auto &&[key, node] : table) {
    std::string name(key.str());
    if (auto s = node.value<std::string>()) {
      out.strings[name] = *s;
      continue;
    }
    if (const toml::array *arr = node.as_array()) {
      std::vector<std::string> items;
      for (auto &&elem : *arr) {
        auto s = elem.value<std::string>();
        if (!s) fail(std::format("{}: [{}] array key '{}' must contain only strings", path, context, name));
        items.push_back(*s);
      }
      out.arrays[name] = std::move(items);
      continue;
    }
    fail(std::format("{}: [{}] key '{}' must be a string or an array of strings", path, context, name));
  }
  return out;
}

TomlDocument parseAnxietyToml(const std::string &path) {
  toml::table root;
  try {
    root = toml::parse_file(path);
  } catch (const toml::parse_error &e) {
    fail(std::format("{}: {}", path, e.description()));
  }

  TomlDocument doc;
  const toml::table *patch = root["patch"].as_table();
  if (!patch) fail(std::format("{}: missing required [patch] section", path));
  doc.patch = tomlTableFrom(*patch, path, "patch");

  if (const toml::array *blobs = root["blobs"].as_array()) {
    for (auto &&elem : *blobs) {
      const toml::table *t = elem.as_table();
      if (!t) fail(std::format("{}: [[blobs]] entries must be tables", path));
      doc.blobs.push_back(tomlTableFrom(*t, path, "blobs"));
    }
  }
  if (const toml::array *cFiles = root["c_files"].as_array()) {
    for (auto &&elem : *cFiles) {
      const toml::table *t = elem.as_table();
      if (!t) fail(std::format("{}: [[c_files]] entries must be tables", path));
      doc.cFiles.push_back(tomlTableFrom(*t, path, "c_files"));
    }
  }
  if (const toml::array *files = root["files"].as_array()) {
    for (auto &&elem : *files) {
      const toml::table *t = elem.as_table();
      if (!t) fail(std::format("{}: [[files]] entries must be tables", path));
      doc.files.push_back(tomlTableFrom(*t, path, "files"));
    }
  }
  return doc;
}

struct CipherInputs {
  std::vector<std::uint8_t> pdKey;
  std::string unlockKey;
};

std::optional<CipherInputs> takeOptionalCipherInputs(std::vector<std::string> &args) {
  std::optional<std::string> pdKeyPath = takeFlag(args, "--pdkey");
  std::optional<std::string> unlockKey = takeFlag(args, "--unlock-key");
  if (!pdKeyPath && !unlockKey) return std::nullopt;
  if (!pdKeyPath) fail("this command needs --pdkey <path>");
  if (!unlockKey) fail("this command needs --unlock-key <value>");
  return CipherInputs{readFileBytes(*pdKeyPath), *unlockKey};
}

CipherInputs takeCipherInputs(std::vector<std::string> &args) {
  std::optional<CipherInputs> inputs = takeOptionalCipherInputs(args);
  if (!inputs) fail("this command needs --pdkey <path> and --unlock-key <value>");
  return *inputs;
}

struct CompiledModule {
  std::vector<std::uint8_t> blobBytes;
  std::string symbolsLuaSource;
  std::size_t exportCount;
  std::size_t importCount;
};

CompiledModule compileCModule(
  const std::vector<std::string> &sources, const std::string &prefix, const std::vector<std::string> &defines, const std::vector<std::string> &includeDirs, bool keepBuildDir
) {
  namespace fs = std::filesystem;
  fs::path buildDir = fs::temp_directory_path() / std::format("anxiety-compile-c-{}-{}", static_cast<long>(::getpid()), static_cast<long>(std::time(nullptr)));
  fs::create_directories(buildDir);

  std::vector<std::string> objFiles;
  for (std::size_t i = 0; i < sources.size(); ++i) {
    fs::path objPath = buildDir / std::format("mod{}.o", i);
    fs::path asmPath = buildDir / std::format("mod{}.s", i);
    std::vector<std::string> gccArgs = {
      prefix + "gcc",
      "-S",
      "-ffreestanding",
      "-fno-pic",
      "-fno-common",
      "-mthumb",
      "-march=armv7e-m",
      "-mfloat-abi=hard",
      "-mfpu=fpv5-sp-d16",
      "-Os",
      "-Wall",
      "-Wextra",
      "-Werror",
      "-o",
      asmPath.string(),
      sources[i],
    };
    for (const auto &d : defines) gccArgs.push_back("-D" + d);
    for (const auto &d : includeDirs) gccArgs.push_back("-I" + d);

    SubprocessResult res = runSubprocess(gccArgs);
    if (res.exitCode != 0) {
      fail(std::format("compiling '{}' failed (is '{}gcc' installed and on PATH? e.g. 'brew install gcc-arm-embedded'):\n{}", sources[i], prefix, res.output));
    }

    std::string asmText = insertLtorgBeforeFunctions(readFileText(asmPath.string()));
    {
      std::ofstream asmOut(asmPath, std::ios::binary);
      asmOut << asmText;
    }

    std::vector<std::string> asArgs = {
      prefix + "gcc",
      "-c",
      "-mthumb",
      "-march=armv7e-m",
      "-mfloat-abi=hard",
      "-mfpu=fpv5-sp-d16",
      "-o",
      objPath.string(),
      asmPath.string(),
    };
    SubprocessResult asRes = runSubprocess(asArgs);
    if (asRes.exitCode != 0) {
      fail(std::format("assembling '{}' failed:\n{}", sources[i], asRes.output));
    }
    objFiles.push_back(objPath.string());
  }

  fs::path ldScriptPath = buildDir / "module.ld";
  {
    std::ofstream ldScript(ldScriptPath, std::ios::binary);
    ldScript << kCompiledModuleLinkerScript;
  }

  fs::path linkedPath = buildDir / "module.elf";
  std::vector<std::string> ldArgs = {
    prefix + "ld",
    "-o",
    linkedPath.string(),
    "-T",
    ldScriptPath.string(),
    "--no-warn-rwx-segments",
    "--unresolved-symbols=ignore-all",
    "--emit-relocs",
  };
  for (const std::string &name : anxiety::knownRuntimeHelperNames()) ldArgs.push_back(std::format("--defsym={}=1", name));
  for (const auto &o : objFiles) ldArgs.push_back(o);
  SubprocessResult linkRes = runSubprocess(ldArgs);
  if (linkRes.exitCode != 0) fail(std::format("linking compiled module failed:\n{}", linkRes.output));

  SubprocessResult headersRes = runSubprocess({prefix + "objdump", "-h", linkedPath.string()});
  if (headersRes.exitCode != 0) fail(std::format("reading section headers failed:\n{}", headersRes.output));
  std::map<std::string, SectionInfo> sections = parseSectionInfo(headersRes.output);
  checkNoInitializedDataSection(sections, linkedPath.string());

  fs::path extractedPath = buildDir / "module.bin";
  SubprocessResult extractRes = runSubprocess({prefix + "objcopy", "-O", "binary", "-j", ".text", "-j", ".rodata", linkedPath.string(), extractedPath.string()});
  if (extractRes.exitCode != 0) fail(std::format("extracting flat binary failed:\n{}", extractRes.output));

  std::vector<std::uint8_t> blobBytes = readFileBytes(extractedPath.string());

  SubprocessResult nmRes = runSubprocess({prefix + "nm", linkedPath.string()});
  if (nmRes.exitCode != 0) fail(std::format("reading symbols failed:\n{}", nmRes.output));
  std::map<std::string, std::uint32_t> exports = readGlobalFunctionSymbols(nmRes.output);

  SubprocessResult relocRes = runSubprocess({prefix + "objdump", "-r", linkedPath.string()});
  if (relocRes.exitCode != 0) fail(std::format("reading relocations failed:\n{}", relocRes.output));
  std::vector<Relocation> relocations = parseRelocations(relocRes.output);

  std::map<std::string, std::uint64_t> sectionBlobBase;
  for (const char *name : {".text", ".rodata"}) {
    if (sections.count(name)) sectionBlobBase[name] = sections.at(name).vma;
  }

  auto readBlobWord = [&](std::uint64_t offset) -> std::uint32_t {
    if (offset + 4 > blobBytes.size()) fail(std::format("relocation at blob offset {:#x} runs past the end of the compiled module", offset));
    return static_cast<std::uint32_t>(blobBytes[offset]) | (static_cast<std::uint32_t>(blobBytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(blobBytes[offset + 2]) << 16) | (static_cast<std::uint32_t>(blobBytes[offset + 3]) << 24);
  };

  std::uint64_t bssSize = sections.count(".bss") ? sections.at(".bss").size : 0;
  std::uint64_t bssVma = sections.count(".bss") ? sections.at(".bss").vma : 0;

  std::ostringstream symbolsLua;
  symbolsLua << "return {\n  exports = {\n";
  for (const auto &[name, offset] : exports) symbolsLua << std::format("    {} = {:#x},\n", name, offset);
  symbolsLua << std::format("  }},\n  bss_size = {:#x},\n  imports = {{\n", bssSize);
  std::size_t importCount = 0;
  std::ostringstream selfRefsLua;
  std::ostringstream bssRefsLua;
  for (const Relocation &r : relocations) {
    bool isCall = r.type == "R_ARM_THM_CALL";
    if (!isCall && r.type != "R_ARM_ABS32") {
      fail(
        std::format(
          "unsupported relocation type '{}' against '{}' in section {} -- only FW_ADDR/FW_PTR/FW_CALL-style "
          "plain address loads (R_ARM_ABS32) and ordinary C calls to external routines (R_ARM_THM_CALL, e.g. "
          "the __aeabi_* soft-double helpers behind double arithmetic) are supported",
          r.type,
          r.symbol,
          r.section
        )
      );
    }
    if (!sectionBlobBase.count(r.section)) {
      fail(std::format("relocation against '{}' is in unexpected section '{}'", r.symbol, r.section));
    }
    std::uint64_t blobOffset = sectionBlobBase.at(r.section) + r.sectionOffset;

    if (r.symbol == ".text" || r.symbol == ".rodata") {
      if (isCall) continue;

      std::uint32_t targetVma = readBlobWord(blobOffset);
      selfRefsLua << std::format("    {{ offset = {:#x}, target = {:#x} }},\n", blobOffset, targetVma);
    } else if (r.symbol == ".bss") {
      if (isCall) fail(std::format("relocation against '.bss' in {} can't be a call", linkedPath.string()));
      std::uint32_t targetVma = readBlobWord(blobOffset);
      if (targetVma < bssVma || targetVma - bssVma > bssSize) {
        fail(std::format("'.bss'-relative relocation at blob offset {:#x} targets {:#x}, outside .bss ({:#x}..{:#x})", blobOffset, targetVma, bssVma, bssVma + bssSize));
      }
      bssRefsLua << std::format("    {{ offset = {:#x}, bss_offset = {:#x} }},\n", blobOffset, targetVma - bssVma);
    } else if (r.symbol == ".data") {
      fail(std::format("relocation against '.data' in {} -- initialized globals/statics aren't supported", linkedPath.string()));
    } else if (isCall) {
      symbolsLua << std::format("    {{ symbol = \"{}\", offset = {:#x}, kind = \"call\" }},\n", r.symbol, blobOffset);
      ++importCount;
    } else {
      symbolsLua << std::format("    {{ symbol = \"{}\", offset = {:#x} }},\n", r.symbol, blobOffset);
      ++importCount;
    }
  }
  symbolsLua << "  },\n  self_refs = {\n" << selfRefsLua.str() << "  },\n  bss_refs = {\n" << bssRefsLua.str() << "  },\n}\n";

  if (!keepBuildDir) {
    std::error_code ec;
    fs::remove_all(buildDir, ec);
  }

  return CompiledModule{std::move(blobBytes), symbolsLua.str(), exports.size(), importCount};
}

int cmdBuild(std::vector<std::string> args) {
  std::optional<std::string> out = takeFlag(args, "-o");
  if (!out) out = takeFlag(args, "--out");
  std::optional<std::string> prefixOpt = takeFlag(args, "--toolchain-prefix");
  bool keepBuildDir = takeBoolFlag(args, "--keep-build-dir");

  namespace fs = std::filesystem;
  fs::path tomlPath = args.empty() ? fs::path(".") : fs::path(args[0]);
  if (fs::is_directory(tomlPath)) tomlPath /= "anxiety.toml";
  fs::path baseDir = tomlPath.parent_path();
  if (baseDir.empty()) baseDir = ".";
  std::string tomlPathStr = tomlPath.string();

  TomlDocument doc = parseAnxietyToml(tomlPathStr);

  std::string id = doc.patch.requireString("id", tomlPathStr);
  std::string name = doc.patch.requireString("name", tomlPathStr);
  std::string description = doc.patch.getString("description", "");
  std::string version = doc.patch.requireString("version", tomlPathStr);
  std::vector<std::string> dependencies = doc.patch.getArray("dependencies");
  std::optional<std::string> manifestKey = doc.patch.strings.count("manifest") ? std::optional(doc.patch.strings.at("manifest")) : std::nullopt;

  std::string prefix = prefixOpt.value_or("arm-none-eabi-");

  PatchPackage package;

  fs::path manifestPath = baseDir / manifestKey.value_or("manifest.lua");
  if (manifestKey || fs::exists(manifestPath)) package.manifestSource = readFileText(manifestPath.string());

  for (const TomlTable &cf : doc.cFiles) {
    std::vector<std::string> sources = cf.getArray("sources");
    if (sources.empty()) fail(std::format("{}: a [[c_files]] entry needs a non-empty 'sources' array", tomlPathStr));
    std::string outBin = cf.requireString("out", tomlPathStr);
    std::string outSymbols = cf.requireString("symbols", tomlPathStr);
    std::vector<std::string> includeDirs = cf.getArray("include_dirs");
    std::vector<std::string> defines = cf.getArray("defines");

    std::vector<std::string> absSources;
    for (const std::string &s : sources) absSources.push_back((baseDir / s).string());
    std::vector<std::string> absIncludeDirs;
    for (const std::string &d : includeDirs) absIncludeDirs.push_back((baseDir / d).string());

    CompiledModule module = compileCModule(absSources, prefix, defines, absIncludeDirs, keepBuildDir);
    std::cout
      << std::format("compiled {} ({} bytes), {} export(s), {} import(s) -> {}\n", outBin, module.blobBytes.size(), module.exportCount, module.importCount, outSymbols);

    package.blobs[outBin] = std::move(module.blobBytes);
    package.blobs[outSymbols] = std::vector<std::uint8_t>(module.symbolsLuaSource.begin(), module.symbolsLuaSource.end());
  }

  for (const TomlTable &b : doc.blobs) {
    std::string blobName = b.requireString("name", tomlPathStr);
    std::string blobPath = b.requireString("path", tomlPathStr);
    package.blobs[blobName] = readFileBytes((baseDir / blobPath).string());
  }

  for (const TomlTable &f : doc.files) {
    std::string opStr = f.requireString("op", tomlPathStr);
    std::string entryPath = f.requireString("path", tomlPathStr);
    anxiety::PdosFileOpKind op;
    if (opStr == "add") op = anxiety::PdosFileOpKind::Add;
    else if (opStr == "remove") op = anxiety::PdosFileOpKind::Remove;
    else if (opStr == "replace") op = anxiety::PdosFileOpKind::Replace;
    else fail(std::format("{}: [[files]] entry for '{}' has unknown op '{}' (want add/remove/replace)", tomlPathStr, entryPath, opStr));

    std::string blobName;
    if (op != anxiety::PdosFileOpKind::Remove) {
      std::string source = f.requireString("source", tomlPathStr);
      blobName = entryPath;
      package.blobs[blobName] = readFileBytes((baseDir / source).string());
    }
    package.fileOps.push_back(anxiety::PdosFileOp{op, entryPath, blobName});
  }

  PatchMetadata metadata;
  metadata.id = id;
  metadata.name = name;
  metadata.description = description;
  metadata.version = version;
  metadata.dependencies = dependencies;
  package.metadata = std::move(metadata);

  fs::path outPath = out ? fs::path(*out) : (baseDir / (id + ".anxp"));
  package.saveToFile(outPath.string());

  std::cout << std::format(
    "wrote {} (id={}, version={}, manifest: {} bytes, {} blob(s), {} file op(s), {} dependenc{})\n",
    outPath.string(),
    id,
    version,
    package.manifestSource.size(),
    package.blobs.size(),
    package.fileOps.size(),
    dependencies.size(),
    dependencies.size() == 1 ? "y" : "ies"
  );
  return 0;
}

void printUsage() {
  std::cout <<
    R"(anxiety -- a small toolkit for patching a decrypted pdfw.bin

Usage:
  anxiety inspect <firmware.bin>
  anxiety apply   <firmware.bin> <patch.anxp> -o <out.bin>
                  [--base-va 0xADDR] [--header-size 0xN] [--free-space START:END]
                  [--symbols <symbols.db>]
                  Low-level/debug: applies a patch's manifest straight to a bare
                  decrypted firmware dump, with no .pdos and no crypto involved.
                  A patch's [[files]] entries (see below) are not applied by
                  this command, since there's no pdos here for them to target.
  anxiety unpack  <patch.anxp> -o <dir>
  anxiety decrypt <firmware.enc> -o <out.bin> --pdkey <path> --unlock-key <value>
  anxiety encrypt <firmware.bin> -o <out.enc> --pdkey <path> --unlock-key <value> --original <original.enc>

  anxiety build [path to anxiety.toml, or its directory] [-o <out.anxp>]
                  [--toolchain-prefix arm-none-eabi-] [--keep-build-dir]
                  Builds a whole patch from one anxiety.toml: compiles every
                  [[c_files]] entry (same as compile-c, run once per entry),
                  packs those blobs plus every [[blobs]] entry and the manifest
                  into one .anxp, and embeds the [patch] section (id/name/
                  description/version/dependencies) as a Metadata record.

  anxiety pdos-extract <in.pdos> -o <out.bin> [--entry NAME]
                  Pulls one entry's raw bytes out of a .pdos zip (default entry: pdfw).
  anxiety pdos-replace <in.pdos> <new-entry-file> -o <out.pdos> [--entry NAME]
                  Writes a new .pdos with one entry's bytes swapped in; every
                  other entry is copied over untouched (default entry: pdfw).
  anxiety patch-pdos <in.pdos> <patch.anxp> -o <out.pdos>
                  [--pdkey <path> --unlock-key <value>] [--entry NAME]
                  [--base-va 0xADDR] [--header-size 0xN] [--free-space START:END]
                  [--set-version VALUE] [--version-entry NAME] [--symbols <symbols.db>]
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
  std::optional<std::string> symbolsDbPath = takeFlag(args, "--symbols");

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

  std::optional<std::map<std::string, std::uint32_t>> symbols;
  if (symbolsDbPath) symbols = anxiety::loadSymbolDb(*symbolsDbPath);

  PatchPackage package = PatchPackage::loadFromFile(args[1]);

  PatchVm vm(image, package, [](const std::string &line) { std::cout << "[patch] " << line << "\n"; }, symbols ? &*symbols : nullptr);
  vm.run();

  image.saveToFile(*out);
  std::cout << std::format("wrote {} ({} bytes)\n", *out, image.size());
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

  for (const auto &[name, data] : package.blobs) {
    std::filesystem::path blobPath = std::filesystem::path(*outDir) / "blobs" / name;
    std::filesystem::create_directories(blobPath.parent_path());
    writeFileBytes(blobPath.string(), data);
  }

  if (!package.fileOps.empty()) {
    std::ofstream fileOpsOut(*outDir + "/file_ops.txt", std::ios::binary);
    for (const PdosFileOp &op : package.fileOps) {
      const char *opName = op.op == anxiety::PdosFileOpKind::Add ? "add" : op.op == anxiety::PdosFileOpKind::Remove ? "remove" : "replace";
      fileOpsOut << std::format("{} {}\n", opName, op.path);
    }
  }

  std::cout << std::format("unpacked {} manifest + {} blob(s) + {} file op(s) into {}\n", 1, package.blobs.size(), package.fileOps.size(), *outDir);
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
  std::optional<std::string> symbolsDbPath = takeFlag(args, "--symbols");
  std::optional<CipherInputs> cipherInputs = takeOptionalCipherInputs(args);

  if (args.size() < 2) fail("patch-pdos needs <in.pdos> <patch.anxp> -o <out.pdos>");
  if (!out) fail("patch-pdos needs -o <out.pdos>");

  std::string entryName = entry.value_or("pdfw");
  PatchPackage package = PatchPackage::loadFromFile(args[1]);
  bool touchesFirmware = !package.manifestSource.empty();

  std::vector<anxietycli::PdosEdit> edits;

  if (touchesFirmware) {
    if (!cipherInputs) fail("this patch has a firmware manifest, so patch-pdos needs --pdkey <path> and --unlock-key <value>");

    auto rawContainer = anxietycli::readZipEntry(args[0], entryName);
    if (!rawContainer) fail(std::format("'{}' has no entry named '{}'", args[0], entryName));

    auto cipher = anxiety::createFirmwareCipher();
    std::vector<std::uint8_t> decryptedBytes = cipher->decrypt(*rawContainer, cipherInputs->pdKey, cipherInputs->unlockKey);

    std::uint32_t baseVa = baseVaStr ? parseAddress(*baseVaStr) : FirmwareImage::defaultBaseVa;
    std::uint32_t headerSize = headerSizeStr ? parseAddress(*headerSizeStr) : FirmwareImage::defaultHeaderSize;
    FirmwareImage image(std::move(decryptedBytes), baseVa, headerSize);

    if (freeSpaceStr) {
      auto colon = freeSpaceStr->find(':');
      if (colon == std::string::npos) fail("--free-space wants START:END, e.g. --free-space 0x240e8200:0x24100000");
      image.setFreeSpaceRange(parseAddress(freeSpaceStr->substr(0, colon)), parseAddress(freeSpaceStr->substr(colon + 1)));
    }

    std::optional<std::map<std::string, std::uint32_t>> symbols;
    if (symbolsDbPath) symbols = anxiety::loadSymbolDb(*symbolsDbPath);

    PatchVm vm(image, package, [](const std::string &line) { std::cout << "[patch] " << line << "\n"; }, symbols ? &*symbols : nullptr);
    vm.run();

    std::vector<std::uint8_t> reEncrypted = cipher->encrypt(image.bytes(), *rawContainer, cipherInputs->pdKey, cipherInputs->unlockKey);
    std::cout << std::format("patched '{}' ({} byte decrypted image)\n", entryName, image.size());
    edits.push_back(anxietycli::PdosEdit{anxietycli::PdosEdit::Op::Replace, entryName, std::move(reEncrypted)});
  }

  for (const PdosFileOp &fileOp : package.fileOps) {
    anxietycli::PdosEdit::Op op = fileOp.op == PdosFileOpKind::Add       ? anxietycli::PdosEdit::Op::Add
                                   : fileOp.op == PdosFileOpKind::Remove ? anxietycli::PdosEdit::Op::Remove
                                                                         : anxietycli::PdosEdit::Op::Replace;
    std::vector<std::uint8_t> data;
    if (op != anxietycli::PdosEdit::Op::Remove) {
      auto it = package.blobs.find(fileOp.blobName);
      if (it == package.blobs.end()) fail(std::format("patch '{}' has a [[files]] entry for '{}' with no matching blob '{}'", args[1], fileOp.path, fileOp.blobName));
      data = it->second;
    }
    edits.push_back(anxietycli::PdosEdit{op, fileOp.path, std::move(data)});
  }

  if (setVersion) {
    std::string versionEntryName = versionEntry.value_or("version");
    edits.push_back(anxietycli::PdosEdit{anxietycli::PdosEdit::Op::Replace, versionEntryName, std::vector<std::uint8_t>(setVersion->begin(), setVersion->end())});
  }

  anxietycli::applyPdosEdits(args[0], *out, edits);
  std::cout << std::format("wrote {} ({} file op(s) applied", *out, edits.size());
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
    if (command == "build") return cmdBuild(args);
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
