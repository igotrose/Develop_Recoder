#!/bin/sh
set -u
cd /tmp/r1-heat-1400 || exit 1
test ! -e camera.pid || exit 2
z=/sys/class/thermal/thermal_zone0
power=/sys/bus/i2c/devices/4-0030/power/runtime_status
test "$(cat "$power")" = suspended || exit 3
test "$(cat "$z/type")" = soc-thermal || exit 4
limit=$(cat "$z/trip_point_1_temp")
end=$1
now() { read up idle < /proc/uptime; sec=${up%.*}; }
now
test "$sec" -lt "$end" || exit 5
echo "start=$up end=$end interval_s=5 stop_mC=$limit" > run.info
cat /proc/sys/kernel/random/boot_id >> run.info
echo $$ > monitor.pid
echo 'uptime_s,phase,soc_mC,cpu_kHz,mem_avail_kB,isp_err,delay_ms,loss,cif_err' > samples.csv
sample() {
    now
    read temp < "$z/temp" || temp=invalid
    read freq < /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq || freq=0
    awk -v up="$up" -v phase="$1" -v t="$temp" -v f="$freq" '
    BEGIN {isp=delay=lost=cif=""}
    /^MemAvailable:/ {mem=$2}
    /ErrCnt:/ {split($NF,a,":"); isp=a[2]}
    /rkisp_mainpath/ {for (i=1;i<=NF;i++) {
       if($i~/^delay:/){split($i,a,":"); delay=a[2]+0}
       if($i~/^frameloss:/){split($i,a,":"); lost=a[2]+0}
    }}
    /all err count:/ {split($NF,a,":"); cif=a[2]}
    END {printf "%s,%s,%s,%s,%s,%s,%s,%s,%s\n",up,phase,t,f,mem,isp,delay,lost,cif}
    ' /proc/meminfo /proc/rkisp-vir0 /proc/rkcif-mipi-lvds >> samples.csv
}
sample idle
test "$temp" -lt "$limit" || exit 6
r1-capture 0 - 60 > capture.log 2>&1 &
cam=$!
echo $cam > camera.pid
reason=deadline
trap 'reason=signal; end=0' INT TERM
while kill -0 "$cam" 2>/dev/null; do
    now
    [ "$sec" -lt "$end" ] || break
    [ ! -e STOP ] || { reason=host; break; }
    sample capture
    case "$temp" in ''|*[!0-9]*) reason=thermal_read_failed; break;; esac
    [ "$temp" -lt "$limit" ] || { reason=thermal_guard; break; }
    delay=$((end-sec))
    [ "$delay" -gt 5 ] && delay=5
    [ "$delay" -gt 0 ] && sleep "$delay"
done
if kill -0 "$cam" 2>/dev/null; then kill -TERM "$cam"; else reason=capture_exit; fi
wait "$cam"; result=$?
now
echo "stop=$up reason=$reason rc=$result" >> run.info
sleep 1
sample stopped
cat "$power" >> run.info
grep 'cam-' /sys/kernel/debug/gpio >> run.info
tail -4 capture.log >> run.info
echo finished >> run.info
