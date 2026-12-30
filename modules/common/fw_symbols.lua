-- Shared collection of symbols that are not included in symbols.db and may be needed in multiple patches, intended for use with the C API.

local M = {}

local function memoize(finder)
    local cache = nil
    local done = false
    return function()
        if not done then
            cache = finder()
            done = true
        end
        return cache
    end
end

local SYMBOL_GROUPS = {}

local function register_group(finder, functions, datas)
    local get = memoize(finder)
    for _, name in ipairs(functions or {}) do
        SYMBOL_GROUPS[name] = { get = get, is_function = true }
    end
    for _, name in ipairs(datas or {}) do
        SYMBOL_GROUPS[name] = { get = get, is_function = false }
    end
    return get
end

local build_symbol_indexes = memoize(function()
    local by_base = {}
    local by_sanitized = {}
    for _, full_name in ipairs(pdfw.list_symbols()) do
        local base = string.match(full_name, "::([^:]+)$") or full_name
        if by_base[base] then
            by_base[base] = false
        elseif by_base[base] == nil then
            by_base[base] = full_name
        end
        local sanitized = string.gsub(string.gsub(full_name, "::", "_"), "%-", "_")
        by_sanitized[sanitized] = full_name
    end
    return { by_base = by_base, by_sanitized = by_sanitized }
end)

local function resolve_real_name(symbol)
    local indexes = build_symbol_indexes()
    local full_name = indexes.by_base[symbol]
    if full_name == false then full_name = nil end
    return full_name or indexes.by_sanitized[symbol]
end

local function branch_target(insn)
    local imm = string.match(insn.op_str, "#(0x%x+)$")
    if not imm then return nil end
    return tonumber(imm)
end

local function literal_pool_value(insn)
    local imm = tonumber(string.match(insn.op_str, "#(0x%x+)"))
    if not imm then imm = tonumber(string.match(insn.op_str, "#(%d+)")) end
    if not imm then return nil end
    local base = (insn.address - (insn.address % 4)) + 4
    return pdfw.read_u32(base + imm)
end


