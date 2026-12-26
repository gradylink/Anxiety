local main_bytes = pdfw.get_blob("main.bin")
local free_space_needed = #main_bytes + 512

pdfw.registry_ensure(free_space_needed)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()
local ram_pool = load(pdfw.get_blob("common/ram_pool.lua"))()
local enhanced_menu_api = load(pdfw.get_blob("common/enhanced_menu_api.lua"))()

ram_pool.claim_pool()

local demo_checkbox_value_va = pdfw.alloc_ram(4, 4)
local demo_list_value_va = pdfw.alloc_ram(4, 4)

local function custom_resolve(symbol)
    if symbol == "g_demoCheckboxValue" then return demo_checkbox_value_va end
    if symbol == "g_demoListValue" then return demo_list_value_va end
    return fw_symbols.resolve(symbol)
end
local resolve = ram_pool.make_resolve(custom_resolve)

local main_syms = load(pdfw.get_blob("main_symbols.lua"))()
local main = c_module.load_c_module(main_bytes, main_syms, resolve)

enhanced_menu_api.add_action_entry { label = "Demo Action", on_confirm_va = main.demo_action_confirm }
enhanced_menu_api.add_checkbox_entry {
    label = "Demo Checkbox",
    value_ptr = demo_checkbox_value_va,
}
enhanced_menu_api.add_list_entry {
    label = "Demo List",
    value_ptr = demo_list_value_va,
    labels = { "Low", "Mid", "High" },
}
enhanced_menu_api.add_action_entry { label = "Demo Action 2", on_confirm_va = main.demo_action2_confirm }

enhanced_menu_api.add_action_entry {
    label = "Demo Before Screenshot",
    on_confirm_va = main.demo_before_screenshot_confirm,
    anchor_label = "screenshot",
    anchor_position = "before",
    visibility = "game",
}
enhanced_menu_api.add_action_entry {
    label = "Demo Launcher Only",
    on_confirm_va = main.demo_launcher_only_confirm,
    visibility = "launcher",
}
enhanced_menu_api.add_action_entry {
    label = "Demo Game Only",
    on_confirm_va = main.demo_game_only_confirm,
    visibility = "game",
}

pdfw.log("menu_ext_demo: added 7 demo entries via enhanced_menu_api")
