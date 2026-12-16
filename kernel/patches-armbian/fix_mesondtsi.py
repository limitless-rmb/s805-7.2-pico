#!/usr/bin/env python3
K = "/root/k72/linux-7.2.7/arch/arm/boot/dts/amlogic/meson.dtsi"
s = open(K).read()

bad = """				interrupts = <GIC_SPI 48 IRQ_TYPE_EDGE_RISING>,


				cvbs_dac: video-dac@2f4 {
					compatible = "amlogic,meson-cvbs-dac";
					reg = <0x2f4 0x8>;

					#phy-cells = <0>;

					status = "disabled";
				};
					     <GIC_SPI 50 IRQ_TYPE_EDGE_RISING>;"""
good = """				interrupts = <GIC_SPI 48 IRQ_TYPE_EDGE_RISING>,
					     <GIC_SPI 50 IRQ_TYPE_EDGE_RISING>;"""
if bad in s:
    s = s.replace(bad, good)
    print("AIU-FIXED")
else:
    print("AIU-PATTERN-MISS")

anchor = """			hhi: system-controller@4000 {
				compatible = "amlogic,meson-hhi-sysctrl",
					     "simple-mfd",
					     "syscon";
				reg = <0x4000 0x400>;
			};"""
block = """			hhi: system-controller@4000 {
				compatible = "amlogic,meson-hhi-sysctrl",
					     "simple-mfd",
					     "syscon";
				reg = <0x4000 0x400>;
				#address-cells = <1>;
				#size-cells = <1>;
				ranges = <0x0 0x4000 0x400>;

				cvbs_dac: video-dac@2f4 {
					compatible = "amlogic,meson-cvbs-dac";
					reg = <0x2f4 0x8>;

					#phy-cells = <0>;

					status = "disabled";
				};
			};"""
if anchor in s:
    s = s.replace(anchor, block)
    print("HHI-FIXED")
else:
    print("HHI-PATTERN-MISS")

open(K, "w").write(s)
