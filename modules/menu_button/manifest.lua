-- How the mechanism works: the init function that (re)builds the menu's
-- parallel confirm-dispatch/label/bitmap tables every time the menu opens
-- rebuilds exactly the stock entries every time. Right before it returns,
-- r4 holds the index of the next *free* slot, r6/r7 hold the
-- confirm-dispatch/label table base addresses, and r3 holds the address of
-- the entry-count variable the menu's render/layout loop bounds its own
-- iteration on. We replace its return ("pop.w {r3,r4,r5,r6,r7,r8,sb,pc}")
-- with a branch to a generated trampoline that, using those still-live
-- registers, loops over a small exported *entries list* (populated by
-- other patches via the API module) and appends any entry not already
-- present, then re-executes that exact pop to return normally.
--
-- Once the menu has more entries than it has visible rows for (6, on this
-- firmware), something in the stock render/layout code overwrites the
-- *last* entry's confirm-dispatch table slot with an unrelated value (the
-- label table is untouched). Two guards work around this: one makes the
-- generic indirect confirm-callback call site tolerant of a garbage
-- pointer, and the other re-asserts the correct dispatch pointer for the
-- trailing slot specifically, sourced from our own exported list's last
-- entry.

local CAPABILITY_NAME = "menu_button"
local CAPABILITY_VERSION = 1
local MAX_ENTRIES = 16
local ENTRY_RECORD_SIZE = 8 -- {label_va: u32, dispatch_ptr: u32}
local MIN_FREE_SPACE = 512

local function u16(v) return v % 0x10000 end
local function u16_hi(v) return math.floor(v / 0x10000) % 0x10000 end

local HOOK_INSTRUCTIONS = {
    "uxtb r4, r4",
    "ldr r3, [pc, #?]",
    "strb r4, [r3]",
    "adds r4, #1",
    "ldr r3, [pc, #?]",
    "strb r4, [r3]",
    "pop.w {r3, r4, r5, r6, r7, r8, sb, pc}",
}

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

-- The entry-count variable's address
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
        error("could not find the menu confirm-callback call site -- this patch may not match your firmware build")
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

local function install()
    pdfw.registry_ensure(MIN_FREE_SPACE)

    local entries_list_va = pdfw.alloc(MAX_ENTRIES * ENTRY_RECORD_SIZE, 4)
    pdfw.write_bytes(entries_list_va, string.rep("\0", MAX_ENTRIES * ENTRY_RECORD_SIZE))
    local entries_count_va = pdfw.alloc(4, 4)
    pdfw.write_u32(entries_count_va, 0)

    -- tolerate a garbage pointer at the generic indirect confirm-callback call site instead of crashing.
    local callback_site = find_confirm_callback_site()
    local callback_trampoline_va = pdfw.alloc(20, 4)
    local callback_asm = string.format([[
      tst r3, #1
      beq invalid
      blx r3
      b continue
      invalid:
      movs r0, #0
      continue:
      cmp r0, #0
      b.w 0x%x
    ]], callback_site.resume_va)
    pdfw.write_bytes(callback_trampoline_va, pdfw.assemble(callback_trampoline_va, callback_asm))
    pdfw.write_bytes(callback_site.blx_va,
        pdfw.assemble(callback_site.blx_va, string.format("b.w 0x%x", callback_trampoline_va)))
    pdfw.log(string.format("menu_button: installed confirm-callback guard at %#x -> %#x",
        callback_site.blx_va, callback_trampoline_va))

    -- bounds-check the direct-index dispatch, and for the one trailing slot stock firmware is known to repurpose once the menu overflows its visible rows, re-assert the dispatch pointer belonging to our own last-added entry (if we've added any).
    local direct_site = find_direct_dispatch_site()
    local count_va = find_count_va()
    local direct_trampoline_va = pdfw.alloc(96, 4)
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
      ldr.w r1, [r1]
      cbz r1, call
      subs r1, #1
      movw r12, #%d
      movt r12, #%d
      add.w r12, r12, r1, lsl #3
      ldr.w r1, [r12, #4]
      cmp r3, r1
      it ne
      movne r3, r1
      call:
      blx r3
      skip:
      b.w 0x%x
    ]], u16(count_va), u16_hi(count_va),
        u16(entries_count_va), u16_hi(entries_count_va),
        u16(entries_list_va), u16_hi(entries_list_va),
        direct_site.resume_va)
    pdfw.write_bytes(direct_trampoline_va, pdfw.assemble(direct_trampoline_va, direct_asm))
    pdfw.write_bytes(direct_site.blx_va,
        pdfw.assemble(direct_site.blx_va, string.format("b.w 0x%x", direct_trampoline_va)))
    pdfw.log(string.format("menu_button: installed direct-dispatch guard at %#x -> %#x",
        direct_site.blx_va, direct_trampoline_va))

    local hook_va = find_hook_site()
    local hook_trampoline_va = pdfw.alloc(128, 4)
    local hook_asm = string.format([[
      push {r5, r8, sb}
      movw r5, #%d
      movt r5, #%d
      movw r8, #%d
      movt r8, #%d
      ldr.w r8, [r8]
      movs sb, #0
      outer_loop:
      cmp sb, r8
      bge outer_done
      add.w r12, r5, sb, lsl #3
      ldr.w r0, [r12, #4]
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
      ldr.w r2, [r12]
      str.w r2, [r7, r4, lsl #2]
      str.w r0, [r6, r4, lsl #2]
      adds r4, #1
      strb r4, [r3]
      skip_add:
      adds sb, #1
      b outer_loop
      outer_done:
      pop {r5, r8, sb}
      pop.w {r3, r4, r5, r6, r7, r8, sb, pc}
    ]], u16(entries_list_va), u16_hi(entries_list_va),
        u16(entries_count_va), u16_hi(entries_count_va))
    pdfw.write_bytes(hook_trampoline_va, pdfw.assemble(hook_trampoline_va, hook_asm))
    pdfw.write_bytes(hook_va, pdfw.assemble(hook_va, string.format("b.w 0x%x", hook_trampoline_va)))
    pdfw.log(string.format("menu_button: installed table-driven init hook at %#x -> %#x",
        hook_va, hook_trampoline_va))

    pdfw.registry_register(CAPABILITY_NAME, CAPABILITY_VERSION,
        { entries_list_va, entries_count_va, MAX_ENTRIES, 0 })
    pdfw.log(string.format(
        "menu_button: capability installed (entries_list=%#x entries_count=%#x max_entries=%d)",
        entries_list_va, entries_count_va, MAX_ENTRIES))
end

local existing_version = pdfw.registry_find(CAPABILITY_NAME)
if existing_version then
    if existing_version ~= CAPABILITY_VERSION then
        error(string.format(
            "menu_button capability is already installed at version %d, but this patch is version %d",
            existing_version, CAPABILITY_VERSION))
    end
    pdfw.log("menu_button: capability already installed -- nothing to do")
else
    install()
end
