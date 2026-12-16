#!/bin/sh
set -u
K=/root/k72/linux-7.2.7
SRC=/root/k72/fw-src
DTS=$K/arch/arm/boot/dts/amlogic/meson8b-onecloud.dts

# 1) bootargs: add cma=192M
sed -i 's|setenv bootargs console=ttyAML0,115200n8 earlyprintk root=/dev/mmcblk1p2 rootwait rw|setenv bootargs console=ttyAML0,115200n8 earlyprintk root=/dev/mmcblk1p2 rootwait rw cma=192M|' $SRC/boot72.cmd
grep -n "bootargs" $SRC/boot72.cmd

# 2) DT: add local-mac-address to ethmac
if grep -q "local-mac-address" $DTS; then
  echo "mac already present"
else
  cat >> $DTS <<'EOF'

/* pico: pin the ethernet MAC so the router's DHCP reservation works */
&ethmac {
	local-mac-address = [02 bf 79 2a c1 26];
};
EOF
  echo "mac appended"
fi
tail -8 $DTS
