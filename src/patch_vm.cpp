#include "anxiety/patch_vm.hpp"

#include "anxiety/instruction_pattern.hpp"
#include "anxiety/pattern.hpp"
#include "anxiety/runtime_helpers.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <array>
#include <format>
#include <map>

namespace anxiety {

namespace {

constexpr const char *contextRegistryKey = "anxiety_patch_vm_context";

struct ApiContext {
  FirmwareImage *image;
  const PatchPackage *package;
  std::function<void(const std::string &)> *logFn;
  Disassembler *disassembler;
  Assembler *assembler;
  std::optional<PatchRegistry> *registry;
  const std::map<std::string, std::uint32_t> *symbols;
};

void pushVaArray(lua_State *L, const std::vector<std::uint32_t> &vas) {
  lua_createtable(L, static_cast<int>(vas.size()), 0);
  for (std::size_t i = 0; i < vas.size(); ++i) {
    lua_pushinteger(L, vas[i]);
    lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
  }
}

ApiContext &getContext(lua_State *L) {
  lua_getfield(L, LUA_REGISTRYINDEX, contextRegistryKey);
  auto *ctx = static_cast<ApiContext *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return *ctx;
}

std::uint32_t checkVa(lua_State *L, int arg) { return static_cast<std::uint32_t>(luaL_checkinteger(L, arg)); }

template <typename Fn> int guarded(lua_State *L, Fn &&fn) {
  try {
    return fn();
  } catch (const std::exception &e) {
    return luaL_error(L, "%s", e.what());
  }
}

int luaReadU8(lua_State *L) {
  return guarded(L, [&] {
    lua_pushinteger(L, getContext(L).image->readU8(checkVa(L, 1)));
    return 1;
  });
}

int luaReadU16(lua_State *L) {
  return guarded(L, [&] {
    lua_pushinteger(L, getContext(L).image->readU16(checkVa(L, 1)));
    return 1;
  });
}

int luaReadU32(lua_State *L) {
  return guarded(L, [&] {
    lua_pushinteger(L, getContext(L).image->readU32(checkVa(L, 1)));
    return 1;
  });
}

int luaReadBytes(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    auto length = static_cast<std::size_t>(luaL_checkinteger(L, 2));
    std::vector<std::uint8_t> bytes = getContext(L).image->readBytes(va, length);
    lua_pushlstring(L, reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return 1;
  });
}

int luaReadCString(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    std::size_t maxLength = lua_isnoneornil(L, 2) ? 4096 : static_cast<std::size_t>(luaL_checkinteger(L, 2));
    std::string s = getContext(L).image->readCString(va, maxLength);
    lua_pushlstring(L, s.data(), s.size());
    return 1;
  });
}

int luaWriteU8(lua_State *L) {
  return guarded(L, [&] {
    getContext(L).image->writeU8(checkVa(L, 1), static_cast<std::uint8_t>(luaL_checkinteger(L, 2)));
    return 0;
  });
}

int luaWriteU16(lua_State *L) {
  return guarded(L, [&] {
    getContext(L).image->writeU16(checkVa(L, 1), static_cast<std::uint16_t>(luaL_checkinteger(L, 2)));
    return 0;
  });
}

int luaWriteU32(lua_State *L) {
  return guarded(L, [&] {
    getContext(L).image->writeU32(checkVa(L, 1), static_cast<std::uint32_t>(luaL_checkinteger(L, 2)));
    return 0;
  });
}

int luaWriteBytes(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    std::size_t length = 0;
    const char *data = luaL_checklstring(L, 2, &length);
    getContext(L).image->writeBytes(va, std::span(reinterpret_cast<const std::uint8_t *>(data), length));
    return 0;
  });
}

int luaNopThumb16(lua_State *L) {
  return guarded(L, [&] {
    getContext(L).image->writeThumb16Nop(checkVa(L, 1));
    return 0;
  });
}

int luaAlloc(lua_State *L) {
  return guarded(L, [&] {
    auto size = static_cast<std::size_t>(luaL_checkinteger(L, 1));
    std::size_t alignment = lua_isnoneornil(L, 2) ? 4 : static_cast<std::size_t>(luaL_checkinteger(L, 2));
    const ApiContext &ctx = getContext(L);
    std::uint32_t va = ctx.image->allocate(size, alignment);
    if (ctx.registry->has_value()) (*ctx.registry)->syncNextFree(*ctx.image);
    lua_pushinteger(L, va);
    return 1;
  });
}

