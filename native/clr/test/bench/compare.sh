#!/usr/bin/env bash
# The same program in our engine and in Unity's, both called by x64 code that runs through our
# translator. Usage: compare.sh FOLDER, with what the other jobs have made
set -uo pipefail
made=$(realpath "$1")
here=$(dirname "$(realpath "$0")")
export WINEDEBUG=-all DISPLAY=:9 HODLL64=gamedeckcpu64.dll
work=$(mktemp -d)
cd "$work"
mkdir -p managed own/x86_64-windows theirs store
cp "$made"/clr-unity-library/win32/{mscorlib,System,System.Core,System.Configuration,System.Xml,System.Security,Mono.Security}.dll managed/
mcs -nologo -optimize -nostdlib -target:library -r:managed/mscorlib.dll -r:managed/System.dll -r:managed/System.Core.dll -out:managed/Bench.dll "$here/Bench.cs" || exit 1
cp "$made/clr-windows/mono-2.0-bdwgc.dll" own/x86_64-windows/
cp "$made/clr-windows/run.exe" "$made/clr-windows/clr-prepare.exe" .
theirs=$(find "$made/clr-unity-engine" -name mono-2.0-bdwgc.dll | head -1)
cp "$theirs" mono-2.0-bdwgc.dll
file mono-2.0-bdwgc.dll own/x86_64-windows/mono-2.0-bdwgc.dll
lscpu | grep -i 'model name' || true
ours() { WINEDLLPATH=$work/own WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=b' "$@"; }
theirs() { WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=n' "$@"; }
begun=0 ended=0
run() { # what to call it, and how
  local name=$1
  shift
  begun=$((begun + 1))
  "$@" > out.log 2>&1 || echo "$name ended with $?"
  if grep -q '^over' out.log; then ended=$((ended + 1)); else echo "== $name did not come to its end"; head -c 4000 out.log; fi
  sed -n "s/^\(start\|turn\|rounds\|frames\|large\|paced\|memory\) /$name &/p" out.log | tee -a all.log
}
ours timeout 300 wine clr-prepare.exe ./mono-2.0-bdwgc.dll managed run.exe store > prepare.log 2>&1 || head -c 3000 store/verdict
tail -1 store/verdict
for turn in 1 2 3; do
  run theirs theirs timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Bench
  run theirs-in-steps theirs timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Bench steps
  run ours ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Bench
  run ours-in-steps ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Bench steps
  CLR_STORE=store run ours-prepared ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Bench
done
# A phone has far less memory left than this computer, so something else takes the rest of it.
sudo swapoff -a
for left in 1574 800 600; do   # with less the computer itself may give up
  rm -f taken
  python3 -c '
import sys, time
free = next(int(line.split()[1]) for line in open("/proc/meminfo") if line.startswith("MemAvailable")) >> 10
rest = [b"\1" * (1 << 20) for _ in range(free - int(sys.argv[1]))]
print("taken", flush=True)
time.sleep(600)' $left > taken &
  holder=$!
  until grep -qs taken taken || ! kill -0 $holder; do sleep 1; done
  echo "with $left MB left: $(grep MemAvailable /proc/meminfo)"
  for turn in 1 2 3; do
    run ours-$left ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level
    run ours-$left-in-steps ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level steps
  done
  kill $holder; wait $holder 2> /dev/null
done
for turn in 1 2 3; do
  run theirs theirs timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Fresh
  run ours ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Fresh
  CLR_STORE=store run ours-prepared ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Fresh
done
run theirs-free theirs timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level
run theirs-free-in-steps theirs timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level steps
run ours-free ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level
run ours-free-in-steps ours timeout 200 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Bench.dll Level steps
echo
awk '
  function least(key, value) { if (!(key in best) || value < best[key]) best[key] = value }
  function most(key, value) { if (!(key in best) || value > best[key]) best[key] = value }
  $2 == "start" { least($1 " start", $3) }
  $2 == "turn" { least($1 " first " $3, $4); least($1 " later " $3, $5); if (!($3 in seen)) { seen[$3] = 1; order[++count] = $3 }
    if ($3 in result && result[$3] != $6) print "the results of " $3 " differ: " result[$3] " and " $6
    result[$3] = $6 }
  $2 == "memory" && !(($1 " memory") in best) { best[$1 " memory"] = $3 }   # that of the first, with everything in it
  $2 == "frames" || $2 == "large" { for (n = 3; n <= 9; n++) if (n == 6) most($1 " " $2 " " n, $n); else least($1 " " $2 " " n, $n) }   # of the longest the worst
  END {
    printf "%-14s %10s %10s %10s   %10s %10s %8s\n", "best of 3, ms", "first", "ours", "prepared", "later", "ours", "times"
    for (n = 1; n <= count; n++) { name = order[n]; printf "%-14s %10.3f %10.3f %10.3f   %10.4f %10.4f %8.2f\n", name, best["theirs first " name], best["ours first " name], best["ours-prepared first " name], best["theirs later " name], best["ours-prepared later " name], best["ours-prepared later " name] ? best["theirs later " name] / best["ours-prepared later " name] : 0 }
    split("theirs theirs-in-steps ours ours-in-steps ours-prepared", all, " ")
    split("frames large", kinds, " ")
    for (j = 1; j <= 2; j++) {
      printf "\n%-16s %8s %8s %8s %8s %8s %8s %8s %8s %8s\n", kinds[j] ", ms", "start", "median", "99%", "99.9%", "longest", "rounds", "all", "held MB", "most MB"
      for (k = 1; k <= 5; k++) { printf "%-16s %8.1f", all[k], best[all[k] " start"]; for (n = 3; n <= 9; n++) printf " %8.3f", best[all[k] " " kinds[j] " " n]; printf " %8d\n", best[all[k] " memory"] }
    }
  }' all.log
# One that stands still or breaks off may be rare, and is worse than any number above.
echo "passes begun $begun, ended $ended"
[ $begun = $ended ]
