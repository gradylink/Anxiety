-- Entry record layout (40 bytes, matches the MenuExtItem struct in modules/enhanced_menu/main.c and MAX_EXT_ENTRIES there too):
--   0  label_va       pointer to a null-terminated label string
--   4  type           0 = action, 1 = checkbox, 2 = list
--   8  value_ptr      int32_t* the caller owns: checkbox 0/1, list index, unused for action
--   12 on_confirm_ptr function pointer (thumb bit set); nullable.
--   16 on_adjust_ptr  function pointer (thumb bit set); nullable, list only.
--   20 list_labels_va pointer to a char** array of value-label strings; list only
--   24 list_count     number of entries in list_labels_va; list only
--   28 anchor_label_va pointer to a label string to splice this entry next to;
--                      nullable
--   32 anchor_before  1 = insert immediately before the anchor, 0 = immediately after
--   36 visibility     0 = both Launcher and in-game, 1 = Launcher only, 2 = in-game only

local M                   = {}

local CAPABILITY_NAME     = "enhanced_menu_items"
local CAPABILITY_VERSION  = 2
local MIN_FREE_SPACE      = 128
local ENTRY_SIZE          = 40

local TYPE_ACTION         = 0
local TYPE_CHECKBOX       = 1
local TYPE_LIST           = 2

local VISIBILITY_BOTH     = 0
local VISIBILITY_LAUNCHER = 1
local VISIBILITY_GAME     = 2

local VISIBILITY_VALUES   = {
    both = VISIBILITY_BOTH,
    launcher = VISIBILITY_LAUNCHER,
    game = VISIBILITY_GAME,
}

local function get_capability()
    local version, exports = pdfw.registry_find(CAPABILITY_NAME)
    if not version then
        error(CAPABILITY_NAME ..
            " capability is not installed in this firmware -- apply modules/enhanced_menu's patch first")
    end
    if version ~= CAPABILITY_VERSION then
        error(string.format(
            "%s capability version mismatch: firmware has v%d, this helper expects v%d",
            CAPABILITY_NAME, version, CAPABILITY_VERSION))
    end
    return exports
end

local function alloc_string(text)
    local bytes = text .. "\0"
    local va = pdfw.alloc(#bytes, 1)
    pdfw.write_bytes(va, bytes)
    return va
end

local function thumb(va)
    if not va then return 0 end
    return va | 1
end

local function resolve_placement(opts)
    local anchor_label_va = 0
    local anchor_before = 0
    if opts.anchor_label then
        anchor_label_va = alloc_string(opts.anchor_label)
        if opts.anchor_position == "before" then
            anchor_before = 1
        elseif opts.anchor_position == nil or opts.anchor_position == "after" then
            anchor_before = 0
        else
            error("anchor_position must be \"before\" or \"after\"")
        end
    elseif opts.anchor_position then
        error("anchor_position was given without anchor_label")
    end

    local visibility = VISIBILITY_BOTH
    if opts.visibility ~= nil then
        visibility = VISIBILITY_VALUES[opts.visibility]
        if not visibility then
            error("visibility must be \"both\", \"launcher\" or \"game\"")
        end
    end

    return anchor_label_va, anchor_before, visibility
end

local function add_entry(label, type_, value_ptr, on_confirm_ptr, on_adjust_ptr, list_labels_va, list_count,
                         anchor_label_va, anchor_before, visibility)
    local exports = get_capability()
    local entries_list_va, entries_count_va, max_entries = exports[1], exports[2], exports[3]

    pdfw.registry_ensure(MIN_FREE_SPACE)

    local count = pdfw.read_u32(entries_count_va)
    if count >= max_entries then
        error(CAPABILITY_NAME .. ": entries list is full")
    end

    local label_va = alloc_string(label)
    local base = entries_list_va + count * ENTRY_SIZE
    pdfw.write_u32(base + 0, label_va)
    pdfw.write_u32(base + 4, type_)
    pdfw.write_u32(base + 8, value_ptr or 0)
    pdfw.write_u32(base + 12, on_confirm_ptr or 0)
    pdfw.write_u32(base + 16, on_adjust_ptr or 0)
    pdfw.write_u32(base + 20, list_labels_va or 0)
    pdfw.write_u32(base + 24, list_count or 0)
    pdfw.write_u32(base + 28, anchor_label_va or 0)
    pdfw.write_u32(base + 32, anchor_before or 0)
    pdfw.write_u32(base + 36, visibility or 0)
    pdfw.write_u32(entries_count_va, count + 1)

    pdfw.log(string.format("%s: added entry %q (type=%d) at slot %d (label=%#x)",
        CAPABILITY_NAME, label, type_, count, label_va))
end

function M.add_action_entry(opts)
    if not opts or not opts.label then
        error("add_action_entry requires opts.label")
    end
    local anchor_label_va, anchor_before, visibility = resolve_placement(opts)
    add_entry(opts.label, TYPE_ACTION, nil, thumb(opts.on_confirm_va), nil, nil, nil,
        anchor_label_va, anchor_before, visibility)
end

function M.add_checkbox_entry(opts)
    if not opts or not opts.label then
        error("add_checkbox_entry requires opts.label")
    end
    if not opts.value_ptr then
        error("add_checkbox_entry requires opts.value_ptr (an int32_t* you own, holding 0 or 1)")
    end
    local anchor_label_va, anchor_before, visibility = resolve_placement(opts)
    add_entry(opts.label, TYPE_CHECKBOX, opts.value_ptr, thumb(opts.on_confirm_va), nil, nil, nil,
        anchor_label_va, anchor_before, visibility)
end

function M.add_list_entry(opts)
    if not opts or not opts.label then
        error("add_list_entry requires opts.label")
    end
    if not opts.value_ptr then
        error("add_list_entry requires opts.value_ptr (an int32_t* you own, holding the current index)")
    end
    if not opts.labels or #opts.labels == 0 then
        error("add_list_entry requires opts.labels (a non-empty array of value-label strings)")
    end

    local list_labels_va = pdfw.alloc(#opts.labels * 4, 4)
    for i, text in ipairs(opts.labels) do
        local str_va = alloc_string(text)
        pdfw.write_u32(list_labels_va + (i - 1) * 4, str_va)
    end

    local anchor_label_va, anchor_before, visibility = resolve_placement(opts)
    add_entry(opts.label, TYPE_LIST, opts.value_ptr, nil, thumb(opts.on_adjust_va), list_labels_va, #opts.labels,
        anchor_label_va, anchor_before, visibility)
end

return M
