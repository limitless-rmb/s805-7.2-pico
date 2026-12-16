#!/usr/bin/env python3
K = "/root/k72/linux-7.2.7/arch/arm/boot/dts/amlogic/meson8b-onecloud.dts"
s = open(K).read()
old = """	sound {
		compatible = "amlogic,gx-sound-card";"""
new = """	sound {
		compatible = "amlogic,gx-sound-card";
		model = "OneCloud";"""
if "model = \"OneCloud\"" in s:
    print("MODEL-ALREADY")
elif old in s:
    open(K, "w").write(s.replace(old, new))
    print("MODEL-ADDED")
else:
    print("MODEL-PATTERN-MISS")
