local FREE_SPACE_MIN = 256
local free_runs = pdfw.find_free_space(FREE_SPACE_MIN)
if #free_runs == 0 then
    error(string.format("no free-space run of at least %d bytes found", FREE_SPACE_MIN))
end
pdfw.set_free_space_range(free_runs[1].va, free_runs[1].va + free_runs[1].length)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()

local basic_bytes = pdfw.get_blob("basic.bin")
local basic_syms = load(pdfw.get_blob("basic_symbols.lua"))()
local basic = c_module.load_c_module(basic_bytes, basic_syms, fw_symbols.resolve)

-- SystemMenu_DecrementCounter
local HOOK_INSTRUCTIONS = { "push {r3, lr}", "ldr r3, [pc, #?]", "ldrb r3, [r3]", "subs r0, r3, #1" }

local function resolve_ldr_pc_literal(insn)
    local imm = string.match(insn.op_str, "%[pc, #(0x%x+)%]$")
    local pc_val = insn.address + 4
    pc_val = pc_val - (pc_val % 4)
    return pdfw.read_u32(pc_val + tonumber(imm))
end

local function find_hook_site()
    local matches = pdfw.find_instructions(HOOK_INSTRUCTIONS)
    if #matches == 0 then
        error("could not find SystemMenu_DecrementCounter's entry -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_DecrementCounter's entry is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 8)
    return {
        hook_va = insns[1].address,
        resume_va = insns[3].address,
        counter_addr = resolve_ldr_pc_literal(insns[2]),
    }
end

local site = find_hook_site()

local function u16(v) return v % 0x10000 end
local function u16_hi(v) return math.floor(v / 0x10000) % 0x10000 end

local trampoline_va = pdfw.alloc(32, 4)
local trampoline_asm = string.format([[
    push {r3, lr}
    bl 0x%x
    movw r3, #%d
    movt r3, #%d
    b.w 0x%x
]], basic.on_counter_decremented, u16(site.counter_addr), u16_hi(site.counter_addr), site.resume_va)
pdfw.write_bytes(trampoline_va, pdfw.assemble(trampoline_va, trampoline_asm))

pdfw.write_bytes(site.hook_va, pdfw.assemble(site.hook_va, string.format("b.w 0x%x", trampoline_va)))

pdfw.log(string.format(
    "installed C-module counter-decrement logging hook at 0x%x -> trampoline 0x%x -> on_counter_decremented 0x%x",
    site.hook_va, trampoline_va, basic.on_counter_decremented))