int luaSetFreeSpaceRange(lua_State *L) {
  return guarded(L, [&] {
    getContext(L).image->setFreeSpaceRange(checkVa(L, 1), checkVa(L, 2));
    return 0;
  });
}

int luaFindFreeRam(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t regionStart = checkVa(L, 1);
    std::uint32_t regionEnd = checkVa(L, 2);
    auto minLength = static_cast<std::uint32_t>(luaL_checkinteger(L, 3));
    auto marginBytes = lua_isnoneornil(L, 4) ? 0u : static_cast<std::uint32_t>(luaL_checkinteger(L, 4));
    std::vector<FreeSpaceRun> runs = findFreeRam(*getContext(L).image, regionStart, regionEnd, minLength, marginBytes);
    lua_createtable(L, static_cast<int>(runs.size()), 0);
    for (std::size_t i = 0; i < runs.size(); ++i) {
      lua_createtable(L, 0, 2);
      lua_pushinteger(L, runs[i].va);
      lua_setfield(L, -2, "va");
      lua_pushinteger(L, runs[i].length);
      lua_setfield(L, -2, "length");
      lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
  });
}

void pushExportsArray(lua_State *L, const std::array<std::uint32_t, 4> &exports) {
  lua_createtable(L, 4, 0);
  for (std::size_t i = 0; i < exports.size(); ++i) {
    lua_pushinteger(L, exports[i]);
    lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
  }
}

std::array<std::uint32_t, 4> checkExportsArray(lua_State *L, int arg) {
  luaL_checktype(L, arg, LUA_TTABLE);
  std::array<std::uint32_t, 4> exports{};
  for (std::size_t i = 0; i < exports.size(); ++i) {
    lua_rawgeti(L, arg, static_cast<lua_Integer>(i + 1));
    exports[i] = static_cast<std::uint32_t>(luaL_checkinteger(L, -1));
    lua_pop(L, 1);
  }
  return exports;
}

void tryResolveExistingRegistry(const ApiContext &ctx) {
  if (ctx.registry->has_value()) return;
  auto found = PatchRegistry::find(*ctx.image);
  if (found) *ctx.registry = std::move(found);
}

int luaRegistryEnsure(lua_State *L) {
  return guarded(L, [&] {
    auto minFreeBytes = static_cast<std::uint32_t>(luaL_checkinteger(L, 1));
    const ApiContext &ctx = getContext(L);
    tryResolveExistingRegistry(ctx);
    if (!ctx.registry->has_value()) {
      *ctx.registry = PatchRegistry::create(*ctx.image, minFreeBytes);
    }
    return 0;
  });
}

int luaRegistryFind(lua_State *L) {
  return guarded(L, [&] {
    const char *name = luaL_checkstring(L, 1);
    const ApiContext &ctx = getContext(L);
    tryResolveExistingRegistry(ctx);
    if (!ctx.registry->has_value()) {
      lua_pushnil(L);
      return 1;
    }
    std::optional<CapabilityRecord> record = (*ctx.registry)->findCapability(name);
    if (!record) {
      lua_pushnil(L);
      return 1;
    }
    lua_pushinteger(L, record->version);
    pushExportsArray(L, record->exports);
    return 2;
  });
}

int luaRegistryRegister(lua_State *L) {
  return guarded(L, [&] {
    const char *name = luaL_checkstring(L, 1);
    auto version = static_cast<std::uint16_t>(luaL_checkinteger(L, 2));
    std::array<std::uint32_t, 4> exports = checkExportsArray(L, 3);
    const ApiContext &ctx = getContext(L);
    if (!ctx.registry->has_value()) return luaL_error(L, "pdfw.registry_ensure must be called before pdfw.registry_register");
    (*ctx.registry)->registerCapability(name, version, exports);
    return 0;
  });
}

int luaRegistryRamRegion(lua_State *L) {
  return guarded(L, [&] {
    const ApiContext &ctx = getContext(L);
    tryResolveExistingRegistry(ctx);
    if (!ctx.registry->has_value()) {
      lua_pushnil(L);
      return 1;
    }
    auto region = (*ctx.registry)->ramRegion();
    if (!region) {
      lua_pushnil(L);
      return 1;
    }
    lua_pushinteger(L, region->va);
    lua_pushinteger(L, region->endVa);
    return 2;
  });
}

