import re
p = '/root/k72/linux-7.2.7/drivers/soc/amlogic/meson-canvas.c'
s = open(p).read()

anchor = "\t/* Force a read-back to make sure everything is flushed. */\n\tcanvas_read(canvas, DMC_CAV_LUT_DATAH);"
if "PICO72DBG-LUTRD" not in s:
    assert anchor in s, "anchor missing"
    add = anchor + """

	/* PICO72DBG: LUT readback to verify the entry really landed */
	canvas_write(canvas, DMC_CAV_LUT_ADDR, CANVAS_LUT_RD_EN | canvas_index);
	{
		u32 rdl = canvas_read(canvas, DMC_CAV_LUT_DATAL);
		u32 rdh = canvas_read(canvas, DMC_CAV_LUT_DATAH);
		pr_info("PICO72DBG-LUTRD id=%u rdl=%08x rdh=%08x\\n",
			canvas_index, rdl, rdh);
	}"""
    s = s.replace(anchor, add, 1)

if "PICO72DBG-ALLOC96" not in s:
    old = "\tfor (i = 0; i < NUM_CANVAS; ++i) {"
    assert old in s, "alloc loop missing"
    s = s.replace(old, "\tfor (i = 96; i < NUM_CANVAS; ++i) { /* PICO72DBG-ALLOC96 test */", 1)

open(p, 'w').write(s)
print("canvas patched")