local function find_dim_overlay()
    local matches = pdfw.find_instructions({
        "vmov.f32 s0, #5.000000e-01",
        "movs r1, #0xc8",
    })
    if #matches == 0 then
        error(
            "could not find menu_fillRectWithDitheredGray's idle-state call site -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu_fillRectWithDitheredGray's idle-state call site is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 0x20)
    local dim_intensity_addr = nil
    for _, ins in ipairs(insns) do
        if not dim_intensity_addr and ins.mnemonic == "ldr" and ins.op_str:match("^r7, %[pc") then
            dim_intensity_addr = literal_pool_value(ins)
        end
    end
    if not dim_intensity_addr then
        error(
            "could not find the live dim-intensity read following menu_fillRectWithDitheredGray's idle-state call site")
    end
    return { menuDimIntensity = dim_intensity_addr }
end

register_group(find_dim_overlay, {}, { "menuDimIntensity" })

local function find_render_frame_symbols()
    local menu_do_update_va = pdfw.find_symbol("menu::do_update")
    if not menu_do_update_va then
        error("menu_do_update requires --symbols <symbols.db> (no real name resolved)")
    end

    local entry = pdfw.disasm(menu_do_update_va, 0x70)
    local menu_icon_row_flags_addr = nil
    for _, ins in ipairs(entry) do
        if ins.mnemonic == "ldr" and ins.op_str:match("^r4, %[pc") then
            menu_icon_row_flags_addr = literal_pool_value(ins)
        end
    end
    local menu_close_flag_addr = literal_pool_value(entry[4])
    local menu_transition_phase_addr = literal_pool_value(entry[32])

    local vdiv_matches = pdfw.find_instructions({ "vdiv.f32 s0, s0, s15" })
    table.sort(vdiv_matches)
    local block_va = nil
    for _, va in ipairs(vdiv_matches) do
        if va > menu_do_update_va and va < menu_do_update_va + 0x400 then
            block_va = va
            break
        end
    end
    if not block_va then
        error(
            "could not find menu_do_update's ctx/transition-draw block -- this patch may not match your firmware build")
    end
    local blk = pdfw.disasm(block_va, 0xd0)

    local menu_toast_mode_addr = literal_pool_value(blk[4])
    local menu_slide_position_addr = literal_pool_value(blk[27])
    local menu_bg_panel_descriptor_addr = literal_pool_value(blk[29])
    local menu_panel_x_base_addr = literal_pool_value(blk[35])

    local polygon_setup_matches = pdfw.find_instructions({
        "ldr r3, [pc, #?]",
        "str r4, [sp, #0x7c]",
        "ldrsh.w r3, [r3]",
        "str r4, [sp]",
        "str r3, [sp, #0x80]",
        "mov.w r3, #0x3e8",
        "str r4, [sp, #0x94]",
        "strd r7, r3, [sp, #0x84]",
        "strd r7, r3, [sp, #0x8c]",
        "movs r3, #1",
    })
    if #polygon_setup_matches == 0 then
        error(
            "could not find the diagonal-quad polygon-draw setup -- this patch may not match your firmware build")
    end
    if #polygon_setup_matches > 1 then
        error(string.format("the diagonal-quad polygon-draw setup is ambiguous (%d matches)", #polygon_setup_matches))
    end
    local polygon_setup = pdfw.disasm(polygon_setup_matches[1], 0x20)
    local icon_row_slide_position_addr = literal_pool_value(polygon_setup[1])

    if not (menu_close_flag_addr and menu_icon_row_flags_addr
            and menu_toast_mode_addr
            and menu_slide_position_addr and menu_bg_panel_descriptor_addr
            and menu_panel_x_base_addr and menu_transition_phase_addr
            and icon_row_slide_position_addr)
    then
        error(
            "menu_do_update's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        menu_do_update_va = menu_do_update_va,
        menu_do_update = menu_do_update_va,
        menuCloseFlag = menu_close_flag_addr,
        menuIconRowFlags = menu_icon_row_flags_addr,
        menuToastMode = menu_toast_mode_addr,
        menuSlidePosition = menu_slide_position_addr,
        menuBgPanelDescriptor = menu_bg_panel_descriptor_addr,
        menuPanelXBase = menu_panel_x_base_addr,
        menuTransitionPhase = menu_transition_phase_addr,
        iconRowSlidePosition = icon_row_slide_position_addr,
    }
end

register_group(find_render_frame_symbols,
    {
        "menu_do_update",
    },
    {
        "menu_do_update_va",
        "menuCloseFlag",
        "menuIconRowFlags",
        "menuToastMode",
        "menuSlidePosition",
        "menuBgPanelDescriptor",
        "menuPanelXBase",
        "menuTransitionPhase",
        "iconRowSlidePosition",
    }
)

local function find_crank_scroll_symbols()
    local matches = pdfw.find_instructions({
        "bl #?",
        "ldr r3, [pc, #?]",
        "vldr s15, [r3]",
        "vadd.f32 s0, s0, s15",
        "vldr s15, [pc, #?]",
        "vcmpe.f32 s0, s15",
        "vstr s0, [r3]",
        "vmrs apsr_nzcv, fpscr",
        "ble #?",
        "movs r2, #0",
        "str r2, [r3]",
        "bl #?",
    })
    if #matches == 0 then
        error(
            "could not find menu_do_update's crank-scroll accumulator block -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format(
            "menu_do_update's crank-scroll accumulator block is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 40)
    local crank_scroll_accumulator_addr = literal_pool_value(insns[2])
    if not crank_scroll_accumulator_addr then
        error("could not resolve crankScrollAccumulator -- this patch may not match your firmware build")
    end
    return {
        crankScrollAccumulator = crank_scroll_accumulator_addr,
    }
end

register_group(find_crank_scroll_symbols, {}, { "crankScrollAccumulator" })

local function find_battery_getter()
    local matches = pdfw.find_instructions({
        "ldr r3, [pc, #8]",
        "vldr s0, [r3, #0xc]",
        "bx lr",
    })
    if #matches == 0 then
        error("could not find the battery-percent getter -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the battery-percent getter is ambiguous (%d matches)", #matches))
    end
    return { GetBatteryPercent = matches[1] }
end

register_group(find_battery_getter, { "GetBatteryPercent" }, {})

local function find_clock_battery_symbols()
    local matches = pdfw.find_instructions({
        "strh r2, [r3, #4]",
        "ldr r2, [pc, #?]",
        "tst.w r3, #0x24",
        "ldrsh.w r8, [r2]",
    })
    if #matches == 0 then
        error(
            "could not find the clock/battery status-bar block -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the clock/battery status-bar block is ambiguous (%d matches)", #matches))
    end
    local blk = pdfw.disasm(matches[1], 0x140)

    local time_fetch_va = branch_target(blk[18])
    local hour_fmt_addr = literal_pool_value(blk[26])
    local font_ptr_holder_addr = literal_pool_value(blk[33])
    local minute_show_flag_addr = literal_pool_value(blk[48])
    local colon_str_addr = literal_pool_value(blk[53])
    local minute_fmt_addr = literal_pool_value(blk[70])
    local battery_icon_handle_addr = literal_pool_value(blk[106])
    local battery_percent_addr = literal_pool_value(blk[109])
    local battery_scroll_idle_addr = literal_pool_value(blk[111])

    if not (time_fetch_va and hour_fmt_addr and font_ptr_holder_addr
            and minute_show_flag_addr and colon_str_addr
            and minute_fmt_addr and battery_icon_handle_addr
            and battery_percent_addr and battery_scroll_idle_addr)
    then
        error(
            "the clock/battery status-bar block's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        GetTime = time_fetch_va,
        hourFormatStr = hour_fmt_addr,
        minuteFormatStr = minute_fmt_addr,
        colonStr = colon_str_addr,
        statusBarFontHandle = font_ptr_holder_addr,
        minuteShowFlag = minute_show_flag_addr,
        batteryIconHandle = battery_icon_handle_addr,
        batteryPercent = battery_percent_addr,
        batteryScrollIdle = battery_scroll_idle_addr,
    }
end

register_group(find_clock_battery_symbols,
    {
        "GetTime",
    },
    {
        "hourFormatStr",
        "minuteFormatStr",
        "colonStr",
        "statusBarFontHandle",
        "minuteShowFlag",
        "batteryIconHandle",
        "batteryPercent",
        "batteryScrollIdle",
    }
)

local function find_volume_bar_symbols()
    local matches = pdfw.find_instructions({
        "ldr r3, [pc, #?]",
        "str r3, [sp, #0x34]",
        "ldr r2, [sp, #0x34]",
        "add.w sl, r4, r4, lsl #2",
        "ldrb r3, [r2], #1",
        "str r2, [sp, #0x34]",
        "cmp r3, #0",
    })
    if #matches == 0 then
        error("could not find the volume-toast bars loop -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the volume-toast bars loop is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 4)
    local addr = literal_pool_value(insns[1])
    if not addr then
        error("could not resolve volumeBarLevels -- this patch may not match your firmware build")
    end
    return { volumeBarLevels = addr }
end

register_group(find_volume_bar_symbols, {}, { "volumeBarLevels" })

local function find_system_volume_symbols()
    local str_matches = pdfw.find_bytes("getSystemVolume")
    if #str_matches == 0 then
        error("could not find the 'getSystemVolume' string -- this patch may not match your firmware build")
    end
    if #str_matches > 1 then
        error(string.format("'getSystemVolume' string is ambiguous (%d matches)", #str_matches))
    end
    local str_va = str_matches[1]

    local ptr_matches = pdfw.find_pointer(str_va)
    if #ptr_matches == 0 then
        error("could not find the Lua C-API registration record for getSystemVolume")
    end
    if #ptr_matches > 1 then
        error(string.format("getSystemVolume registration record is ambiguous (%d matches)", #ptr_matches))
    end
    local lua_getter_va = pdfw.read_u32(ptr_matches[1] + 4)
    lua_getter_va = lua_getter_va - (lua_getter_va % 2)

    local insns = pdfw.disasm(lua_getter_va, 10)
    if not (insns[1] and insns[1].mnemonic == "push"
            and insns[2] and insns[2].mnemonic == "mov"
            and insns[3] and insns[3].mnemonic == "bl")
    then
        error("Lua_getSystemVolume has an unexpected shape -- this patch may not match your firmware build")
    end
    local raw_getter_va = branch_target(insns[3])
    if not raw_getter_va then
        error("could not resolve the raw system-volume getter's bl target")
    end

    local raw_insns = pdfw.disasm(raw_getter_va, 8)
    if not (raw_insns[1] and raw_insns[1].mnemonic == "ldr"
            and raw_insns[2] and raw_insns[2].mnemonic == "ldrb" and raw_insns[2].op_str == "r0, [r3]")
    then
        error("raw system-volume getter has an unexpected shape -- this patch may not match your firmware build")
    end
    local addr = literal_pool_value(raw_insns[1])
    if not addr then
        error("could not resolve rawSystemVolume's address")
    end
    return { rawSystemVolume = addr }
end

register_group(find_system_volume_symbols, {}, { "rawSystemVolume" })

local function find_uptime_ticks_symbol()
    local pc_current_time_millis_va = pdfw.find_symbol(resolve_real_name("pc_currentTimeMillis") or "pc_currentTimeMillis")
    if not pc_current_time_millis_va then
        error("GetUptimeTicks requires --symbols <symbols.db> (no real name resolved for pc_currentTimeMillis)")
    end

    local insns = pdfw.disasm(pc_current_time_millis_va, 10)
    if not (insns[1] and insns[1].mnemonic == "push"
            and insns[2] and insns[2].mnemonic == "mov"
            and insns[3] and insns[3].mnemonic == "bl")
    then
        error("pc_currentTimeMillis has an unexpected shape -- this patch may not match your firmware build")
    end
    local raw_getter_va = branch_target(insns[3])
    if not raw_getter_va then
        error("could not resolve pc_currentTimeMillis's underlying tick-counter bl target")
    end

    return { GetUptimeTicks = raw_getter_va }
end

register_group(find_uptime_ticks_symbol, { "GetUptimeTicks" }, {})

local function find_menu_item_list_symbols()
    local MENU_ITEM_LIST_PROLOGUE = {
        "ldr r3, [pc, #?]",
        "vmov s17, r0",
        "mov.w fp, #0",
        "str r3, [sp, #0x34]",
        "movs r6, #5",
        "ldr r3, [pc, #?]",
        "str r3, [sp, #0x30]",
        "ldr r3, [pc, #?]",
        "ldrb r3, [r3]",
        "cmp fp, r3",
    }
    local matches = pdfw.find_instructions(MENU_ITEM_LIST_PROLOGUE)
    if #matches == 0 then
        error(
            "could not find the menu-item-list draw loop's prologue -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the menu-item-list draw loop's prologue is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 0x1a0)

    local row_x_cache_addr = literal_pool_value(insns[1])
    local item_label_ptrs_addr = literal_pool_value(insns[6])
    local item_count_addr = literal_pool_value(insns[8])
    local dynamic_boundary_addr = literal_pool_value(insns[69])
    local item_list_ptr_addr = literal_pool_value(insns[73])
    local default_font_addr = literal_pool_value(insns[98])
    local checkmark_checked_addr = literal_pool_value(insns[142])
    local checkmark_unchecked_addr = literal_pool_value(insns[143])

    if not (insns[69].mnemonic == "ldr" and insns[69].op_str:match("^r3, %[pc")
            and insns[73].mnemonic == "ldr" and insns[73].op_str:match("^r3, %[pc")
            and insns[98].mnemonic == "ldrge" and insns[98].op_str:match("^r3, %[pc")
            and insns[142].mnemonic == "ldrgt" and insns[142].op_str:match("^r1, %[pc")
            and insns[143].mnemonic == "ldrle" and insns[143].op_str:match("^r1, %[pc"))
    then
        error(
            "the menu-item-list draw loop's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    if not (row_x_cache_addr and item_label_ptrs_addr and item_count_addr
            and dynamic_boundary_addr and item_list_ptr_addr and default_font_addr
            and checkmark_checked_addr and checkmark_unchecked_addr)
    then
        error("could not resolve one or more menu-item-list globals -- this patch may not match your firmware build")
    end

    return {
        menuItemRowXCache = row_x_cache_addr,
        menuItemLabelPtrs = item_label_ptrs_addr,
        menuItemCount = item_count_addr,
        iconDynamicBoundary = dynamic_boundary_addr,
        menuItemListPtr = item_list_ptr_addr,
        menuDefaultListFont = default_font_addr,
        checkmarkIconChecked = checkmark_checked_addr,
        checkmarkIconUnchecked = checkmark_unchecked_addr,
    }
end

register_group(find_menu_item_list_symbols,
    {},
    {
        "menuItemRowXCache",
        "menuItemLabelPtrs",
        "menuItemCount",
        "iconDynamicBoundary",
        "menuItemListPtr",
        "menuDefaultListFont",
        "checkmarkIconChecked",
        "checkmarkIconUnchecked",
    }
)

local function find_menu_selection_symbols()
    local dec_va = pdfw.find_symbol("menu::selectPreviousMenuItem")
    if not dec_va then
        error("menu_selectPreviousMenuItem requires --symbols <symbols.db> (no real name resolved)")
    end
    local dec_insns = pdfw.disasm(dec_va, 8)
    local highlighted_index_addr = literal_pool_value(dec_insns[2])
    if not highlighted_index_addr then
        error("could not resolve menuHighlightedIndex -- this patch may not match your firmware build")
    end

    local dec_full_insns = pdfw.disasm(dec_va, 64)
    local nav_auto_repeat_debounce_addr = literal_pool_value(dec_full_insns[10])
    if not nav_auto_repeat_debounce_addr then
        error("could not resolve navAutoRepeatDebounce -- this patch may not match your firmware build")
    end

    local dispatch_matches = pdfw.find_instructions({
        "ldr r3, [pc, #?]",
        "ldrb r2, [r3]",
        "ldr r3, [pc, #?]",
        "ldr.w r3, [r3, r2, lsl #2]",
    })
    if #dispatch_matches == 0 then
        error("could not find the confirm-dispatch call site -- this patch may not match your firmware build")
    end
    if #dispatch_matches > 1 then
        error(string.format("the confirm-dispatch call site is ambiguous (%d matches)", #dispatch_matches))
    end
    local dispatch_insns = pdfw.disasm(dispatch_matches[1], 12)
    local dispatch_idx_ptr = literal_pool_value(dispatch_insns[1])
    local dispatch_table_base = literal_pool_value(dispatch_insns[3])
    if not dispatch_idx_ptr or not dispatch_table_base then
        error("could not resolve the confirm-dispatch table -- this patch may not match your firmware build")
    end
    if dispatch_idx_ptr ~= highlighted_index_addr then
        error(
            "confirm-dispatch table's index pointer doesn't match menuHighlightedIndex -- this patch may not match your firmware build")
    end

    return {
        menuHighlightedIndex = highlighted_index_addr,
        menu_selectPreviousMenuItem = dec_va,
        confirmDispatchTable = dispatch_table_base,
        navAutoRepeatDebounce = nav_auto_repeat_debounce_addr,
    }
end

register_group(
    find_menu_selection_symbols,
    { "menu_selectPreviousMenuItem" },
    { "menuHighlightedIndex", "confirmDispatchTable", "navAutoRepeatDebounce" }
)

local function find_selection_slide_symbols()
    local move_selection_va = pdfw.find_symbol("menu::animateSelection")
    if not move_selection_va then
        error("menu_animateSelection requires --symbols <symbols.db> (no real name resolved)")
    end
    local insns = pdfw.disasm(move_selection_va, 100)

    local slide_y_addr = literal_pool_value(insns[10])
    local slide_phase_addr = literal_pool_value(insns[30])
    if not slide_y_addr then
        error("could not resolve menuSlideY -- this patch may not match your firmware build")
    end
    if not slide_phase_addr then
        error("could not resolve menuSlidePhase -- this patch may not match your firmware build")
    end

    return {
        menu_animateSelection = move_selection_va,
        menuSlideY = slide_y_addr,
        menuSlidePhase = slide_phase_addr,
    }
end

register_group(
    find_selection_slide_symbols,
    { "menu_animateSelection" },
    { "menuSlideY", "menuSlidePhase" }
)

local function find_periodic_status_check()
    local matches = pdfw.find_instructions({
        "ldr r5, [pc, #?]",
        "ldr r3, [r5]",
        "cmp r3, #0",
        "bne.w ?",
        "bl ?",
        "movs r3, #0x14",
        "str r3, [r5]",
    })
    if #matches == 0 then
        error(
            "could not find the PeriodicStatusCheck debounce call site -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the PeriodicStatusCheck debounce call site is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 32)
    local counter_addr = literal_pool_value(insns[1])
    if not counter_addr then
        error("could not resolve iconRowStatusCheckCounter -- this patch may not match your firmware build")
    end
    return {
        iconRowStatusCheckCounter = counter_addr,
    }
end

register_group(find_periodic_status_check,
    {},
    { "iconRowStatusCheckCounter" }
)

local function find_tick_state_symbols()
    local matches = pdfw.find_instructions({
        "push {r3, r4, r5, lr}",
        "ldr r3, [pc, #?]",
        "ldrb r3, [r3]",
        "cmp r3, #0",
        "beq #?",
        "ldr r5, [pc, #?]",
        "ldrb r2, [r5]",
        "cbz r2, #?",
        "bl ?",
        "ldr r3, [pc, #?]",
        "ldr r0, [r3]",
        "cbz r0, #?",
        "bl ?",
        "ldr r3, [pc, #?]",
        "ldrb r3, [r3]",
        "cbz r3, #?",
        "bl ?",
    })
    if #matches == 0 then
        error("could not find SystemMenu_Tick's state-flag prologue -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_Tick's state-flag prologue is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 64)
    local menu_active_addr = literal_pool_value(insns[2])
    local needs_render_addr = literal_pool_value(insns[6])
    local teardown_flag2_addr = literal_pool_value(insns[14])
    if not menu_active_addr or not needs_render_addr or not teardown_flag2_addr then
        error("could not resolve SystemMenu_Tick's state flags -- this patch may not match your firmware build")
    end
    return {
        menuActive = menu_active_addr,
        needsRender = needs_render_addr,
        menuTeardownFlag2 = teardown_flag2_addr,
    }
end

register_group(find_tick_state_symbols,
    {},
    { "menuActive", "needsRender", "menuTeardownFlag2" }
)

local function find_screenshot_flash_symbols()
    local anchor_va = pdfw.find_symbol("menu::pd_exitMenu")
    if not anchor_va then
        error("screenshotFlashActive requires --symbols <symbols.db> (no real name resolved for its anchor)")
    end
    local insns = pdfw.disasm(anchor_va, 48)
    local flash_active_addr = literal_pool_value(insns[8])
    if not flash_active_addr then
        error("could not resolve screenshotFlashActive -- this patch may not match your firmware build")
    end
    return { screenshotFlashActive = flash_active_addr }
end

register_group(find_screenshot_flash_symbols, {}, { "screenshotFlashActive" })

local function find_selection_highlight_symbols()
    local highlight_va = pdfw.find_symbol("menu::drawSelectionRect")
    if not highlight_va then
        error("menu_drawSelectionRect requires --symbols <symbols.db> (no real name resolved)")
    end
    local insns = pdfw.disasm(highlight_va, 16)
    local nav_gate_addr = literal_pool_value(insns[3])
    if not nav_gate_addr then
        error("could not resolve iconRowNavGate -- this patch may not match your firmware build")
    end
    return { menu_drawSelectionRect = highlight_va, iconRowNavGate = nav_gate_addr }
end

register_group(find_selection_highlight_symbols, { "menu_drawSelectionRect" }, { "iconRowNavGate" })

local function find_create_menu_item_symbols()
    local create_menu_item_va = pdfw.find_symbol("PCLua-menu::pc_menuItem_new")
    if not create_menu_item_va then
        error("pc_menuItem_new requires --symbols <symbols.db> (no real name resolved)")
    end
    local insns = pdfw.disasm(create_menu_item_va, 0x198)

    local lua_registry_index = literal_pool_value(insns[52])
    local item_userdata_type_tag = literal_pool_value(insns[58])
    local current_lua_state_addr = literal_pool_value(insns[90])
    local options_not_table_error = literal_pool_value(insns[72])
    local options_needs_two_entries_error = literal_pool_value(insns[124])
    local cap_or_not_ready_error = literal_pool_value(insns[156])

    if not (lua_registry_index and item_userdata_type_tag and current_lua_state_addr
            and options_not_table_error and options_needs_two_entries_error
            and cap_or_not_ready_error)
    then
        error(
            "pc_menuItem_new's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        pc_menuItem_new = create_menu_item_va,
        LUA_REGISTRYINDEX = lua_registry_index,
        menuItemUserdataTypeTag = item_userdata_type_tag,
        currentLuaState = current_lua_state_addr,
        menuOptionsNotTableError = options_not_table_error,
        menuOptionsNeedsTwoEntriesError = options_needs_two_entries_error,
        menuCapOrNotReadyError = cap_or_not_ready_error,
    }
end

register_group(find_create_menu_item_symbols,
    {
        "pc_menuItem_new",
    },
    {
        "LUA_REGISTRYINDEX", "menuItemUserdataTypeTag", "currentLuaState",
        "menuOptionsNotTableError", "menuOptionsNeedsTwoEntriesError", "menuCapOrNotReadyError",
    }
)

local function find_menu_secondary_bg_symbols()
    local matches = pdfw.find_instructions({
        "ldrb r3, [r3]",
        "cmp r3, #0x0",
        "bne.w ?",
        "ldr r1, [r2]",
        "cmp r1, #0x0",
        "beq.w ?",
        "ldr r2, [pc, #?]",
    })
    if #matches == 0 then
        error(
            "could not find the setMenuImage backdrop check in menu_do_update -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the setMenuImage backdrop check is ambiguous (%d matches)", #matches))
    end
    local steady_insns = pdfw.disasm(matches[1] - 4, 0x30)
    local secondary_bg_bitmap_addr = literal_pool_value(steady_insns[2])
    local transition_block_va = branch_target(steady_insns[5])
    local secondary_bg_slide_pos_addr = literal_pool_value(steady_insns[9])
    if not (secondary_bg_bitmap_addr and transition_block_va and secondary_bg_slide_pos_addr) then
        error(
            "the setMenuImage backdrop check's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    local t = pdfw.disasm(transition_block_va, 0x100)
    local transition_rect_handle1_addr = literal_pool_value(t[5])
    local transition_rect_handle2_addr = literal_pool_value(t[22])
    if not (transition_rect_handle1_addr and transition_rect_handle2_addr) then
        error(
            "the setMenuImage transition-blend block's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        menuSecondaryBgBitmap = secondary_bg_bitmap_addr,
        menuSecondaryBgSlidePos = secondary_bg_slide_pos_addr,
        transitionRectHandle1 = transition_rect_handle1_addr,
        transitionRectHandle2 = transition_rect_handle2_addr,
    }
end

register_group(find_menu_secondary_bg_symbols,
    {},
    { "menuSecondaryBgBitmap", "menuSecondaryBgSlidePos", "transitionRectHandle1", "transitionRectHandle2" })

function M.resolve(symbol)
    local group = SYMBOL_GROUPS[symbol]
    if group then
        local value = group.get()[symbol]
        if value then
            if group.is_function then return value | 1 end
            return value
        end
    end
    local real = pdfw.find_symbol(resolve_real_name(symbol) or symbol)
    if real then return real | 1 end
    return nil
end

return M
