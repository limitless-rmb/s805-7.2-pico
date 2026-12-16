systemctl stop lutbuild 2>/dev/null
systemd-run --unit=lutbuild --collect /bin/sh /root/k72/patches-armbian/rebuild_lut.sh
echo started
