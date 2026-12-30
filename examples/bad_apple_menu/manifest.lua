local main_bytes = pdfw.get_blob("main.bin")
local free_space_needed = #main_bytes + 512

pdfw.registry_ensure(free_space_needed)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()
local ram_pool = load(pdfw.get_blob("common/ram_pool.lua"))()
local enhanced_menu_api = load(pdfw.get_blob("common/enhanced_menu_api.lua"))()

ram_pool.claim_pool()

local resolve = ram_pool.make_resolve(fw_symbols.resolve)

local main_syms = load(pdfw.get_blob("main_symbols.lua"))()
local main = c_module.load_c_module(main_bytes, main_syms, resolve)

enhanced_menu_api.add_action_entry { label = "bad apple", on_confirm_va = main.on_bad_apple_button }
pdfw.log("bad_apple_menu: added \"bad apple\" button via enhanced_menu_items")

local headMatches = pdfw.find_instructions({
    "ldr r3, [pc, #?]",
    "b.n 0x1006",
})
local tailMatches, tailOffsets = pdfw.find_instructions({
    "ldrb r3, [r3, #0]",
    "str r3, [sp, #0x9c]",
    "tst.w r3, #0x22",
})

local hook_va = nil
for _, head in ipairs(headMatches) do
    for _, tail in ipairs(tailMatches) do
        if head + 8 == tail then
            if hook_va ~= nil then
                error("menu_render_frame's icon-row-flags load is ambiguous (multiple head/tail matches line up)")
            end
            hook_va = head
        end
    end
end
if hook_va == nil then
    error(
        "could not find enhanced_menu's menu_render_frame icon-row-flags load -- this patch may not match the installed enhanced_menu build")
end
local tail_va = hook_va + 8                     -- ldrb r3, [r3, #0]
local resume_ldrb_va = tail_va + tailOffsets[1] -- ldrb r3, [r3, #0]
local resume_str_va = tail_va + tailOffsets[2]  -- str r3, [sp, #0x9c]

local icon_row_flags_ptr = pdfw.read_u32(hook_va + 4)
local active_flag_va = resolve("__anxiety_ram_badAppleActive_1")

local function lo16(v) return v & 0xffff end
local function hi16(v) return (v >> 16) & 0xffff end

local trampoline_va = pdfw.alloc(48, 4)
local inactive_bytes = pdfw.assemble(trampoline_va, string.format([[
    movw r3, #%d
    movt r3, #%d
    b.w 0x%x
]], lo16(icon_row_flags_ptr), hi16(icon_row_flags_ptr), resume_ldrb_va))
pdfw.write_bytes(trampoline_va, inactive_bytes)

local entry_va = trampoline_va + #inactive_bytes
local skip_fallback_va = entry_va + 18
local entry_bytes = pdfw.assemble(entry_va, string.format([[
    movw r3, #%d
    movt r3, #%d
    ldrb r3, [r3, #0]
    cmp r3, #0
    bne.n 0x%x
    b.w 0x%x
    ldr r0, [sp, #0x20]
    bl 0x%x
    movs r3, #0
    b.w 0x%x
]], lo16(active_flag_va), hi16(active_flag_va), skip_fallback_va, trampoline_va, main.bad_apple_render_hook,
    resume_str_va))
pdfw.write_bytes(entry_va, entry_bytes)

pdfw.write_bytes(hook_va, pdfw.assemble(hook_va, string.format("b.w 0x%x", entry_va)))

pdfw.log(string.format(
    "bad_apple_menu: redirected menu_render_frame's icon-row-flags load at 0x%x -> trampoline 0x%x (resume ldrb=0x%x str=0x%x)",
    hook_va, entry_va, resume_ldrb_va, resume_str_va))
