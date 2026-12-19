pdfw.assert_u32(0x240ca753, 0x65726373,
    "pause-menu 'screenshot' label has moved or changed -- this patch targets 3.1.2")

pdfw.log(string.format("renaming 'screenshot' label at %#x", 0x240ca753))
pdfw.write_bytes(0x240ca753, "uwu :3\0")

pdfw.log("done")
