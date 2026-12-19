-- How it works: the init function rebuilds the menu's parallel
-- confirm-dispatch/label/bitmap tables every time the menu opens, writing
-- one pair of entries per built-in item. Right before it returns, r4
-- holds the index of the next *free* slot (one past the last entry it
-- just wrote), r6/r7 hold the confirm-dispatch/label table base
-- addresses, and r3 holds the address of the entry-count variable the
-- menu's render/layout loop bounds its own iteration on -- the original
-- code's own final "strb r4,[r3]" (which set that count to r4) runs
-- immediately before this hook, leaving r3 pointed at it. The return
-- instruction ("pop.w {r3,r4,r5,r6,r7,r8,sb,pc}") is replaced with a
-- branch to a small generated trampoline that writes one new entry at
-- r4 using those still-live registers, bumps r4 and stores it back
-- through that same r3 so the renderer knows about the new entry, then
-- re-executes that exact pop to return normally.

local M = {}

-- "uxtb r4,r4" + "ldr r3,[pc,#?]" + "strb r4,[r3]" + "adds r4,#1" +
-- "ldr r3,[pc,#?]" + "strb r4,[r3]" + "pop.w {r3,r4,r5,r6,r7,r8,sb,pc}"
local HOOK_FINGERPRINT = "e4 b2 ?? 4b 1c 70 01 34 ?? 4b 1c 70 bd e8 f8 83"
local HOOK_OFFSET_IN_MATCH = 12

local MIN_FREE_SPACE = 256

local free_space_ready = false
local function ensure_free_space()
    if free_space_ready then return end
    local runs = pdfw.find_free_space(MIN_FREE_SPACE)
    if #runs == 0 then
        error(string.format("no free-space run of at least %d bytes found in this firmware", MIN_FREE_SPACE))
    end
    local run = runs[1] -- largest first
    pdfw.set_free_space_range(run.va, run.va + run.length)
    free_space_ready = true
end

local function u16(v) return v % 0x10000 end
local function u16_hi(v) return math.floor(v / 0x10000) % 0x10000 end

local function find_hook_site()
    local matches = pdfw.find_pattern(HOOK_FINGERPRINT)
    if #matches == 0 then
        error(
            "could not find the menu table-init function's return sequence -- this patch may not match your firmware build")
    end
    if #matches > 1 then
        error(string.format("menu table-init function's return sequence is ambiguous (%d matches)", #matches))
    end
    return matches[1] + HOOK_OFFSET_IN_MATCH
end

function M.add_menu_entry(opts)
    if not opts or not opts.label then
        error("add_menu_entry requires opts.label")
    end
    ensure_free_space()

    local hook_va = find_hook_site()

    local dispatch_va = opts.dispatch_va
    if not dispatch_va then
        dispatch_va = pdfw.alloc(2, 2)
        pdfw.write_bytes(dispatch_va, pdfw.assemble(dispatch_va, "bx lr"))
    end
    local dispatch_ptr = dispatch_va | 1

    local label_bytes = opts.label .. "\0"
    local label_va = pdfw.alloc(#label_bytes, 1)
    pdfw.write_bytes(label_va, label_bytes)

    local trampoline_va = pdfw.alloc(32, 4)
    local asm = string.format([[
    movw r2, #%d
    movt r2, #%d
    str.w r2, [r7, r4, lsl #2]
    movw r2, #%d
    movt r2, #%d
    str.w r2, [r6, r4, lsl #2]
    adds r4, #1
    strb r4, [r3]
    pop.w {r3, r4, r5, r6, r7, r8, sb, pc}
  ]], u16(label_va), u16_hi(label_va), u16(dispatch_ptr), u16_hi(dispatch_ptr))
    local trampoline_bytes = pdfw.assemble(trampoline_va, asm)
    pdfw.write_bytes(trampoline_va, trampoline_bytes)

    local hook_bytes = pdfw.assemble(hook_va, string.format("b.w 0x%x", trampoline_va))
    pdfw.write_bytes(hook_va, hook_bytes)

    pdfw.log(string.format("added menu entry %q: hook=%#x label=%#x dispatch=%#x trampoline=%#x",
        opts.label, hook_va, label_va, dispatch_va, trampoline_va))
end

return M
