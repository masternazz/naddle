#!/bin/sh
# usage: run-test.sh <MaskVideoKeepMic|PauseCapture>
# Needs the test VM running and a release build. Set NADDLE_VM (its address) and NADDLE_VM_KEY (the SSH key file).
# Copies the binaries to the test VM, runs the scenario in its desktop session, fetches the results.
set -e
cd "$(dirname "$0")"
policy="$1"
K="${NADDLE_VM_KEY:?set NADDLE_VM_KEY}"
VM="naddle@${NADDLE_VM:?set NADDLE_VM}"
BIN="$(cd ../.. && pwd)/rust/target/release"
run() { ssh -i $K -o BatchMode=yes -o ConnectTimeout=10 $VM "$@"; }
run 'if not exist C:\naddle mkdir C:\naddle'
scp -q -i $K -o BatchMode=yes $BIN/naddle-host.exe $BIN/naddle-doctor.exe autogame-test.ps1 $VM:C:/naddle/
run 'copy /y C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe C:\naddle\voice.exe >nul'
run 'del /q C:\naddle\test.done C:\naddle\test.log 2>nul & exit 0'
run "schtasks /create /f /tn naddle-test /sc once /st 23:59 /it /ru naddle /tr \"C:\naddle\voice.exe -NoProfile -WindowStyle Minimized -ExecutionPolicy Bypass -File C:\\naddle\\autogame-test.ps1 -Policy $policy\"" >/dev/null
run 'schtasks /run /tn naddle-test' >/dev/null
run 'powershell -NoProfile -Command "for ($i = 0; $i -lt 120 -and -not (Test-Path C:\naddle\test.done); $i++) { Start-Sleep 1 }; Get-Content C:\naddle\test.log"' | grep -vE "^(\*+|Windows PowerShell transcript|Start time|End time|Username|RunAs|Configuration|Machine|Host Application|Process ID|PS|BuildVersion|CLRVersion|WSManStack|SerializationVersion)"
rm -rf "result-$policy"
mkdir "result-$policy"
scp -q -r -i $K -o BatchMode=yes $VM:C:/naddle/run/clips "result-$policy/" 2>/dev/null || echo "no clips"
find "result-$policy" -name '*.mp4' | sort | while read -r clip; do
  echo "== $clip"
  ffprobe -v error -show_entries format=duration:stream=codec_name,width,height -of compact "$clip"
  echo "decode errors: $(ffmpeg -nostdin -v error -i "$clip" -map 0 -f null - 2>&1 | head -3)"
  ffmpeg -nostdin -hide_banner -i "$clip" -map 0:v -vf blackdetect=d=0.5:pix_th=0.05 -f null - 2>&1 | grep -o "black_start.*" || echo "video: no black"
  tracks=$(ffprobe -v error -select_streams a -show_entries stream=index -of csv=p=0 "$clip" | wc -l)
  for track in $(seq 0 $((tracks - 1))); do
    echo "audio $track:"
    ffmpeg -nostdin -hide_banner -i "$clip" -map 0:a:$track -af "bandpass=f=440:width_type=h:w=40,silencedetect=n=-50dB:d=1" -f null - 2>&1 | grep -o "silence_.*" || echo "  tone throughout"
  done
done
find "result-$policy" -name '*.json' | while read -r f; do echo "$f: $(cat "$f")"; done