int luaRegistryClaimRamRegion(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    std::uint32_t endVa = checkVa(L, 2);
    const ApiContext &ctx = getContext(L);
    if (!ctx.registry->has_value()) return luaL_error(L, "pdfw.registry_ensure must be called before pdfw.registry_claim_ram_region");
    (*ctx.registry)->claimRamRegion(va, endVa);
    ctx.image->setFreeRamRange(va, endVa);
    return 0;
  });
}

int luaAllocRam(lua_State *L) {
  return guarded(L, [&] {
    auto size = static_cast<std::size_t>(luaL_checkinteger(L, 1));
    std::size_t alignment = lua_isnoneornil(L, 2) ? 4 : static_cast<std::size_t>(luaL_checkinteger(L, 2));
    const ApiContext &ctx = getContext(L);
    std::uint32_t va = ctx.image->allocateRam(size, alignment);
    if (ctx.registry->has_value()) (*ctx.registry)->syncNextFreeRam(*ctx.image);
    lua_pushinteger(L, va);
    return 1;
  });
}

int luaGetBlob(lua_State *L) {
  return guarded(L, [&] {
    const char *name = luaL_checkstring(L, 1);
    const ApiContext &ctx = getContext(L);
    auto it = ctx.package->blobs.find(name);
    if (it == ctx.package->blobs.end()) return luaL_error(L, "no blob named '%s' in this patch package", name);
    lua_pushlstring(L, reinterpret_cast<const char *>(it->second.data()), it->second.size());
    return 1;
  });
}

int luaPutBlob(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    const char *name = luaL_checkstring(L, 2);
    const ApiContext &ctx = getContext(L);
    auto it = ctx.package->blobs.find(name);
    if (it == ctx.package->blobs.end()) return luaL_error(L, "no blob named '%s' in this patch package", name);
    ctx.image->writeBytes(va, std::span<const std::uint8_t>(it->second));
    lua_pushinteger(L, static_cast<lua_Integer>(it->second.size()));
    return 1;
  });
}

int luaAssertU32(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    auto expected = static_cast<std::uint32_t>(luaL_checkinteger(L, 2));
    std::uint32_t actual = getContext(L).image->readU32(va);
    if (actual != expected) {
      if (!lua_isnoneornil(L, 3)) {
        const char *message = luaL_checkstring(L, 3);
        throw std::runtime_error(std::format("{} (expected {:#x} at {:#x}, found {:#x})", message, expected, va, actual));
      }
      throw std::runtime_error(std::format("assert_u32 failed at {:#x}: expected {:#x}, found {:#x} -- this patch may not match your firmware build", va, expected, actual));
    }
    return 0;
  });
}

int luaFindPattern(lua_State *L) {
  return guarded(L, [&] {
    const char *patternText = luaL_checkstring(L, 1);
    BytePattern pattern = parseBytePattern(patternText);
    pushVaArray(L, findPattern(*getContext(L).image, pattern));
    return 1;
  });
}

