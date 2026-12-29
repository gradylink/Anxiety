local M = {}

local function patch_bytes(bytes, offset, replacement)
    return bytes:sub(1, offset) .. replacement .. bytes:sub(offset + #replacement + 1)
end

local function patch_u32(bytes, offset, value)
    return patch_bytes(bytes, offset, string.pack("<I4", value))
end

function M.load_c_module(blob_bytes, syms, resolve)
    local module_va = pdfw.alloc(#blob_bytes, 4)

    local bytes = blob_bytes
    for _, import in ipairs(syms.imports) do
        local target = resolve(import.symbol)
        if not target then
            error("c_module: unresolved symbol '" .. import.symbol .. "' (add it to this manifest's resolve table)")
        end
        if import.kind == "call" then
            local call_site_va = module_va + import.offset
            local insn = pdfw.assemble(call_site_va, string.format("bl 0x%x", target & ~1))
            bytes = patch_bytes(bytes, import.offset, insn)
        else
            bytes = patch_u32(bytes, import.offset, target)
        end
    end

    for _, ref in ipairs(syms.self_refs) do
        bytes = patch_u32(bytes, ref.offset, module_va + ref.target)
    end
    if syms.bss_size > 0 then
        local bss_base = pdfw.alloc_ram(syms.bss_size, 4)
        for _, ref in ipairs(syms.bss_refs) do
            bytes = patch_u32(bytes, ref.offset, bss_base + ref.bss_offset)
        end
    end

    pdfw.write_bytes(module_va, bytes)

    local exports = {}
    for name, offset in pairs(syms.exports) do
        exports[name] = module_va + offset
    end
    return exports
end

return M
