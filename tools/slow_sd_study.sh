#!/bin/bash
cd /home/Jaludex/Proyectos/3DS/3ds-SparkingComet
SD=~/.var/app/org.azahar_emu.Azahar/data/azahar-emu/sdmc/3ds/SparkingComet
touch $SD/capture_frames.flag
for cfg in "none" "8000 15" "3000 30" "1000 60"; do
  if [ "$cfg" = none ]; then rm -f $SD/slow_sd.txt; else echo "$cfg" > $SD/slow_sd.txt; fi
  rm -f $SD/live_telemetry.txt
  timeout 40 flatpak run org.azahar_emu.Azahar $PWD/build/3ds/3ds-SparkingComet.3dsx >/dev/null 2>&1
  flatpak kill org.azahar_emu.Azahar >/dev/null 2>&1; sleep 2
  echo "=== SD: $cfg"
  grep "^stg" $SD/live_telemetry.txt | awk '{split($5,a,"=");f=a[2];n++;s+=f;if(min==""||f<min)min=f} END{printf "samples=%d avgFPS=%.1f minFPS=%s\n",n,s/n,min}'
  grep -E "cid0=1->2" $SD/live_telemetry.txt | head -n 2
  grep SPIKE $SD/live_telemetry.txt | grep -v "read=0us" | sed -n '1p;$p'
  grep SPIKE $SD/live_telemetry.txt | awk '{split($5,a,"=");if(a[2]+0>mx)mx=a[2]+0} END{print "maxSim="mx}'
done
rm -f $SD/slow_sd.txt $SD/capture_frames.flag
