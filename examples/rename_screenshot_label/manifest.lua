local function safe_read_bytes(va, length)
    local ok, result = pcall(pdfw.read_bytes, va, length)
    if ok then return result end
    return ""
end

local candidates = pdfw.find_bytes("screenshot")
local window = 200

local target = nil
for _, va in ipairs(candidates) do
    local context = safe_read_bytes(va - window, window) .. safe_read_bytes(va, window)
    if string.find(context, "settings", 1, true) then
        if target then
            error(string.format(
            "ambiguous: more than one 'screenshot' occurrence looks like the menu label (%#x and %#x)", target, va))
        end
        target = va
    end
end
if not target then
    error("could not find the pause-menu 'screenshot' label -- this patch may not match your firmware build")
end

local original = pdfw.read_cstring(target)
local replacement = "uwu :3\0"
if #replacement > #original + 1 then
    error("replacement string is longer than the original label's allotted space")
end

pdfw.log(string.format("renaming '%s' label at %#x", original, target))
pdfw.write_bytes(target, replacement)
pdfw.log("done")
