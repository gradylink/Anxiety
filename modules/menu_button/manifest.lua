local TRAMPOLINE_BYTES = 16

local main_bytes = pdfw.get_blob("main.bin")
local free_space_needed = #main_bytes + TRAMPOLINE_BYTES
local free_runs = pdfw.find_free_space(free_space_needed)
if #free_runs == 0 then
    error(string.format("no free-space run of at least %d bytes found", free_space_needed))
end
pdfw.set_free_space_range(free_runs[1].va, free_runs[1].va + free_runs[1].length)

local c_module = load(pdfw.get_blob("common/c_module.lua"))()
local fw_symbols = load(pdfw.get_blob("common/fw_symbols.lua"))()

local main_syms = load(pdfw.get_blob("main_symbols.lua"))()
local main = c_module.load_c_module(main_bytes, main_syms, fw_symbols.resolve)

local render_frame_va = fw_symbols.resolve("render_frame_va")
local call_sites = pdfw.find_calls_to(render_frame_va)
if #call_sites == 0 then
    error("could not find any caller of SystemMenu_RenderFrame -- this patch may not match your firmware build")
end
if #call_sites > 1 then
    error(string.format("SystemMenu_RenderFrame has %d callers, expected exactly 1", #call_sites))
end
local call_site_va = call_sites[1]
local call_insn = pdfw.disasm(call_site_va, 4)[1]
local resume_va = call_insn.address + call_insn.size

local trampoline_va = pdfw.alloc(16, 4)
pdfw.write_bytes(trampoline_va, pdfw.assemble(trampoline_va, string.format([[
    push {lr}
    bl 0x%x
    pop {lr}
    b.w 0x%x
]], main.menu_render_frame, resume_va)))

pdfw.write_bytes(call_site_va, pdfw.assemble(call_site_va, string.format("b.w 0x%x", trampoline_va)))

pdfw.log(string.format(
    "menu_button: redirected SystemMenu_RenderFrame call at 0x%x -> trampoline 0x%x -> menu_render_frame 0x%x",
    call_site_va, trampoline_va, main.menu_render_frame))
