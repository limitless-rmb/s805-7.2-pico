#!/bin/sh
cat > /root/k72/build6_run.sh <<'EOF'
#!/bin/sh
cd /root/k72/linux-7.2.7 || exit 1
export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
L=/root/k72/s6.log
: > $L
{
echo "=== start $(date) ==="
make -j4 dtbs
echo "=== DTB-RC=$? $(date) ==="
ls -l arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb
} >> $L 2>&1
EOF
chmod +x /root/k72/build6_run.sh
systemctl reset-failed k72b6.service 2>/dev/null
systemd-run --unit=k72b6 --collect /bin/sh /root/k72/build6_run.sh
sleep 45
tail -6 /root/k72/s6.log