int luaFindInstructions(lua_State *L) {
  return guarded(L, [&] {
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<std::string> instructions;
    lua_Integer n = luaL_len(L, 1);
    for (lua_Integer i = 1; i <= n; ++i) {
      lua_rawgeti(L, 1, i);
      instructions.emplace_back(luaL_checkstring(L, -1));
      lua_pop(L, 1);
    }

    InstructionPatternResult built = buildInstructionPattern(*getContext(L).assembler, instructions);
    pushVaArray(L, findPattern(*getContext(L).image, built.pattern));

    lua_createtable(L, static_cast<int>(built.instructionOffsets.size()), 0);
    for (std::size_t i = 0; i < built.instructionOffsets.size(); ++i) {
      lua_pushinteger(L, built.instructionOffsets[i]);
      lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 2;
  });
}

int luaFindBytes(lua_State *L) {
  return guarded(L, [&] {
    std::size_t length = 0;
    const char *data = luaL_checklstring(L, 1, &length);
    pushVaArray(L, findBytes(*getContext(L).image, std::span(reinterpret_cast<const std::uint8_t *>(data), length)));
    return 1;
  });
}

int luaFindFreeSpace(lua_State *L) {
  return guarded(L, [&] {
    auto minLength = static_cast<std::uint32_t>(luaL_checkinteger(L, 1));
    std::vector<FreeSpaceRun> runs = findFreeSpace(*getContext(L).image, minLength);
    lua_createtable(L, static_cast<int>(runs.size()), 0);
    for (std::size_t i = 0; i < runs.size(); ++i) {
      lua_createtable(L, 0, 2);
      lua_pushinteger(L, runs[i].va);
      lua_setfield(L, -2, "va");
      lua_pushinteger(L, runs[i].length);
      lua_setfield(L, -2, "length");
      lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
  });
}

int luaFindPointer(lua_State *L) {
  return guarded(L, [&] {
    auto value = static_cast<std::uint32_t>(luaL_checkinteger(L, 1));
    std::uint8_t needle[4] = {
      static_cast<std::uint8_t>(value),
      static_cast<std::uint8_t>(value >> 8),
      static_cast<std::uint8_t>(value >> 16),
      static_cast<std::uint8_t>(value >> 24),
    };
    pushVaArray(L, findBytes(*getContext(L).image, std::span(needle, 4)));
    return 1;
  });
}

int luaDisasm(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    auto byteCount = static_cast<std::size_t>(luaL_checkinteger(L, 2));
    const ApiContext &ctx = getContext(L);
    std::vector<Instruction> insns = ctx.disassembler->disassemble(*ctx.image, va, byteCount);

    lua_createtable(L, static_cast<int>(insns.size()), 0);
    for (std::size_t i = 0; i < insns.size(); ++i) {
      const Instruction &insn = insns[i];
      lua_createtable(L, 0, 4);
      lua_pushinteger(L, insn.address);
      lua_setfield(L, -2, "address");
      lua_pushinteger(L, insn.size);
      lua_setfield(L, -2, "size");
      lua_pushstring(L, insn.mnemonic.c_str());
      lua_setfield(L, -2, "mnemonic");
      lua_pushstring(L, insn.opStr.c_str());
      lua_setfield(L, -2, "op_str");
      lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
  });
}

int luaFindCallsTo(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t targetVa = checkVa(L, 1);
    const ApiContext &ctx = getContext(L);
    pushVaArray(L, ctx.disassembler->findCallsTo(*ctx.image, targetVa));
    return 1;
  });
}

int luaFindSymbol(lua_State *L) {
  return guarded(L, [&] {
    const char *name = luaL_checkstring(L, 1);
    const ApiContext &ctx = getContext(L);
    if (ctx.symbols == nullptr) {
      lua_pushnil(L);
      return 1;
    }
    auto it = ctx.symbols->find(name);
    if (it != ctx.symbols->end()) {
      lua_pushinteger(L, it->second);
      return 1;
    }

    std::optional<std::uint32_t> helperVa = findRuntimeHelper(*ctx.image, *ctx.assembler, name);
    if (helperVa) {
      lua_pushinteger(L, *helperVa);
      return 1;
    }

    lua_pushnil(L);
    return 1;
  });
}

int luaListSymbols(lua_State *L) {
  return guarded(L, [&] {
    const ApiContext &ctx = getContext(L);
    if (ctx.symbols == nullptr) {
      lua_createtable(L, 0, 0);
      return 1;
    }
    lua_createtable(L, static_cast<int>(ctx.symbols->size()), 0);
    lua_Integer i = 1;
    for (const auto &[name, va] : *ctx.symbols) {
      lua_pushlstring(L, name.data(), name.size());
      lua_rawseti(L, -2, i++);
    }
    return 1;
  });
}

