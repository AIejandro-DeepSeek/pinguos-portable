#!/bin/bash
echo "estado: $(systemctl is-active pinguos)  reinicios: $(systemctl show pinguos -p NRestarts --value)"
echo radxa | sudo -S -p '' journalctl -u pinguos --no-pager --since "-3min" > /tmp/j2.log 2>/dev/null
grep -vE 'Sensores|Driver' /tmp/j2.log | tail -10
echo radxa | sudo -S -p '' dd if=/dev/fb0 of=/tmp/shot.raw bs=1536000 count=1 2>/dev/null
echo radxa | sudo -S -p '' chmod 644 /tmp/shot.raw
ls -la /tmp/shot.raw
