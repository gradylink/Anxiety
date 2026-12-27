-- Shared collection of symbols that may be needed in multiple patches, intended for use with the C API.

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


local function find_debug_log_serial()
    local WRAPPER_PATTERN = { "ldr r3, [pc, #?]", "mov r1, r0", "ldr r0, [r3]", "b.w ?" }
    local matches = pdfw.find_instructions(WRAPPER_PATTERN)
    local good = {}
    for _, va in ipairs(matches) do
        local insns = pdfw.disasm(va, 10)
        local target = branch_target(insns[4])
        if target then
            local t = pdfw.disasm(target, 8)
            if t[1].mnemonic == "push" and t[1].op_str == "{r4, r5, r6, lr}"
                and t[2].mnemonic == "mov" and t[2].op_str == "r6, r1"
                and t[3].mnemonic == "mov" and t[3].op_str == "r5, r0"
                and t[4].mnemonic == "cbz"
            then
                table.insert(good, va)
            end
        end
    end
    if #good == 0 then
        error("could not find Debug_LogSerial -- this patch may not match your firmware build")
    end
    if #good > 1 then
        error(string.format("Debug_LogSerial is ambiguous (%d matches)", #good))
    end
    return { Debug_LogSerial = good[1] }
end

register_group(find_debug_log_serial, { "Debug_LogSerial" }, {})

local function find_dim_overlay()
    local matches = pdfw.find_instructions({
        "vmov.f32 s0, #5.000000e-01",
        "movs r1, #0xc8",
    })
    if #matches == 0 then
        error(
            "could not find SystemMenu_DimOverlay's idle-state call site -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_DimOverlay's idle-state call site is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 0x20)
    local dim_overlay_va = nil
    local dim_intensity_addr = nil
    for _, ins in ipairs(insns) do
        if not dim_overlay_va and ins.mnemonic == "bl" then
            dim_overlay_va = branch_target(ins)
        end
        if not dim_intensity_addr and ins.mnemonic == "ldr" and ins.op_str:match("^r7, %[pc") then
            dim_intensity_addr = literal_pool_value(ins)
        end
    end
    if not dim_overlay_va then
        error("could not find the bl to SystemMenu_DimOverlay following its idle-state call site setup")
    end
    if not dim_intensity_addr then
        error("could not find the live dim-intensity read following SystemMenu_DimOverlay's idle-state call site")
    end
    return { SystemMenu_DimOverlay = dim_overlay_va, g_menuDimIntensity = dim_intensity_addr }
end

register_group(find_dim_overlay, { "SystemMenu_DimOverlay" }, { "g_menuDimIntensity" })

local function find_render_frame_symbols()
    local entry_matches = pdfw.find_instructions({
        "push.w {r4, r5, r6, r7, r8, sb, sl, fp, lr}",
        "vpush {d8}",
        "sub sp, #0x9c",
    })
    if #entry_matches == 0 then
        error("could not find SystemMenu_RenderFrame's entry -- this patch may not match your firmware build")
    end
    if #entry_matches > 1 then
        error(string.format("SystemMenu_RenderFrame's entry is ambiguous (%d matches)", #entry_matches))
    end
    local render_frame_va = entry_matches[1]

    local entry = pdfw.disasm(render_frame_va, 0x70)
    local menu_icon_row_flags_addr = nil
    local is_button_held_va = nil
    for i, ins in ipairs(entry) do
        if ins.mnemonic == "ldr" and ins.op_str:match("^r4, %[pc") then
            menu_icon_row_flags_addr = literal_pool_value(ins)
        end
        if ins.mnemonic == "movs" and ins.op_str == "r0, #0x10" and entry[i + 1] and entry[i + 1].mnemonic == "bl" then
            is_button_held_va = branch_target(entry[i + 1])
        end
    end
    local menu_close_flag_addr = literal_pool_value(entry[4])
    local check_prereq_va = branch_target(entry[5])
    local stop_icon_animation_va = branch_target(entry[8])
    local start_close_transition_va = branch_target(entry[10])
    local menu_transition_phase_addr = literal_pool_value(entry[32])

    local vdiv_matches = pdfw.find_instructions({ "vdiv.f32 s0, s0, s15" })
    table.sort(vdiv_matches)
    local block_va = nil
    for _, va in ipairs(vdiv_matches) do
        if va > render_frame_va and va < render_frame_va + 0x400 then
            block_va = va
            break
        end
    end
    if not block_va then
        error(
            "could not find SystemMenu_RenderFrame's ctx/transition-draw block -- this patch may not match your firmware build")
    end
    local blk = pdfw.disasm(block_va, 0xd0)

    local get_current_context_va = branch_target(blk[3])
    local menu_toast_mode_addr = literal_pool_value(blk[4])
    local menu_slide_position_addr = literal_pool_value(blk[27])
    local menu_bg_panel_descriptor_addr = literal_pool_value(blk[29])
    local menu_panel_x_base_addr = literal_pool_value(blk[35])
    local draw_bitmap_with_offset_va = branch_target(blk[38])
    local fill_rect_with_offset_va = branch_target(blk[62])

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
    local draw_polygon_with_offset_va = branch_target(polygon_setup[11])

    local scanline_setup_matches = pdfw.find_instructions({
        "ldm.w r6, {r0, r1, r2, r3}",
        "stm.w r7, {r0, r1, r2, r3}",
        "movs r3, #1",
        "mov r2, r4",
        "add r0, sp, #0x40",
        "strd sb, r3, [sp]",
        "movs r3, #4",
        "ldr.w r1, [r8]",
    })
    if #scanline_setup_matches == 0 then
        error(
            "could not find the diagonal-quad outline draw call -- this patch may not match your firmware build")
    end
    if #scanline_setup_matches > 1 then
        error(string.format("the diagonal-quad outline draw call is ambiguous (%d matches)", #scanline_setup_matches))
    end
    local scanline_setup = pdfw.disasm(scanline_setup_matches[1], 0x20)
    local scanline_polygon_fill_va = branch_target(scanline_setup[9])

    if not (menu_close_flag_addr and check_prereq_va and stop_icon_animation_va
            and start_close_transition_va and menu_icon_row_flags_addr and is_button_held_va
            and get_current_context_va and menu_toast_mode_addr
            and menu_slide_position_addr and menu_bg_panel_descriptor_addr
            and menu_panel_x_base_addr and draw_bitmap_with_offset_va
            and fill_rect_with_offset_va and menu_transition_phase_addr
            and icon_row_slide_position_addr and draw_polygon_with_offset_va
            and scanline_polygon_fill_va)
    then
        error(
            "SystemMenu_RenderFrame's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        render_frame_va = render_frame_va,
        SystemMenu_RenderFrame = render_frame_va,
        SystemMenu_CheckPrereq = check_prereq_va,
        StopIconAnimation = stop_icon_animation_va,
        SystemMenu_StartCloseTransition = start_close_transition_va,
        IsButtonHeld = is_button_held_va,
        Graphics_GetCurrentContext = get_current_context_va,
        Graphics_DrawBitmap_WithOffsetAndContext = draw_bitmap_with_offset_va,
        Graphics_FillRect_WithOffsetAndContext = fill_rect_with_offset_va,
        Graphics_DrawPolygon_WithOffsetAndContext = draw_polygon_with_offset_va,
        Graphics_ScanlinePolygonFill = scanline_polygon_fill_va,
        g_menuCloseFlag = menu_close_flag_addr,
        g_menuIconRowFlags = menu_icon_row_flags_addr,
        g_menuToastMode = menu_toast_mode_addr,
        g_menuSlidePosition = menu_slide_position_addr,
        g_menuBgPanelDescriptor = menu_bg_panel_descriptor_addr,
        g_menuPanelXBase = menu_panel_x_base_addr,
        g_menuTransitionPhase = menu_transition_phase_addr,
        g_iconRowSlidePosition = icon_row_slide_position_addr,
    }
end

local get_render_frame_symbols = register_group(find_render_frame_symbols,
    {
        "SystemMenu_RenderFrame",
        "SystemMenu_CheckPrereq",
        "StopIconAnimation",
        "SystemMenu_StartCloseTransition",
        "IsButtonHeld",
        "Graphics_GetCurrentContext",
        "Graphics_DrawBitmap_WithOffsetAndContext",
        "Graphics_FillRect_WithOffsetAndContext",
        "Graphics_DrawPolygon_WithOffsetAndContext",
        "Graphics_ScanlinePolygonFill",
    },
    {
        "render_frame_va",
        "g_menuCloseFlag",
        "g_menuIconRowFlags",
        "g_menuToastMode",
        "g_menuSlidePosition",
        "g_menuBgPanelDescriptor",
        "g_menuPanelXBase",
        "g_menuTransitionPhase",
        "g_iconRowSlidePosition",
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
            "could not find SystemMenu_RenderFrame's crank-scroll accumulator block -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format(
            "SystemMenu_RenderFrame's crank-scroll accumulator block is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 40)
    local get_crank_angle_delta_va = branch_target(insns[1])
    local crank_scroll_accumulator_addr = literal_pool_value(insns[2])
    if not get_crank_angle_delta_va then
        error("could not resolve GetCrankAngleDelta -- this patch may not match your firmware build")
    end
    if not crank_scroll_accumulator_addr then
        error("could not resolve g_crankScrollAccumulator -- this patch may not match your firmware build")
    end
    return {
        GetCrankAngleDelta = get_crank_angle_delta_va,
        g_crankScrollAccumulator = crank_scroll_accumulator_addr,
    }
end

register_group(find_crank_scroll_symbols, { "GetCrankAngleDelta" }, { "g_crankScrollAccumulator" })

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
    return { SystemMenu_GetBatteryPercent = matches[1] }
end

register_group(find_battery_getter, { "SystemMenu_GetBatteryPercent" }, {})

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
    local format_string_buffer_va = branch_target(blk[34])
    local strlen_va = branch_target(blk[38])
    local draw_text_va = branch_target(blk[47])
    local minute_show_flag_addr = literal_pool_value(blk[48])
    local colon_str_addr = literal_pool_value(blk[53])
    local strcopy_va = branch_target(blk[55])
    local minute_fmt_addr = literal_pool_value(blk[70])
    local battery_icon_handle_addr = literal_pool_value(blk[106])
    local battery_percent_addr = literal_pool_value(blk[109])
    local battery_scroll_idle_addr = literal_pool_value(blk[111])
    local draw_scrolling_icon_label_va = branch_target(blk[113])

    if not (time_fetch_va and hour_fmt_addr and font_ptr_holder_addr
            and format_string_buffer_va and strlen_va and draw_text_va
            and minute_show_flag_addr and colon_str_addr and strcopy_va
            and minute_fmt_addr and battery_icon_handle_addr
            and battery_percent_addr and battery_scroll_idle_addr
            and draw_scrolling_icon_label_va)
    then
        error(
            "the clock/battery status-bar block's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        SystemMenu_GetTime = time_fetch_va,
        FormatStringBuffer = format_string_buffer_va,
        StrLen = strlen_va,
        Graphics_DrawText = draw_text_va,
        StrCopy = strcopy_va,
        SystemMenu_DrawScrollingIconLabel = draw_scrolling_icon_label_va,
        g_hourFormatStr = hour_fmt_addr,
        g_minuteFormatStr = minute_fmt_addr,
        g_colonStr = colon_str_addr,
        g_statusBarFontHandle = font_ptr_holder_addr,
        g_minuteShowFlag = minute_show_flag_addr,
        g_batteryIconHandle = battery_icon_handle_addr,
        g_batteryPercent = battery_percent_addr,
        g_batteryScrollIdle = battery_scroll_idle_addr,
    }
end

register_group(find_clock_battery_symbols,
    {
        "SystemMenu_GetTime",
        "FormatStringBuffer",
        "StrLen",
        "Graphics_DrawText",
        "StrCopy",
        "SystemMenu_DrawScrollingIconLabel",
    },
    {
        "g_hourFormatStr",
        "g_minuteFormatStr",
        "g_colonStr",
        "g_statusBarFontHandle",
        "g_minuteShowFlag",
        "g_batteryIconHandle",
        "g_batteryPercent",
        "g_batteryScrollIdle",
    }
)

local function find_bitmap_lifecycle_symbols()
    local matches = pdfw.find_instructions({
        "push.w {r0, r1, r2, r3, r4, r5, r6, r7, r8, lr}",
        "adds r4, r0, #7",
        "mov r5, r0",
        "mov r6, r1",
        "mov r8, r2",
    })
    if #matches == 0 then
        error("could not find Graphics_NewBitmap -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("Graphics_NewBitmap is ambiguous (%d matches)", #matches))
    end
    local new_bitmap_va = matches[1]

    local matches2 = pdfw.find_instructions({
        "push {r4, lr}",
        "mov r4, r0",
        "cbz r0, #?",
        "ldrb r3, [r0, #0xe]",
        "lsls r2, r3, #0x19",
    })
    if #matches2 == 0 then
        error("could not find Graphics_FreeBitmap -- this patch may not match your firmware build")
    end
    if #matches2 > 1 then
        error(string.format("Graphics_FreeBitmap is ambiguous (%d matches)", #matches2))
    end
    local free_bitmap_va = matches2[1]

    return {
        Graphics_NewBitmap = new_bitmap_va,
        Graphics_FreeBitmap = free_bitmap_va,
    }
end

register_group(find_bitmap_lifecycle_symbols,
    {
        "Graphics_NewBitmap",
        "Graphics_FreeBitmap",
    },
    {}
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
        error("could not resolve g_volumeBarLevels -- this patch may not match your firmware build")
    end
    return { g_volumeBarLevels = addr }
end

register_group(find_volume_bar_symbols, {}, { "g_volumeBarLevels" })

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
        error("could not resolve g_rawSystemVolume's address")
    end
    return { g_rawSystemVolume = addr }
end

register_group(find_system_volume_symbols, {}, { "g_rawSystemVolume" })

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

    local pre = pdfw.disasm(matches[1] - 10, 16)

    local row_x_cache_addr = literal_pool_value(insns[1])
    local item_label_ptrs_addr = literal_pool_value(insns[6])
    local item_count_addr = literal_pool_value(insns[8])
    local dynamic_boundary_addr = literal_pool_value(insns[69])
    local item_list_ptr_addr = literal_pool_value(insns[73])
    local default_font_addr = literal_pool_value(insns[98])
    local checkmark_checked_addr = literal_pool_value(insns[142])
    local checkmark_unchecked_addr = literal_pool_value(insns[143])
    local active_icon_image_va = branch_target(pre[1])
    local active_icon_ctx_va = branch_target(pre[3])
    local set_clip_rect_va = branch_target(insns[92])

    if not (insns[69].mnemonic == "ldr" and insns[69].op_str:match("^r3, %[pc")
            and insns[73].mnemonic == "ldr" and insns[73].op_str:match("^r3, %[pc")
            and insns[92].mnemonic == "bl"
            and insns[98].mnemonic == "ldrge" and insns[98].op_str:match("^r3, %[pc")
            and insns[142].mnemonic == "ldrgt" and insns[142].op_str:match("^r1, %[pc")
            and insns[143].mnemonic == "ldrle" and insns[143].op_str:match("^r1, %[pc")
            and pre[1].mnemonic == "bl" and pre[2].mnemonic == "str" and pre[2].op_str == "r0, [sp, #0x38]"
            and pre[3].mnemonic == "bl")
    then
        error(
            "the menu-item-list draw loop's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    if not (row_x_cache_addr and item_label_ptrs_addr and item_count_addr
            and dynamic_boundary_addr and item_list_ptr_addr and default_font_addr
            and checkmark_checked_addr and checkmark_unchecked_addr
            and active_icon_image_va and active_icon_ctx_va and set_clip_rect_va)
    then
        error("could not resolve one or more menu-item-list globals -- this patch may not match your firmware build")
    end

    return {
        g_menuItemRowXCache = row_x_cache_addr,
        g_menuItemLabelPtrs = item_label_ptrs_addr,
        g_menuItemCount = item_count_addr,
        g_iconDynamicBoundary = dynamic_boundary_addr,
        g_menuItemListPtr = item_list_ptr_addr,
        g_menuDefaultListFont = default_font_addr,
        g_checkmarkIconChecked = checkmark_checked_addr,
        g_checkmarkIconUnchecked = checkmark_unchecked_addr,
        GetActiveIconImageOrDefault = active_icon_image_va,
        GetActiveIconContextOrDefault = active_icon_ctx_va,
        Graphics_SetClipRectClamped = set_clip_rect_va,
    }
end

register_group(find_menu_item_list_symbols,
    {
        "GetActiveIconImageOrDefault",
        "GetActiveIconContextOrDefault",
        "Graphics_SetClipRectClamped",
    },
    {
        "g_menuItemRowXCache",
        "g_menuItemLabelPtrs",
        "g_menuItemCount",
        "g_iconDynamicBoundary",
        "g_menuItemListPtr",
        "g_menuDefaultListFont",
        "g_checkmarkIconChecked",
        "g_checkmarkIconUnchecked",
    }
)

local function find_menu_selection_symbols()
    local dec_matches = pdfw.find_instructions({
        "push {r3, lr}",
        "ldr r3, [pc, #?]",
        "ldrb r3, [r3]",
        "subs r0, r3, #1",
    })
    if #dec_matches == 0 then
        error("could not find SystemMenu_DecrementCounter -- this patch may not match your firmware build")
    end
    if #dec_matches > 1 then
        error(string.format("SystemMenu_DecrementCounter is ambiguous (%d matches)", #dec_matches))
    end
    local dec_va = dec_matches[1]
    local dec_insns = pdfw.disasm(dec_va, 8)
    local highlighted_index_addr = literal_pool_value(dec_insns[2])
    if not highlighted_index_addr then
        error("could not resolve g_menuHighlightedIndex -- this patch may not match your firmware build")
    end

    local dec_full_insns = pdfw.disasm(dec_va, 64)
    local nav_auto_repeat_debounce_addr = literal_pool_value(dec_full_insns[10])
    if not nav_auto_repeat_debounce_addr then
        error("could not resolve g_navAutoRepeatDebounce -- this patch may not match your firmware build")
    end

    local inc_matches = pdfw.find_instructions({
        "push {r3, lr}",
        "ldr r3, [pc, #?]",
        "ldrb r0, [r3]",
        "ldr r3, [pc, #?]",
        "adds r0, #1",
    })
    if #inc_matches == 0 then
        error("could not find SystemMenu_IncrementCounterClamped -- this patch may not match your firmware build")
    end
    if #inc_matches > 1 then
        error(string.format("SystemMenu_IncrementCounterClamped is ambiguous (%d matches)", #inc_matches))
    end
    local inc_va = inc_matches[1]

    local button_edge_matches = pdfw.find_instructions({
        "ldr r3, [pc, #?]",
        "ldr r2, [pc, #?]",
        "ldrb r3, [r3]",
        "ldrb r2, [r2]",
        "orrs r3, r2",
    })
    if #button_edge_matches == 0 then
        error("could not find ButtonEdge_Query -- this patch may not match your firmware build")
    end
    if #button_edge_matches > 1 then
        error(string.format("ButtonEdge_Query is ambiguous (%d matches)", #button_edge_matches))
    end
    local button_edge_va = button_edge_matches[1]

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
            "confirm-dispatch table's index pointer doesn't match g_menuHighlightedIndex -- this patch may not match your firmware build")
    end

    return {
        g_menuHighlightedIndex = highlighted_index_addr,
        SystemMenu_DecrementCounter = dec_va,
        SystemMenu_IncrementCounterClamped = inc_va,
        ButtonEdge_Query = button_edge_va,
        g_confirmDispatchTable = dispatch_table_base,
        g_navAutoRepeatDebounce = nav_auto_repeat_debounce_addr,
    }
end

register_group(
    find_menu_selection_symbols,
    { "SystemMenu_DecrementCounter", "SystemMenu_IncrementCounterClamped", "ButtonEdge_Query" },
    { "g_menuHighlightedIndex", "g_confirmDispatchTable", "g_navAutoRepeatDebounce" }
)

local function find_selection_slide_symbols()
    local matches = pdfw.find_instructions({
        "push {r3, r4, r5, r6, r7, lr}",
        "ldr r5, [pc, #?]",
        "mov r6, r0",
        "vpush {d8}",
        "ldrb r0, [r5]",
        "bl #?",
    })
    if #matches == 0 then
        error("could not find SystemMenu_MoveSelection -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_MoveSelection is ambiguous (%d matches)", #matches))
    end
    local move_selection_va = matches[1]
    local insns = pdfw.disasm(move_selection_va, 100)

    local index_to_y_va = branch_target(insns[6])
    local slide_y_addr = literal_pool_value(insns[10])
    local slide_phase_addr = literal_pool_value(insns[30])
    if not index_to_y_va then
        error("could not resolve SystemMenu_IndexToY -- this patch may not match your firmware build")
    end
    if not slide_y_addr then
        error("could not resolve g_menuSlideY -- this patch may not match your firmware build")
    end
    if not slide_phase_addr then
        error("could not resolve g_menuSlidePhase -- this patch may not match your firmware build")
    end

    return {
        SystemMenu_MoveSelection = move_selection_va,
        SystemMenu_IndexToY = index_to_y_va,
        g_menuSlideY = slide_y_addr,
        g_menuSlidePhase = slide_phase_addr,
    }
end

register_group(
    find_selection_slide_symbols,
    { "SystemMenu_MoveSelection", "SystemMenu_IndexToY" },
    { "g_menuSlideY", "g_menuSlidePhase" }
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
    local check_va = branch_target(insns[5])
    if not counter_addr or not check_va then
        error("could not resolve SystemMenu_PeriodicStatusCheck -- this patch may not match your firmware build")
    end
    return {
        SystemMenu_PeriodicStatusCheck = check_va,
        g_iconRowStatusCheckCounter = counter_addr,
    }
end

register_group(find_periodic_status_check,
    { "SystemMenu_PeriodicStatusCheck" },
    { "g_iconRowStatusCheckCounter" }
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
        g_menuActive = menu_active_addr,
        g_needsRender = needs_render_addr,
        g_menuTeardownFlag2 = teardown_flag2_addr,
    }
end

register_group(find_tick_state_symbols,
    {},
    { "g_menuActive", "g_needsRender", "g_menuTeardownFlag2" }
)

local function find_screenshot_flash_symbols()
    local matches = pdfw.find_instructions({
        "push {r3, r4, r5, lr}",
        "ldr r3, [pc, #?]",
        "mov r4, r0",
        "ldrb r2, [r3]",
        "cbz r2, #?",
        "cmp r0, #0",
        "bne ?",
        "ldr r2, [pc, #?]",
        "ldrb r5, [r2]",
        "cmp r5, #0",
        "bne ?",
    })
    if #matches == 0 then
        error(
            "could not find SystemMenu_StartCloseTransition's guard prologue -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_StartCloseTransition's guard prologue is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 48)
    local flash_active_addr = literal_pool_value(insns[8])
    if not flash_active_addr then
        error("could not resolve g_screenshotFlashActive -- this patch may not match your firmware build")
    end
    return { g_screenshotFlashActive = flash_active_addr }
end

register_group(find_screenshot_flash_symbols, {}, { "g_screenshotFlashActive" })

local function find_selection_highlight_symbols()
    local matches = pdfw.find_instructions({
        "push.w {r4, r5, r6, r7, r8, sb, sl, lr}",
        "mov r4, r2",
        "ldr r2, [pc, #?]",
        "sub sp, #0x18",
        "mov r6, r1",
    })
    if #matches == 0 then
        error("could not find SystemMenu_DrawSelectionHighlight -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_DrawSelectionHighlight is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 16)
    local nav_gate_addr = literal_pool_value(insns[3])
    if not nav_gate_addr then
        error("could not resolve g_iconRowNavGate -- this patch may not match your firmware build")
    end
    return { SystemMenu_DrawSelectionHighlight = matches[1], g_iconRowNavGate = nav_gate_addr }
end

register_group(find_selection_highlight_symbols, { "SystemMenu_DrawSelectionHighlight" }, { "g_iconRowNavGate" })

local function find_get_text_width_symbols()
    local matches = pdfw.find_instructions({
        "push.w {r4, r5, r6, r7, r8, lr}",
        "sub sp, #0x70",
        "mov ip, r0",
        "mov r4, r1",
        "mov lr, r3",
    })
    if #matches == 0 then
        error("could not find Graphics_GetTextWidth -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("Graphics_GetTextWidth is ambiguous (%d matches)", #matches))
    end
    return { Graphics_GetTextWidth = matches[1] }
end

register_group(find_get_text_width_symbols, { "Graphics_GetTextWidth" }, {})

local function find_menu_item_adjust_value_symbols()
    local matches = pdfw.find_instructions({
        "push {r3, r4, r5, lr}",
        "ldr r3, [pc, #?]",
        "mov r5, r0",
        "ldr r2, [pc, #?]",
        "ldr r3, [r3]",
        "ldrb r2, [r2]",
        "ldr r3, [r3]",
        "ldr.w r4, [r3, r2, lsl #2]",
    })
    if #matches == 0 then
        error("could not find MenuItem_AdjustValue -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("MenuItem_AdjustValue is ambiguous (%d matches)", #matches))
    end
    return { MenuItem_AdjustValue = matches[1] }
end

register_group(find_menu_item_adjust_value_symbols, { "MenuItem_AdjustValue" }, {})

local function find_create_menu_item_symbols()
    local matches = pdfw.find_instructions({
        "push.w {r3, r4, r5, r6, r7, r8, sb, lr}",
        "mov r6, r1",
        "movs r1, #1",
        "mov r5, r0",
        "bl ?",
    })
    if #matches == 0 then
        error("could not find CreateMenuItem -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("CreateMenuItem is ambiguous (%d matches)", #matches))
    end
    local create_menu_item_va = matches[1]
    local insns = pdfw.disasm(create_menu_item_va, 0x198)

    local get_menu_list_struct_va = branch_target(insns[5])
    local lua_check_string_va = branch_target(insns[20])
    local create_menu_item_struct_va = branch_target(insns[28])
    local get_state_value_va = branch_target(insns[40])
    local set_item_value_from_arg_va = branch_target(insns[45])
    local lua_registry_index = literal_pool_value(insns[52])
    local ref_lua_arg_helper_va = branch_target(insns[54])
    local finalize_menu_item_maybe_va = branch_target(insns[57])
    local item_userdata_type_tag = literal_pool_value(insns[58])
    local push_native_object_as_userdata_va = branch_target(insns[61])
    local lua_push_nil_va = branch_target(insns[63])
    local lua_push_string_va = branch_target(insns[74])
    local realloc_or_alloc_va = branch_target(insns[86])
    local dynarray_init_va = branch_target(insns[89])
    local current_lua_state_addr = literal_pool_value(insns[90])
    local graphics_release_handle_va = branch_target(insns[106])
    local dynarray_clear_va = branch_target(insns[111])
    local lua_rawlen_va = branch_target(insns[120])
    local lua_throw_error_va = branch_target(insns[126])
    local lua_rawgeti_va = branch_target(insns[134])
    local alloc_string_handle_va = branch_target(insns[140])
    local dynarray_pushback_va = branch_target(insns[143])
    local lua_settop_va = branch_target(insns[146])
    local options_not_table_error = literal_pool_value(insns[72])
    local options_needs_two_entries_error = literal_pool_value(insns[124])
    local cap_or_not_ready_error = literal_pool_value(insns[156])

    if not (get_menu_list_struct_va and lua_check_string_va and create_menu_item_struct_va
            and get_state_value_va and set_item_value_from_arg_va and lua_registry_index
            and ref_lua_arg_helper_va and finalize_menu_item_maybe_va and item_userdata_type_tag
            and push_native_object_as_userdata_va and lua_push_nil_va and lua_push_string_va
            and realloc_or_alloc_va and dynarray_init_va and current_lua_state_addr
            and graphics_release_handle_va and dynarray_clear_va and lua_rawlen_va
            and lua_throw_error_va and lua_rawgeti_va and alloc_string_handle_va
            and dynarray_pushback_va and lua_settop_va and options_not_table_error
            and options_needs_two_entries_error and cap_or_not_ready_error)
    then
        error(
            "CreateMenuItem's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    local cmis_insns = pdfw.disasm(create_menu_item_struct_va, 0x40)
    local graphics_alloc_handle_va = branch_target(cmis_insns[6])
    local menu_item_init_title_strings_va = branch_target(cmis_insns[19])
    if not (graphics_alloc_handle_va and menu_item_init_title_strings_va) then
        error(
            "CreateMenuItemStruct's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        CreateMenuItem = create_menu_item_va,
        GetMenuListStruct = get_menu_list_struct_va,
        Lua_CheckString = lua_check_string_va,
        CreateMenuItemStruct = create_menu_item_struct_va,
        GetStateValue = get_state_value_va,
        SetItemValueFromArg = set_item_value_from_arg_va,
        RefLuaArgHelper = ref_lua_arg_helper_va,
        FinalizeMenuItemMaybe = finalize_menu_item_maybe_va,
        PushNativeObjectAsUserdata = push_native_object_as_userdata_va,
        Lua_PushNil = lua_push_nil_va,
        Lua_PushString = lua_push_string_va,
        ReallocOrAlloc = realloc_or_alloc_va,
        DynArray_Init = dynarray_init_va,
        Graphics_ReleaseHandle = graphics_release_handle_va,
        DynArray_Clear = dynarray_clear_va,
        Lua_RawLen = lua_rawlen_va,
        Lua_ThrowError = lua_throw_error_va,
        Lua_RawGetI = lua_rawgeti_va,
        AllocStringHandle = alloc_string_handle_va,
        DynArray_PushBack = dynarray_pushback_va,
        Lua_SetTop = lua_settop_va,
        Graphics_AllocHandle = graphics_alloc_handle_va,
        MenuItem_InitTitleStrings = menu_item_init_title_strings_va,
        LUA_REGISTRYINDEX = lua_registry_index,
        g_menuItemUserdataTypeTag = item_userdata_type_tag,
        g_currentLuaState = current_lua_state_addr,
        g_menuOptionsNotTableError = options_not_table_error,
        g_menuOptionsNeedsTwoEntriesError = options_needs_two_entries_error,
        g_menuCapOrNotReadyError = cap_or_not_ready_error,
    }
end

register_group(find_create_menu_item_symbols,
    {
        "CreateMenuItem", "GetMenuListStruct", "Lua_CheckString", "CreateMenuItemStruct",
        "GetStateValue", "SetItemValueFromArg", "RefLuaArgHelper", "FinalizeMenuItemMaybe",
        "PushNativeObjectAsUserdata", "Lua_PushNil", "Lua_PushString", "ReallocOrAlloc",
        "DynArray_Init", "Graphics_ReleaseHandle", "DynArray_Clear", "Lua_RawLen",
        "Lua_ThrowError", "Lua_RawGetI", "AllocStringHandle", "DynArray_PushBack",
        "Lua_SetTop", "Graphics_AllocHandle", "MenuItem_InitTitleStrings",
    },
    {
        "LUA_REGISTRYINDEX", "g_menuItemUserdataTypeTag", "g_currentLuaState",
        "g_menuOptionsNotTableError", "g_menuOptionsNeedsTwoEntriesError", "g_menuCapOrNotReadyError",
    }
)

local function find_add_menu_item_stub_symbols()
    local matches = pdfw.find_instructions({
        "movs r1, #2",
        "b.w ?",
        "movs r1, #1",
        "b.w ?",
        "movs r1, #0",
        "b.w ?",
    })
    if #matches == 0 then
        error(
            "could not find the addMenuItem/addCheckmarkMenuItem/addOptionsMenuItem stubs -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the add*MenuItem stubs are ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 0x10)
    return {
        Lua_AddOptionsMenuItem = insns[1].address,
        Lua_AddCheckmarkMenuItem = insns[3].address,
        Lua_AddMenuItem = insns[5].address,
    }
end

register_group(find_add_menu_item_stub_symbols,
    { "Lua_AddOptionsMenuItem", "Lua_AddCheckmarkMenuItem", "Lua_AddMenuItem" }, {})

local function find_lua_remove_menu_item_symbols()
    local matches = pdfw.find_instructions({
        -- LuaRemoveAllMenuItems
        "movs r1, #1",
        "push {r3, lr}",
        "bl ?",
        "bl ?",
        "movs r0, #0",
        "pop {r3, pc}",
        -- LuaRemoveMenuItem, immediately following
        "push {r3, r4, r5, lr}",
        "movs r1, #1",
        "mov r5, r0",
        "bl ?",
        "mov r4, r0",
        "movs r1, #2",
        "mov r0, r5",
        "bl ?",
        "mov r1, r0",
        "mov r0, r4",
        "bl ?",
        "movs r0, #0",
        "pop {r3, r4, r5, pc}",
    })
    if #matches == 0 then
        error(
            "could not find LuaRemoveAllMenuItems/LuaRemoveMenuItem -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("LuaRemoveAllMenuItems/LuaRemoveMenuItem is ambiguous (%d matches)", #matches))
    end
    local lua_remove_all_menu_items_va = matches[1]
    local insns = pdfw.disasm(lua_remove_all_menu_items_va, 0x30)

    local clear_native_list_va = branch_target(insns[4])
    local lua_remove_menu_item_va = insns[7].address
    local get_item_from_arg_va = branch_target(insns[14])
    local remove_from_list_and_release_va = branch_target(insns[17])
    if not (clear_native_list_va and get_item_from_arg_va and remove_from_list_and_release_va) then
        error(
            "LuaRemoveAllMenuItems/LuaRemoveMenuItem's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    local rfl_insns = pdfw.disasm(remove_from_list_and_release_va, 0x20)
    local release_ref_va = branch_target(rfl_insns[9])
    if not release_ref_va then
        error(
            "MenuItem_RemoveFromListAndRelease's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        LuaRemoveAllMenuItems = lua_remove_all_menu_items_va,
        MenuItem_ClearNativeList = clear_native_list_va,
        LuaRemoveMenuItem = lua_remove_menu_item_va,
        GetItemFromArg = get_item_from_arg_va,
        MenuItem_RemoveFromListAndRelease = remove_from_list_and_release_va,
        MenuItem_ReleaseRef = release_ref_va,
    }
end

register_group(find_lua_remove_menu_item_symbols,
    {
        "LuaRemoveAllMenuItems", "MenuItem_ClearNativeList", "LuaRemoveMenuItem", "GetItemFromArg",
        "MenuItem_RemoveFromListAndRelease", "MenuItem_ReleaseRef",
    }, {})

local function find_lua_get_menu_items_symbols()
    local matches = pdfw.find_instructions({
        "push {r0, r1, r2, r4, r5, r6, r7, lr}",
        "mov r6, r0",
        "movs r1, #1",
        "movs r4, #0",
        "ldr r7, [pc, #?]",
        "bl ?",
    })
    if #matches == 0 then
        error("could not find Lua_getMenuItems -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("Lua_getMenuItems is ambiguous (%d matches)", #matches))
    end
    local lua_get_menu_items_va = matches[1]
    local insns = pdfw.disasm(lua_get_menu_items_va, 0x50)

    local build_table_iter_ctx_va = branch_target(insns[11])
    local table_insert_at_index_va = branch_target(insns[31])
    if not (build_table_iter_ctx_va and table_insert_at_index_va) then
        error(
            "Lua_getMenuItems' internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        Lua_getMenuItems = lua_get_menu_items_va,
        BuildTableIterCtx = build_table_iter_ctx_va,
        TableInsertAtIndex = table_insert_at_index_va,
    }
end

register_group(find_lua_get_menu_items_symbols,
    { "Lua_getMenuItems", "BuildTableIterCtx", "TableInsertAtIndex" }, {})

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
            "could not find the setMenuImage backdrop check in SystemMenu_RenderFrame -- this patch may not match your firmware build")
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
    local fill_bitmap_pattern_va = branch_target(t[9])
    local transition_rect_handle2_addr = literal_pool_value(t[22])
    local get_pattern_bitmap_va = branch_target(t[34])
    local extract_bitmap_tile_va = branch_target(t[42])
    local fill_rect_clipped_va = branch_target(t[57])
    if not (transition_rect_handle1_addr and fill_bitmap_pattern_va and transition_rect_handle2_addr
            and get_pattern_bitmap_va and extract_bitmap_tile_va and fill_rect_clipped_va) then
        error(
            "the setMenuImage transition-blend block's internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        g_menuSecondaryBgBitmap = secondary_bg_bitmap_addr,
        g_menuSecondaryBgSlidePos = secondary_bg_slide_pos_addr,
        g_transitionRectHandle1 = transition_rect_handle1_addr,
        g_transitionRectHandle2 = transition_rect_handle2_addr,
        Graphics_FillBitmapPattern = fill_bitmap_pattern_va,
        Graphics_GetPatternBitmap = get_pattern_bitmap_va,
        Graphics_ExtractBitmapTile = extract_bitmap_tile_va,
        Graphics_FillRectClipped = fill_rect_clipped_va,
    }
end

register_group(find_menu_secondary_bg_symbols,
    { "Graphics_FillBitmapPattern", "Graphics_GetPatternBitmap", "Graphics_ExtractBitmapTile", "Graphics_FillRectClipped" },
    { "g_menuSecondaryBgBitmap", "g_menuSecondaryBgSlidePos", "g_transitionRectHandle1", "g_transitionRectHandle2" })

local function find_fire_dirty_callbacks_symbols()
    local matches = pdfw.find_instructions({
        "push.w {r4, r5, r6, r7, r8, sb, lr}",
        "sub sp, #0x1c",
        "movs r5, #0",
        "ldrh r1, [r0, #4]",
        "mov r6, r0",
        "add r4, sp, #0xc",
        "mov r8, r5",
        "bl ?",
    })
    if #matches == 0 then
        error(
            "could not find SystemMenu_FireDirtyMenuItemCallbacks -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("SystemMenu_FireDirtyMenuItemCallbacks is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 0x160)

    local lua_rawgeti_va = branch_target(insns[46])
    local lua_protected_call_va = branch_target(insns[56])
    local post_bool_result_event_va = branch_target(insns[70])
    local lua_push_string_va = branch_target(insns[77])

    if not (lua_rawgeti_va and lua_protected_call_va and post_bool_result_event_va and lua_push_string_va) then
        error(
            "SystemMenu_FireDirtyMenuItemCallbacks' internal layout didn't match the expected shape -- this patch may not match your firmware build")
    end

    return {
        Lua_ProtectedCall = lua_protected_call_va,
        Lua_RawGetI = lua_rawgeti_va,
        PostBoolResultEvent = post_bool_result_event_va,
        Lua_PushString = lua_push_string_va,
    }
end

register_group(find_fire_dirty_callbacks_symbols,
    { "Lua_ProtectedCall", "PostBoolResultEvent" }, {})

local function find_play_ui_sound_effect_symbols()
    local matches = pdfw.find_instructions({
        "push {r0, r1, r2, r3, r4, r5, r6, lr}",
        "ldr r3, [pc, #?]",
        "ldr r3, [r3]",
        "cmp r3, #0",
        "beq ?",
        "ldr r3, [pc, #?]",
        "ldrb r3, [r3]",
        "cbz r3, ?",
    })
    if #matches == 0 then
        error("could not find PlayUiSoundEffect -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("PlayUiSoundEffect is ambiguous (%d matches)", #matches))
    end
    return { PlayUiSoundEffect = matches[1] }
end

register_group(find_play_ui_sound_effect_symbols, { "PlayUiSoundEffect" }, {})

local function find_bundle_id_symbols()
    local matches = pdfw.find_instructions({
        "bl #?",
        "ldr r1, [pc, #?]",
        "mov sb, r0",
        "bl #?",
    })
    if #matches == 0 then
        error(
            "could not find the running-game bundle-id check site -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("the running-game bundle-id check site is ambiguous (%d matches)", #matches))
    end
    local insns = pdfw.disasm(matches[1], 10)
    local get_bundle_id_va = branch_target(insns[1])
    if not get_bundle_id_va then
        error("could not resolve GetRunningGameBundleId -- this patch may not match your firmware build")
    end
    return { GetRunningGameBundleId = get_bundle_id_va }
end

register_group(find_bundle_id_symbols, { "GetRunningGameBundleId" }, {})


function M.resolve(symbol)
    local group = SYMBOL_GROUPS[symbol]
    if not group then return nil end
    local value = group.get()[symbol]
    if not value then return nil end
    if group.is_function then return value | 1 end
    return value
end

return M