int luaAssemble(lua_State *L) {
  return guarded(L, [&] {
    std::uint32_t va = checkVa(L, 1);
    const char *asmText = luaL_checkstring(L, 2);
    std::vector<std::uint8_t> bytes = getContext(L).assembler->assemble(va, asmText);
    lua_pushlstring(L, reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return 1;
  });
}

int luaLog(lua_State *L) {
  const char *message = luaL_checkstring(L, 1);
  const ApiContext &ctx = getContext(L);
  if (*ctx.logFn) (*ctx.logFn)(message);
  return 0;
}

const luaL_Reg apiFunctions[] = {
  {"read_u8", luaReadU8},
  {"read_u16", luaReadU16},
  {"read_u32", luaReadU32},
  {"read_bytes", luaReadBytes},
  {"read_cstring", luaReadCString},
  {"write_u8", luaWriteU8},
  {"write_u16", luaWriteU16},
  {"write_u32", luaWriteU32},
  {"write_bytes", luaWriteBytes},
  {"nop_thumb16", luaNopThumb16},
  {"set_free_space_range", luaSetFreeSpaceRange},
  {"alloc", luaAlloc},
  {"find_free_ram", luaFindFreeRam},
  {"registry_ram_region", luaRegistryRamRegion},
  {"registry_claim_ram_region", luaRegistryClaimRamRegion},
  {"alloc_ram", luaAllocRam},
  {"registry_ensure", luaRegistryEnsure},
  {"registry_find", luaRegistryFind},
  {"registry_register", luaRegistryRegister},
  {"get_blob", luaGetBlob},
  {"put_blob", luaPutBlob},
  {"assert_u32", luaAssertU32},
  {"find_pattern", luaFindPattern},
  {"find_instructions", luaFindInstructions},
  {"find_bytes", luaFindBytes},
  {"find_free_space", luaFindFreeSpace},
  {"find_pointer", luaFindPointer},
  {"disasm", luaDisasm},
  {"find_calls_to", luaFindCallsTo},
  {"find_symbol", luaFindSymbol},
  {"list_symbols", luaListSymbols},
  {"assemble", luaAssemble},
  {"log", luaLog},
  {nullptr, nullptr},
};

} // namespace

PatchVm::PatchVm(FirmwareImage &image, const PatchPackage &package, std::function<void(const std::string &)> logFn, const std::map<std::string, std::uint32_t> *symbols)
    : image_(image), package_(package), logFn_(std::move(logFn)), symbols_(symbols) {
  lua_ = luaL_newstate();
  if (lua_ == nullptr) throw PatchVmError("could not create Lua state (out of memory)");

  luaL_requiref(lua_, LUA_GNAME, luaopen_base, 1);
  lua_pop(lua_, 1);
  luaL_requiref(lua_, LUA_STRLIBNAME, luaopen_string, 1);
  lua_pop(lua_, 1);
  luaL_requiref(lua_, LUA_TABLIBNAME, luaopen_table, 1);
  lua_pop(lua_, 1);
  luaL_requiref(lua_, LUA_MATHLIBNAME, luaopen_math, 1);
  lua_pop(lua_, 1);

  registerApi();
}

PatchVm::~PatchVm() {
  if (lua_ != nullptr) lua_close(lua_);
}

void PatchVm::registerApi() {
  static ApiContext context;
  context.image = &image_;
  context.package = &package_;
  context.logFn = &logFn_;
  context.disassembler = &disassembler_;
  context.assembler = &assembler_;
  context.registry = &registry_;
  context.symbols = symbols_;

  lua_pushlightuserdata(lua_, &context);
  lua_setfield(lua_, LUA_REGISTRYINDEX, contextRegistryKey);

  luaL_newlib(lua_, apiFunctions);

  lua_pushinteger(lua_, image_.baseVa());
  lua_setfield(lua_, -2, "base_va");
  lua_pushinteger(lua_, image_.headerSize());
  lua_setfield(lua_, -2, "header_size");
  lua_pushinteger(lua_, static_cast<lua_Integer>(image_.size()));
  lua_setfield(lua_, -2, "image_size");

  lua_setglobal(lua_, "pdfw");
}

void PatchVm::run() {
  if (package_.metadata && !package_.metadata->dependencies.empty()) {
    std::optional<PatchLog> log = PatchLog::find(image_);
    for (const std::string &dep : package_.metadata->dependencies) {
      if (!log || !log->contains(dep)) {
        throw PatchVmError(std::format("patch '{}' depends on '{}', which has not been applied to this firmware yet -- apply it first", package_.metadata->id, dep));
      }
    }
  }

  if (luaL_loadstring(lua_, package_.manifestSource.c_str()) != LUA_OK) {
    std::string message = lua_tostring(lua_, -1);
    lua_pop(lua_, 1);
    throw PatchVmError(std::format("failed to parse manifest: {}", message));
  }
  if (lua_pcall(lua_, 0, 0, 0) != LUA_OK) {
    std::string message = lua_tostring(lua_, -1);
    lua_pop(lua_, 1);
    throw PatchVmError(std::format("manifest script failed: {}", message));
  }

  if (package_.metadata) {
    PatchLog log = PatchLog::ensure(image_, PatchLog::entrySize(*package_.metadata));
    log.append(*package_.metadata);
  }
}

} // namespace anxiety
