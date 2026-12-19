-- How it works: the init function rebuilds the menu's parallel
-- confirm-dispatch/label/bitmap tables every time the menu opens, writing
-- one pair of entries per built-in item. Right before it returns, r4
-- holds the index of the next *free* slot (one past the last entry it
-- just wrote), r6/r7 hold the confirm-dispatch/label table base
-- addresses, and r3 holds the address of the entry-count variable the
-- menu's render/layout loop bounds its own iteration on -- the original
-- code's own final "strb r4,[r3]" (which set that count to r4) runs
-- immediately before this hook, leaving r3 pointed at it. The return
-- instruction ("pop.w {r3,r4,r5,r6,r7,r8,sb,pc}") is replaced with a
-- branch to a small generated trampoline that writes one new entry at
-- r4 using those still-live registers, bumps r4 and stores it back
-- through that same r3 so the renderer knows about the new entry, then
-- re-executes that exact pop to return normally.

local M = {}

local HOOK_INSTRUCTIONS = {
    "uxtb r4, r4",
    "ldr r3, [pc, #?]",
    "strb r4, [r3]",
    "adds r4, #1",
    "ldr r3, [pc, #?]",
    "strb r4, [r3]",
    "pop.w {r3, r4, r5, r6, r7, r8, sb, pc}",
}

local MIN_FREE_SPACE = 256

local free_space_ready = false
local function ensure_free_space()
    if free_space_ready then return end
    local runs = pdfw.find_free_space(MIN_FREE_SPACE)
    if #runs == 0 then
        error(string.format("no free-space run of at least %d bytes found in this firmware", MIN_FREE_SPACE))
    end
    local run = runs[1]
    pdfw.set_free_space_range(run.va, run.va + run.length)
    free_space_ready = true
end

local function u16(v) return v % 0x10000 end
local function u16_hi(v) return math.floor(v / 0x10000) % 0x10000 end

