local M = {}

local CAPABILITY_NAME = "menu_button"
local CAPABILITY_VERSION = 1
local MIN_FREE_SPACE = 64

function M.add_menu_entry(opts)
    if not opts or not opts.label then
        error("add_menu_entry requires opts.label")
    end

    local version, exports = pdfw.registry_find(CAPABILITY_NAME)
    if not version then
        error("menu_button capability is not installed in this firmware -- apply modules/menu_button's patch first")
    end
    if version ~= CAPABILITY_VERSION then
        error(string.format(
            "menu_button capability version mismatch: firmware has v%d, this helper expects v%d",
            version, CAPABILITY_VERSION))
    end

    local entries_list_va, entries_count_va, max_entries = exports[1], exports[2], exports[3]

    pdfw.registry_ensure(MIN_FREE_SPACE)

    local count = pdfw.read_u32(entries_count_va)
    if count >= max_entries then
        error("menu_button: entries list is full")
    end

    local dispatch_va = opts.dispatch_va
    if not dispatch_va then
        dispatch_va = pdfw.alloc(2, 2)
        pdfw.write_bytes(dispatch_va, pdfw.assemble(dispatch_va, "bx lr"))
    end
    local dispatch_ptr = dispatch_va | 1

    local label_bytes = opts.label .. "\0"
    local label_va = pdfw.alloc(#label_bytes, 1)
    pdfw.write_bytes(label_va, label_bytes)

    pdfw.write_u32(entries_list_va + count * 8, label_va)
    pdfw.write_u32(entries_list_va + count * 8 + 4, dispatch_ptr)
    pdfw.write_u32(entries_count_va, count + 1)

    pdfw.log(string.format("menu_button: added entry %q at slot %d (dispatch=%#x label=%#x)",
        opts.label, count, dispatch_ptr, label_va))
end

return M
