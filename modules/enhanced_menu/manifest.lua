local TRAMPOLINE_BYTES = 16

local main_bytes = pdfw.get_blob("main.bin")
local free_space_needed = #main_bytes + TRAMPOLINE_BYTES

pdfw.registry_ensure(free_space_needed)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()
local ram_pool = load(pdfw.get_blob("common/ram_pool.lua"))()

ram_pool.claim_pool()

local MAX_EXT_ENTRIES = 16
local ENTRY_SIZE = 40

local entries_list_va = pdfw.alloc(MAX_EXT_ENTRIES * ENTRY_SIZE, 4)
pdfw.write_bytes(entries_list_va, string.rep("\0", MAX_EXT_ENTRIES * ENTRY_SIZE))
local entries_count_va = pdfw.alloc(4, 4)
pdfw.write_u32(entries_count_va, 0)

pdfw.registry_register("enhanced_menu_items", 2, { entries_list_va, entries_count_va, MAX_EXT_ENTRIES, 0 })
pdfw.log(string.format(
    "enhanced_menu: registered enhanced_menu_items capability (entries_list=%#x entries_count=%#x max=%d)",
    entries_list_va, entries_count_va, MAX_EXT_ENTRIES))

local function custom_resolve(symbol)
    if symbol == "g_menuExtItemsList" then return entries_list_va end
    if symbol == "g_menuExtItemsCount" then return entries_count_va end
    return fw_symbols.resolve(symbol)
end
local resolve = ram_pool.make_resolve(custom_resolve)

local main_syms = load(pdfw.get_blob("main_symbols.lua"))()
local main = c_module.load_c_module(main_bytes, main_syms, resolve)

local menu_do_update_va = fw_symbols.resolve("menu_do_update_va")
local call_sites = pdfw.find_calls_to(menu_do_update_va)
if #call_sites == 0 then
    error("could not find any caller of menu_do_update -- this patch may not match your firmware build")
end
if #call_sites > 1 then
    error(string.format("menu_do_update has %d callers, expected exactly 1", #call_sites))
end
local call_site_va = call_sites[1]
local call_insn = pdfw.disasm(call_site_va, 4)[1]
local resume_va = call_insn.address + call_insn.size

local trampoline_va = pdfw.alloc(16, 4)
pdfw.write_bytes(trampoline_va, pdfw.assemble(trampoline_va, string.format([[
    push {lr}
    bl 0x%x
    pop {lr}
    b.w 0x%x
]], main.menu_render_frame, resume_va)))

pdfw.write_bytes(call_site_va, pdfw.assemble(call_site_va, string.format("b.w 0x%x", trampoline_va)))

pdfw.log(string.format(
    "enhanced_menu: redirected menu_do_update call at 0x%x -> trampoline 0x%x -> menu_render_frame 0x%x",
    call_site_va, trampoline_va, main.menu_render_frame))

local create_menu_item_va = fw_symbols.resolve("pc_menuItem_new") & ~1

pdfw.write_bytes(create_menu_item_va, pdfw.assemble(create_menu_item_va, string.format(
    "b.w 0x%x", main.lua_create_menu_item_hook)))

pdfw.log(string.format(
    "enhanced_menu: redirected pc_menuItem_new entry at 0x%x -> lua_create_menu_item_hook 0x%x",
    create_menu_item_va, main.lua_create_menu_item_hook))

local remove_menu_item_va = fw_symbols.resolve("pc_removeMenuItem") & ~1
pdfw.write_bytes(remove_menu_item_va, pdfw.assemble(remove_menu_item_va, string.format(
    "b.w 0x%x", main.lua_remove_menu_item_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected pc_removeMenuItem entry at 0x%x -> lua_remove_menu_item_hook 0x%x",
    remove_menu_item_va, main.lua_remove_menu_item_hook))

local remove_all_menu_items_va = fw_symbols.resolve("pc_removeAllMenuItems") & ~1
pdfw.write_bytes(remove_all_menu_items_va, pdfw.assemble(remove_all_menu_items_va, string.format(
    "b.w 0x%x", main.lua_remove_all_menu_items_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected pc_removeAllMenuItems entry at 0x%x -> lua_remove_all_menu_items_hook 0x%x",
    remove_all_menu_items_va, main.lua_remove_all_menu_items_hook))

local get_menu_items_va = fw_symbols.resolve("pc_getMenuItems") & ~1
pdfw.write_bytes(get_menu_items_va, pdfw.assemble(get_menu_items_va, string.format(
    "b.w 0x%x", main.lua_get_menu_items_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected pc_getMenuItems entry at 0x%x -> lua_get_menu_items_hook 0x%x",
    get_menu_items_va, main.lua_get_menu_items_hook))

local add_menu_item_va = fw_symbols.resolve("addMenuItem") & ~1
pdfw.write_bytes(add_menu_item_va, pdfw.assemble(add_menu_item_va, string.format(
    "b.w 0x%x", main.capi_add_menu_item_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected addMenuItem entry at 0x%x -> capi_add_menu_item_hook 0x%x",
    add_menu_item_va, main.capi_add_menu_item_hook))

local add_checkmark_menu_item_va = fw_symbols.resolve("addCheckmarkMenuItem") & ~1
pdfw.write_bytes(add_checkmark_menu_item_va, pdfw.assemble(add_checkmark_menu_item_va, string.format(
    "b.w 0x%x", main.capi_add_checkmark_menu_item_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected addCheckmarkMenuItem entry at 0x%x -> capi_add_checkmark_menu_item_hook 0x%x",
    add_checkmark_menu_item_va, main.capi_add_checkmark_menu_item_hook))

local add_options_menu_item_va = fw_symbols.resolve("addOptionsMenuItem") & ~1
pdfw.write_bytes(add_options_menu_item_va, pdfw.assemble(add_options_menu_item_va, string.format(
    "b.w 0x%x", main.capi_add_options_menu_item_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected addOptionsMenuItem entry at 0x%x -> capi_add_options_menu_item_hook 0x%x",
    add_options_menu_item_va, main.capi_add_options_menu_item_hook))

local capi_remove_menu_item_va = fw_symbols.resolve("removeMenuItem") & ~1
pdfw.write_bytes(capi_remove_menu_item_va, pdfw.assemble(capi_remove_menu_item_va, string.format(
    "b.w 0x%x", main.capi_remove_menu_item_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected removeMenuItem entry at 0x%x -> capi_remove_menu_item_hook 0x%x",
    capi_remove_menu_item_va, main.capi_remove_menu_item_hook))

local capi_remove_all_menu_items_va = fw_symbols.resolve("removeAllMenuItems") & ~1
pdfw.write_bytes(capi_remove_all_menu_items_va, pdfw.assemble(capi_remove_all_menu_items_va, string.format(
    "b.w 0x%x", main.capi_remove_all_menu_items_hook)))
pdfw.log(string.format(
    "enhanced_menu: redirected removeAllMenuItems entry at 0x%x -> capi_remove_all_menu_items_hook 0x%x",
    capi_remove_all_menu_items_va, main.capi_remove_all_menu_items_hook))
