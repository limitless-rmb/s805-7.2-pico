#!/bin/sh
cp -f /root/k72/patches-armbian/pack72_fast.sh /root/k72/pack72_fast.sh
chmod +x /root/k72/pack72_fast.sh
sh /root/k72/do_packf.sh 2>&1 | tail -12
