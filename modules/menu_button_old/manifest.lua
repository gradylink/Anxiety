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
-- firmware), something in the stock render/layout code overwrites some of
-- the trailing confirm-dispatch table slots with unrelated values (the
-- label table is untouched). Two guards work around this: one makes the
-- generic indirect confirm-callback call site tolerant of a garbage
-- pointer, and the other unconditionally re-asserts the correct dispatch
-- pointer for every index that belongs to one of *our* entries -- this
-- doesn't need to know or guess how many trailing slots stock's overflow
-- mechanism actually corrupts. Our entries always occupy the trailing
-- [live_count - our_count, live_count) range (the hook always appends
-- them last), so that range needs no state of its own: it falls out of
-- live_count and our_count, both already safe to read at runtime.

local CAPABILITY_NAME = "menu_button"
local CAPABILITY_VERSION = 8
local MAX_ENTRIES = 16
local ENTRY_RECORD_SIZE = 8 -- {label_va: u32, dispatch_ptr: u32}
local MIN_FREE_SPACE = 1536
local VISIBLE_ROWS = 6
local NATIVE_TABLE_CAPACITY = 7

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

local function resolve_branch_target(insn)
    local imm = string.match(insn.op_str, "#(0x%x+)$")
    if not imm then return nil end
    return tonumber(imm)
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

local RENDER_LOOP_PROLOGUE = {
    "mov.w fp, #0",
    "str r3, [sp, #0x34]",
    "movs r6, #5",
    "ldr r3, [pc, #?]",
    "str r3, [sp, #0x30]",
    "ldr r3, [pc, #?]",
    "ldrb r3, [r3]",
    "cmp fp, r3",
}

