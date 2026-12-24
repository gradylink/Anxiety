local M = {}

local CANDIDATE_REGIONS = {
    { name = "RAM_SCRATCH_24", lo = 0x240e8200, hi = 0x24100000 },
    { name = "DTCM_upper",     lo = 0x2000ff70, hi = 0x20020000 },
    { name = "SRAM",           lo = 0x30000000, hi = 0x30020000 },
    { name = "SRD",            lo = 0x38800000, hi = 0x38820000 },
}

local MARGIN_BYTES = 4096
local POOL_SIZE_BYTES = 4096

function M.claim_pool()
    local existingVa, existingEndVa = pdfw.registry_ram_region()
    if existingVa then
        pdfw.log(string.format("ram_pool: reusing existing pool 0x%x..0x%x from the patch registry", existingVa,
            existingEndVa))
        return existingVa, existingEndVa
    end

    for _, region in ipairs(CANDIDATE_REGIONS) do
        local runs = pdfw.find_free_ram(region.lo, region.hi, POOL_SIZE_BYTES, MARGIN_BYTES)
        if #runs > 0 then
            local poolVa = runs[1].va
            local poolEndVa = poolVa + POOL_SIZE_BYTES
            pdfw.registry_claim_ram_region(poolVa, poolEndVa)
            pdfw.log(string.format(
                "ram_pool: claimed %d bytes at 0x%x in %s (verified free, margin=%d)",
                POOL_SIZE_BYTES, poolVa, region.name, MARGIN_BYTES
            ))
            return poolVa, poolEndVa
        end
    end
    error(string.format("ram_pool: no candidate RAM region has a verified-free run of at least %d bytes", POOL_SIZE_BYTES))
end

function M.make_resolve(base_resolve)
    local allocated = {}
    return function(symbol)
        local name, bytes = string.match(symbol, "^__anxiety_ram_(.+)_(%d+)$")
        if not name then
            return base_resolve(symbol)
        end
        if not allocated[symbol] then
            local size = tonumber(bytes)
            local alignment = (size == 1) and 1 or (size == 2) and 2 or 4
            allocated[symbol] = pdfw.alloc_ram(size, alignment)
        end
        return allocated[symbol]
    end
end

return M
