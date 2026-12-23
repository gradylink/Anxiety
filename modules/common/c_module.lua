local M = {}

function M.load_c_module(blob_bytes, syms, resolve)
    local module_va = pdfw.alloc(#blob_bytes, 4)

    local bytes = blob_bytes
    for _, import in ipairs(syms.imports) do
        local target = resolve(import.symbol)
        if not target then
            error("c_module: unresolved symbol '" .. import.symbol .. "' (add it to this manifest's resolve table)")
        end
        local offset = import.offset
        bytes = bytes:sub(1, offset) .. string.pack("<I4", target) .. bytes:sub(offset + 5)
    end

    pdfw.write_bytes(module_va, bytes)

    local exports = {}
    for name, offset in pairs(syms.exports) do
        exports[name] = module_va + offset
    end
    return exports
end

return M