local function find_render_loop_site()
    local matches = pdfw.find_instructions(RENDER_LOOP_PROLOGUE)
    if #matches == 0 then
        error("could not find the menu render loop -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu render loop is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 20)
    return {
        fp_init_va = insns[1].address,
        fp_init_resume_va = insns[2].address,
        label_iter_va = insns[4].address,
        label_iter_resume_va = insns[6].address,
        label_iter_store_op_str = insns[5].op_str,
        label_table_va = resolve_ldr_pc_literal(insns[4]),
        bound_check_va = insns[6].address,
        bound_check_resume_va = insns[8].address,
    }
end

local IDX_TO_Y_PROLOGUE = {
    "ldr r1, [pc, #?]",
    "rsb r2, r0, r0, lsl #5",
    "ldrb r1, [r1]",
}

local function find_idx_to_y_site()
    local matches = pdfw.find_instructions(IDX_TO_Y_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the menu's index-to-Y-position function -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu's index-to-Y-position function is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 20)
    return {
        entry_va = insns[1].address,
        resume_va = insns[3].address,
        boundary_va = resolve_ldr_pc_literal(insns[1]),
        separator_check_va = insns[6].address,
        separator_resume_va = insns[8].address + insns[8].size,
    }
end

local HIGHLIGHT_READ_PROLOGUE = {
    "ldr r3, [pc, #?]",
    "ldr r2, [pc, #?]",
    "ldrb r0, [r3]",
    "ldr r3, [pc, #?]",
    "ldrsh.w r1, [r2, r0, lsl #1]",
    "ldrb r3, [r3]",
    "adds r1, #0xce",
}

local function find_highlight_read_site()
    local matches = pdfw.find_instructions(HIGHLIGHT_READ_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the menu highlight-offset table read -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu highlight-offset table read is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 20)
    return {
        read_va = insns[5].address,
        resume_va = insns[6].address,
    }
end

local LABEL_CONSUME_PROLOGUE = {
    "ldr r3, [sp, #0x30]",
    "mov r1, r5",
    "add r0, sp, #0x78",
    "vadd.f32 s15, s16, s15",
    "ldr r7, [r3], #4",
    "str r3, [sp, #0x30]",
}

local function find_label_consume_site()
    local matches = pdfw.find_instructions(LABEL_CONSUME_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the menu render loop's label-pointer read -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu render loop's label-pointer read is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 20)
    return {
        read_va = insns[5].address,
        resume_va = insns[6].address,
    }
end

local MOVE_SELECTION_PROLOGUE = {
    "push {r3, r4, r5, r6, r7, lr}",
    "ldr r5, [pc, #?]",
    "mov r6, r0",
    "vpush {d8}",
    "ldrb r0, [r5]",
}

local function find_move_selection_site()
    local matches = pdfw.find_instructions(MOVE_SELECTION_PROLOGUE)
    if #matches == 0 then
        error("could not find the menu's move-selection function -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu's move-selection function is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 40)
    return {
        hook_va = insns[7].address,
        resume_va = insns[9].address,
    }
end

local MENU_HIGHLIGHTED_INDEX_PROLOGUE = { "push {r3, lr}", "ldr r3, [pc, #?]", "ldrb r3, [r3]", "subs r0, r3, #1" }

local function find_menu_highlighted_index_va()
    local matches = pdfw.find_instructions(MENU_HIGHLIGHTED_INDEX_PROLOGUE)
    if #matches == 0 then
        error("could not find g_menuHighlightedIndex -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("g_menuHighlightedIndex is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 8)
    return resolve_ldr_pc_literal(insns[2])
end

local TOAST_REDRAW_BITMAP_PROLOGUE = { "ldr r3, [pc, #?]", "ldrb r2, [r3]", "cmp r2, #0" }

local function find_toast_redraw_and_bitmap_va()
    local matches = pdfw.find_instructions(TOAST_REDRAW_BITMAP_PROLOGUE)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 20)
        if insns[4].mnemonic == "beq"
            and insns[5].mnemonic == "ldr" and insns[5].op_str:match("^r4, %[pc, #")
            and insns[6].mnemonic == "movs" and insns[6].op_str == "r2, #0"
            and insns[7].mnemonic == "add" and insns[7].op_str == "r0, sp, #0x40"
            and insns[8].mnemonic == "strb" and insns[8].op_str == "r2, [r3]"
        then
            table.insert(good, {
                redraw_flag_va = resolve_ldr_pc_literal(insns[1]),
                bitmap_va = resolve_ldr_pc_literal(insns[5]),
            })
        end
    end
    if #good == 0 then
        error(
            "could not find the volume-toast redraw-flag/bitmap loads -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("volume-toast redraw-flag/bitmap loads are ambiguous (%d matches)", #good))
    end
    return good[1]
end

local CURRENT_SELECTED_ICON_INDEX_PROLOGUE = { "ldr r3, [pc, #?]", "ldrb r3, [r3]", "cmp r3, r4" }

local function find_current_selected_icon_index_va()
    local matches = pdfw.find_instructions(CURRENT_SELECTED_ICON_INDEX_PROLOGUE)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 20)
        if insns[4].mnemonic == "ble"
            and insns[5].mnemonic == "ldr" and insns[5].op_str:match("^r3, %[pc, #")
            and insns[6].mnemonic == "mov.w" and insns[6].op_str == "r8, #0"
        then
            table.insert(good, resolve_ldr_pc_literal(insns[1]))
        end
    end
    if #good == 0 then
        error(
            "could not find the icon row's current-selected-icon-index read -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("icon row's current-selected-icon-index read is ambiguous (%d matches)", #good))
    end
    return good[1]
end

local CLOCK_GATE_PROLOGUE = {
    "strb r0, [r1, #0xe]",
    "movs r0, #1",
    "ands r2, r2, #0x20",
}

local function find_clock_y_count_site()
    local matches = pdfw.find_instructions(CLOCK_GATE_PROLOGUE)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 24)
        if #insns >= 10
            and insns[8].mnemonic == "ldrb" and insns[8].op_str == "r1, [r1]"
            and insns[9].mnemonic == "ldrb" and insns[9].op_str == "r3, [r3]"
        then
            table.insert(good, { hook_va = insns[8].address, resume_va = insns[10].address })
        end
    end
    if #good == 0 then
        error("could not find the menu's clock Y-position count read -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("menu's clock Y-position count read is ambiguous (%d matches)", #good))
    end
    return good[1]
end

local BRANCH_B_COLOR_PROLOGUE = { "uxtb r0, r4", "mov.w r8, #0" }

local function find_branch_b_color_site()
    local matches = pdfw.find_instructions(BRANCH_B_COLOR_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the volume-toast bars loop's placeholder-branch color setup -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format(
            "volume-toast bars loop's placeholder-branch color setup is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 16)
    return { hook_va = insns[2].address, resume_va = insns[2].address + insns[2].size }
end

local BRANCH_A_COLOR_PROLOGUE = { "mov.w r8, #0", "ldrb r6, [r3, r4]" }

local function find_branch_a_color_site()
    local matches = pdfw.find_instructions(BRANCH_A_COLOR_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the volume-toast bars loop's data-branch color setup -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format(
            "volume-toast bars loop's data-branch color setup is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 8)
    return { hook_va = insns[1].address, resume_va = insns[1].address + insns[1].size }
end

local function install()
    pdfw.registry_ensure(MIN_FREE_SPACE)

    local SCROLL_OFFSET_VA = find_menu_highlighted_index_va() + 1
    local toast = find_toast_redraw_and_bitmap_va()
    local VOLUME_TOAST_REDRAW_FLAG_VA = toast.redraw_flag_va
    local VOLUME_TOAST_BITMAP_VA = toast.bitmap_va
    local CURRENT_SELECTED_ICON_INDEX_VA = find_current_selected_icon_index_va()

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

    -- bounds-check the direct-index dispatch against the live stock count,
    -- then unconditionally re-assert the correct dispatch pointer for any
    -- index that falls within our own appended range -- our entries are
    -- always the trailing [live_count - our_count, live_count) slots (the
    -- hook always appends them last), so that range needs no persisted
    -- state: it falls out of live_count and our_count, both already safe
    -- to read at runtime (unlike a freshly-allocated scratch word, which
    -- lives in the firmware's free *flash* space -- fine to read, but a
    -- runtime store to it bus-faults).
    local direct_site = find_direct_dispatch_site()
    local count_va = find_count_va()
    local direct_trampoline_va = pdfw.alloc(80, 4)
    local direct_asm = string.format([[
      movw r0, #%d
      movt r0, #%d
      ldrb r0, [r0]
      cmp r2, r0
      bge skip
      movw r1, #%d
      movt r1, #%d
      ldr.w r1, [r1]
      subs r1, r0, r1
      cmp r2, r1
      blt call
      subs r1, r2, r1
      movw r12, #%d
      movt r12, #%d
      add.w r12, r12, r1, lsl #3
      ldr.w r3, [r12, #4]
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

    local render_loop = find_render_loop_site()

    local fp_init_trampoline_va = pdfw.alloc(32, 4)
    local fp_init_asm = string.format([[
      movw fp, #%d
      movt fp, #%d
      ldrb.w fp, [fp]
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA), render_loop.fp_init_resume_va)
    pdfw.write_bytes(fp_init_trampoline_va, pdfw.assemble(fp_init_trampoline_va, fp_init_asm))
    pdfw.write_bytes(render_loop.fp_init_va,
        pdfw.assemble(render_loop.fp_init_va, string.format("b.w 0x%x", fp_init_trampoline_va)))
    pdfw.log(string.format("menu_button: installed scroll-offset row-start hook at %#x -> %#x",
        render_loop.fp_init_va, fp_init_trampoline_va))

    local label_iter_trampoline_va = pdfw.alloc(64, 4)
    local label_iter_asm = string.format([[
      movw r1, #%d
      movt r1, #%d
      ldrb r1, [r1]
      movw r3, #%d
      movt r3, #%d
      add.w r3, r3, r1, lsl #2
      %s
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(render_loop.label_table_va), u16_hi(render_loop.label_table_va),
        string.format("str %s", render_loop.label_iter_store_op_str),
        render_loop.label_iter_resume_va)
    pdfw.write_bytes(label_iter_trampoline_va, pdfw.assemble(label_iter_trampoline_va, label_iter_asm))
    pdfw.write_bytes(render_loop.label_iter_va,
        pdfw.assemble(render_loop.label_iter_va, string.format("b.w 0x%x", label_iter_trampoline_va)))
    pdfw.log(string.format("menu_button: installed scroll-offset label-iterator hook at %#x -> %#x",
        render_loop.label_iter_va, label_iter_trampoline_va))

    local bound_check_trampoline_va = pdfw.alloc(64, 4)
    local bound_check_asm = string.format([[
      movw r1, #%d
      movt r1, #%d
      ldrb r1, [r1]
      movw r3, #%d
      movt r3, #%d
      ldrb r3, [r3]
      adds r1, #%d
      cmp r1, r3
      it lt
      movlt r3, r1
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(count_va), u16_hi(count_va), VISIBLE_ROWS, render_loop.bound_check_resume_va)
    pdfw.write_bytes(bound_check_trampoline_va, pdfw.assemble(bound_check_trampoline_va, bound_check_asm))
    pdfw.write_bytes(render_loop.bound_check_va,
        pdfw.assemble(render_loop.bound_check_va, string.format("b.w 0x%x", bound_check_trampoline_va)))
    pdfw.log(string.format("menu_button: installed scroll-offset row-bound hook at %#x -> %#x",
        render_loop.bound_check_va, bound_check_trampoline_va))

    local label_consume = find_label_consume_site()
    local label_consume_trampoline_va = pdfw.alloc(96, 4)
    local label_consume_asm = string.format([[
      ldr r7, [r3], #4
      cmp.w fp, #%d
      blt done
      push {r0, r1, r2}
      movw r0, #%d
      movt r0, #%d
      ldrb r0, [r0]
      movw r1, #%d
      movt r1, #%d
      ldr.w r1, [r1]
      subs r0, r0, r1
      subs r0, fp, r0
      movw r2, #%d
      movt r2, #%d
      add.w r2, r2, r0, lsl #3
      ldr.w r7, [r2]
      pop {r0, r1, r2}
      done:
      b.w 0x%x
    ]], NATIVE_TABLE_CAPACITY,
        u16(count_va), u16_hi(count_va),
        u16(entries_count_va), u16_hi(entries_count_va),
        u16(entries_list_va), u16_hi(entries_list_va),
        label_consume.resume_va)
    pdfw.write_bytes(label_consume_trampoline_va, pdfw.assemble(label_consume_trampoline_va, label_consume_asm))
    pdfw.write_bytes(label_consume.read_va,
        pdfw.assemble(label_consume.read_va, string.format("b.w 0x%x", label_consume_trampoline_va)))
    pdfw.log(string.format("menu_button: installed beyond-capacity label-pointer hook at %#x -> %#x",
        label_consume.read_va, label_consume_trampoline_va))

    local idx_to_y = find_idx_to_y_site()
    local idx_to_y_trampoline_va = pdfw.alloc(64, 4)
    local idx_to_y_asm = string.format([[
      movw r1, #%d
      movt r1, #%d
      ldrb r1, [r1]
      subs r12, r0, r1
      movw r1, #%d
      movt r1, #%d
      rsb r2, r12, r12, lsl #5
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(idx_to_y.boundary_va), u16_hi(idx_to_y.boundary_va), idx_to_y.resume_va)
    pdfw.write_bytes(idx_to_y_trampoline_va, pdfw.assemble(idx_to_y_trampoline_va, idx_to_y_asm))
    pdfw.write_bytes(idx_to_y.entry_va,
        pdfw.assemble(idx_to_y.entry_va, string.format("b.w 0x%x", idx_to_y_trampoline_va)))
    pdfw.nop_thumb16(idx_to_y.entry_va + 4)
    pdfw.log(string.format("menu_button: installed scroll-offset index-to-Y hook at %#x -> %#x",
        idx_to_y.entry_va, idx_to_y_trampoline_va))

    -- Fix the highlight's scrolled-offset drift
    local separator_trampoline_va = pdfw.alloc(48, 4)
    local separator_asm = string.format([[
      cmp r1, r0
      bgt join
      movw r12, #%d
      movt r12, #%d
      ldrb r12, [r12]
      cmp r12, r1
      blt wide_gap
      adds r3, r2, #5
      b join
      wide_gap:
      adds r3, r2, #13
      join:
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA), idx_to_y.separator_resume_va)
    pdfw.write_bytes(separator_trampoline_va, pdfw.assemble(separator_trampoline_va, separator_asm))
    pdfw.write_bytes(idx_to_y.separator_check_va,
        pdfw.assemble(idx_to_y.separator_check_va, string.format("b.w 0x%x", separator_trampoline_va)))
    pdfw.nop_thumb16(idx_to_y.separator_check_va + 4)
    pdfw.nop_thumb16(idx_to_y.separator_check_va + 6)
    pdfw.log(string.format("menu_button: installed highlight separator-gap scroll fix at %#x -> %#x",
        idx_to_y.separator_check_va, separator_trampoline_va))

    local highlight_read = find_highlight_read_site()
    local highlight_read_trampoline_va = pdfw.alloc(48, 4)
    local highlight_read_asm = string.format([[
      movw r12, #%d
      movt r12, #%d
      ldrb r12, [r12]
      subs r12, r0, r12
      ldrsh.w r1, [r2, r12, lsl #1]
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA), highlight_read.resume_va)
    pdfw.write_bytes(highlight_read_trampoline_va, pdfw.assemble(highlight_read_trampoline_va, highlight_read_asm))
    pdfw.write_bytes(highlight_read.read_va,
        pdfw.assemble(highlight_read.read_va, string.format("b.w 0x%x", highlight_read_trampoline_va)))
    pdfw.log(string.format("menu_button: installed highlight-offset scroll-adjust hook at %#x -> %#x",
        highlight_read.read_va, highlight_read_trampoline_va))

    local move_selection = find_move_selection_site()
    local move_selection_trampoline_va = pdfw.alloc(160, 4)
    local move_selection_asm = string.format([[
      mov r4, r0
      movw r1, #%d
      movt r1, #%d
      ldrb r3, [r1]
      cmp r6, r3
      blt shift_up
      add.w r12, r3, #%d
      cmp r6, r12
      ble no_shift
      subs r2, r6, #%d
      strb r2, [r1]
      b check_transition
      shift_up:
      mov r2, r6
      strb r2, [r1]
      b check_transition
      no_shift:
      mov r2, r3
      check_transition:
      movw r12, #%d
      movt r12, #%d
      ldrb r12, [r12]
      cmp r3, r12
      movw r0, #0
      it lt
      movlt r0, #1
      cmp r2, r12
      movw r1, #0
      it lt
      movlt r1, #1
      cmp r0, r1
      beq done
      movw r3, #%d
      movt r3, #%d
      ldrb r3, [r3]
      cmp r3, r12
      bne done
      movw r12, #%d
      movt r12, #%d
      ldr r12, [r12]
      cmp r12, #0
      beq done
      movw r12, #%d
      movt r12, #%d
      movs r0, #1
      strb r0, [r12]
      done:
      mov r0, r6
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        VISIBLE_ROWS - 1, VISIBLE_ROWS - 1,
        u16(idx_to_y.boundary_va), u16_hi(idx_to_y.boundary_va),
        u16(CURRENT_SELECTED_ICON_INDEX_VA), u16_hi(CURRENT_SELECTED_ICON_INDEX_VA),
        u16(VOLUME_TOAST_BITMAP_VA), u16_hi(VOLUME_TOAST_BITMAP_VA),
        u16(VOLUME_TOAST_REDRAW_FLAG_VA), u16_hi(VOLUME_TOAST_REDRAW_FLAG_VA),
        move_selection.resume_va)
    pdfw.write_bytes(move_selection_trampoline_va, pdfw.assemble(move_selection_trampoline_va, move_selection_asm))
    pdfw.write_bytes(move_selection.hook_va,
        pdfw.assemble(move_selection.hook_va, string.format("b.w 0x%x", move_selection_trampoline_va)))
    pdfw.log(string.format("menu_button: installed edge-triggered scroll hook at %#x -> %#x",
        move_selection.hook_va, move_selection_trampoline_va))

    local clock_y = find_clock_y_count_site()
    local clock_y_trampoline_va = pdfw.alloc(48, 4)
    local clock_y_asm = string.format([[
      ldrb r1, [r1]
      ldrb r3, [r3]
      cmp r3, #%d
      it gt
      movgt r3, #%d
      b.w 0x%x
    ]], VISIBLE_ROWS, VISIBLE_ROWS, clock_y.resume_va)
    pdfw.write_bytes(clock_y_trampoline_va, pdfw.assemble(clock_y_trampoline_va, clock_y_asm))
    pdfw.write_bytes(clock_y.hook_va, pdfw.assemble(clock_y.hook_va, string.format("b.w 0x%x", clock_y_trampoline_va)))
    pdfw.log(string.format("menu_button: installed clock Y-position count clamp at %#x -> %#x",
        clock_y.hook_va, clock_y_trampoline_va))

    local branch_b_color = find_branch_b_color_site()
    local branch_b_color_trampoline_va = pdfw.alloc(48, 4)
    local branch_b_color_asm = string.format([[
      push {r0, r1}
      movw r0, #%d
      movt r0, #%d
      ldrb r0, [r0]
      movw r1, #%d
      movt r1, #%d
      ldrb r1, [r1]
      cmp r0, r1
      movw r8, #0
      it ge
      movge.w r8, #1
      pop {r0, r1}
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(idx_to_y.boundary_va), u16_hi(idx_to_y.boundary_va),
        branch_b_color.resume_va)
    pdfw.write_bytes(branch_b_color_trampoline_va, pdfw.assemble(branch_b_color_trampoline_va, branch_b_color_asm))
    pdfw.write_bytes(branch_b_color.hook_va,
        pdfw.assemble(branch_b_color.hook_va, string.format("b.w 0x%x", branch_b_color_trampoline_va)))
    pdfw.log(string.format("menu_button: installed volume-toast color override (placeholder branch) at %#x -> %#x",
        branch_b_color.hook_va, branch_b_color_trampoline_va))

    local branch_a_color = find_branch_a_color_site()
    local branch_a_color_trampoline_va = pdfw.alloc(48, 4)
    local branch_a_color_asm = string.format([[
      push {r0, r1}
      movw r0, #%d
      movt r0, #%d
      ldrb r0, [r0]
      movw r1, #%d
      movt r1, #%d
      ldrb r1, [r1]
      cmp r0, r1
      movw r8, #0
      it ge
      movge.w r8, #1
      pop {r0, r1}
      b.w 0x%x
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(idx_to_y.boundary_va), u16_hi(idx_to_y.boundary_va),
        branch_a_color.resume_va)
    pdfw.write_bytes(branch_a_color_trampoline_va, pdfw.assemble(branch_a_color_trampoline_va, branch_a_color_asm))
    pdfw.write_bytes(branch_a_color.hook_va,
        pdfw.assemble(branch_a_color.hook_va, string.format("b.w 0x%x", branch_a_color_trampoline_va)))
    pdfw.log(string.format("menu_button: installed volume-toast color override (data branch) at %#x -> %#x",
        branch_a_color.hook_va, branch_a_color_trampoline_va))

    local hook_va = find_hook_site()
    local hook_trampoline_va = pdfw.alloc(128, 4)
    local hook_asm = string.format([[
      push {r5, r8, sb}
      movw r1, #%d
      movt r1, #%d
      movs r2, #0
      strb r2, [r1]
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
      cmp r4, #%d
      bge skip_native_write
      ldr.w r2, [r12]
      str.w r2, [r7, r4, lsl #2]
      str.w r0, [r6, r4, lsl #2]
      skip_native_write:
      adds r4, #1
      strb r4, [r3]
      skip_add:
      adds sb, #1
      b outer_loop
      outer_done:
      pop {r5, r8, sb}
      pop.w {r3, r4, r5, r6, r7, r8, sb, pc}
    ]], u16(SCROLL_OFFSET_VA), u16_hi(SCROLL_OFFSET_VA),
        u16(entries_list_va), u16_hi(entries_list_va),
        u16(entries_count_va), u16_hi(entries_count_va),
        NATIVE_TABLE_CAPACITY)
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
