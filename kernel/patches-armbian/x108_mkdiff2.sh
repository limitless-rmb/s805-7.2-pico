#!/bin/sh
cd /root/k72 || exit 1
A=/root/k72/amports-s805/compat/vw_v4l2.c.bak-20261214-202418
B=/root/k72/amports-s805/compat/vw_v4l2.c
diff -u $A $B > /root/k72/vw-bgr24.patch
echo RC=$?
wc -l /root/k72/vw-bgr24.patch
cp -f $B /root/k72/vw_v4l2_new.c
md5sum /root/k72/vw-bgr24.patch /root/k72/vw_v4l2_new.c