local function find_hook_site()
    local matches, offsets = pdfw.find_instructions(HOOK_INSTRUCTIONS)
    if #matches == 0 then
        error(
            "could not find the menu table-init function's return sequence -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu table-init function's return sequence is ambiguous (%d matches)", #matches))
    end
    return matches[1] + offsets[#HOOK_INSTRUCTIONS]
end

local function resolve_ldr_pc_literal(insn)
    local imm = string.match(insn.op_str, "%[pc, #(0x%x+)%]$")
    if not imm then return nil end
    local pc_val = insn.address + 4
    pc_val = pc_val - (pc_val % 4)
    return pdfw.read_u32(pc_val + tonumber(imm))
end

local function find_count_va()
    local matches = pdfw.find_instructions(HOOK_INSTRUCTIONS)
    if #matches ~= 1 then
        error("could not uniquely resolve the menu entry-count variable")
    end
    local insns = pdfw.disasm(matches[1], 40)
    return resolve_ldr_pc_literal(insns[5])
end

local CONFIRM_CALLBACK_PROLOGUE = { "ldr r3, [pc, #?]", "ldr r3, [r3]" }

local function find_confirm_callback_site()
    local matches = pdfw.find_instructions(CONFIRM_CALLBACK_PROLOGUE)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 20)
        if #insns >= 6
            and insns[3].mnemonic == "cbz"
            and insns[4].mnemonic == "blx" and insns[4].op_str == "r3"
            and insns[5].mnemonic == "cmp" and insns[5].op_str == "r0, #0"
        then
            table.insert(good, { blx_va = insns[4].address, resume_va = insns[6].address })
        end
    end
    if #good == 0 then
        error(
            "could not find the menu confirm-callback call site -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("menu confirm-callback call site is ambiguous (%d matches)", #good))
    end
    return good[1]
end

local DIRECT_DISPATCH_PROLOGUE = {
    "ldr r3, [pc, #?]",
    "ldrb r2, [r3]",
    "ldr r3, [pc, #?]",
    "ldr.w r3, [r3, r2, lsl #2]",
}

local function find_direct_dispatch_site()
    local matches = pdfw.find_instructions(DIRECT_DISPATCH_PROLOGUE)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 20)
        if #insns >= 6
            and insns[5].mnemonic == "blx" and insns[5].op_str == "r3"
            and insns[6].mnemonic == "b"
        then
            local target = tonumber(string.match(insns[6].op_str, "#(0x%x+)"))
            table.insert(good, { blx_va = insns[5].address, resume_va = target })
        end
    end
    if #good == 0 then
        error(
            "could not find the menu's direct-index confirm-dispatch call site -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("menu's direct-index confirm-dispatch call site is ambiguous (%d matches)", #good))
    end
    return good[1]
end

local confirm_crash_fixed = false
local function ensure_confirm_crash_fix(dispatch_ptr)
    if confirm_crash_fixed then return end
    ensure_free_space()

    local site = find_confirm_callback_site()

    local trampoline_va = pdfw.alloc(20, 4)
    local asm = string.format([[
    tst r3, #1
    beq invalid
    blx r3
    b continue
    invalid:
    movs r0, #0
    continue:
    cmp r0, #0
    b.w 0x%x
  ]], site.resume_va)
    pdfw.write_bytes(trampoline_va, pdfw.assemble(trampoline_va, asm))

    local hook_bytes = pdfw.assemble(site.blx_va, string.format("b.w 0x%x", trampoline_va))
    pdfw.write_bytes(site.blx_va, hook_bytes)

    pdfw.log(string.format("fixed confirm-callback crash: hook=%#x trampoline=%#x", site.blx_va, trampoline_va))

    local direct_site = find_direct_dispatch_site()
    local count_va = find_count_va()

    local direct_trampoline_va = pdfw.alloc(48, 4)
    local direct_asm = string.format([[
    movw r0, #%d
    movt r0, #%d
    ldrb r0, [r0]
    cmp r2, r0
    bge skip
    subs r1, r0, #1
    cmp r2, r1
    bne call
    movw r1, #%d
    movt r1, #%d
    cmp r3, r1
    it ne
    movne r3, r1
    call:
    blx r3
    skip:
    b.w 0x%x
  ]], u16(count_va), u16_hi(count_va), u16(dispatch_ptr), u16_hi(dispatch_ptr), direct_site.resume_va)
    pdfw.write_bytes(direct_trampoline_va, pdfw.assemble(direct_trampoline_va, direct_asm))

    local direct_hook_bytes = pdfw.assemble(direct_site.blx_va, string.format("b.w 0x%x", direct_trampoline_va))
    pdfw.write_bytes(direct_site.blx_va, direct_hook_bytes)

    pdfw.log(string.format("fixed direct-index confirm-dispatch crash: hook=%#x trampoline=%#x",
        direct_site.blx_va, direct_trampoline_va))

    confirm_crash_fixed = true
end

function M.add_menu_entry(opts)
    if not opts or not opts.label then
        error("add_menu_entry requires opts.label")
    end
    ensure_free_space()

    local hook_va = find_hook_site()

    local dispatch_va = opts.dispatch_va
    if not dispatch_va then
        dispatch_va = pdfw.alloc(2, 2)
        pdfw.write_bytes(dispatch_va, pdfw.assemble(dispatch_va, "bx lr"))
    end
    local dispatch_ptr = dispatch_va | 1

    ensure_confirm_crash_fix(dispatch_ptr)

    local label_bytes = opts.label .. "\0"
    local label_va = pdfw.alloc(#label_bytes, 1)
    pdfw.write_bytes(label_va, label_bytes)

    local trampoline_va = pdfw.alloc(64, 4)
    local asm = string.format([[
    movw r0, #%d
    movt r0, #%d
    movs r1, #0
    scan:
    cmp r1, r4
    bge add_entry
    ldr.w r2, [r6, r1, lsl #2]
    cmp r2, r0
    beq skip_add
    adds r1, #1
    b scan
    add_entry:
    movw r2, #%d
    movt r2, #%d
    str.w r2, [r7, r4, lsl #2]
    str.w r0, [r6, r4, lsl #2]
    adds r4, #1
    strb r4, [r3]
    skip_add:
    pop.w {r3, r4, r5, r6, r7, r8, sb, pc}
  ]], u16(dispatch_ptr), u16_hi(dispatch_ptr), u16(label_va), u16_hi(label_va))
    local trampoline_bytes = pdfw.assemble(trampoline_va, asm)
    pdfw.write_bytes(trampoline_va, trampoline_bytes)

    local hook_bytes = pdfw.assemble(hook_va, string.format("b.w 0x%x", trampoline_va))
    pdfw.write_bytes(hook_va, hook_bytes)

    pdfw.log(string.format("added menu entry %q: hook=%#x label=%#x dispatch=%#x trampoline=%#x",
        opts.label, hook_va, label_va, dispatch_va, trampoline_va))
end

return M
