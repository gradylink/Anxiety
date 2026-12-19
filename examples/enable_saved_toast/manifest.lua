-- Makes the "Saved" from the screenshot button always visible in the system menu

-- SystemMenu's icon-row registration routine for the transient
-- "Saved"/"保存されました" toast. Guard against this patch landing on a
-- different firmware build where the function has moved or changed.
pdfw.assert_u32(0x240634b0, 0xf7fcb508,
    "SystemMenu icon-row registration function has moved or changed -- this patch targets 3.1.2")

-- cbnz r2, #0x240634e8 -- skips registration if the "already shown" latch is set
pdfw.log(string.format("patching cbnz (latch check) at %#x", 0x240634c8))
pdfw.nop_thumb16(0x240634c8)

-- bls #0x240634e8 -- skips unless the computed byte > 0x32 (50)
pdfw.log(string.format("patching bls (threshold check) at %#x", 0x240634cc))
pdfw.nop_thumb16(0x240634cc)

pdfw.log("done")
