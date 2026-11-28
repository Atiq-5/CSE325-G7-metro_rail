#!/usr/bin/env bash
set -u
cd "$(dirname "$0")/.."

REPS=${1:-5}
EXPS=${EXPS:-"E1 E2 E3 E4 E5"}
BIN=./bin/metro
OUT=results

make -s >/dev/null || { echo "build failed"; exit 1; }
mkdir -p "$OUT"

{
    echo "date:   $(date)"
    echo "cpu:    $(lscpu 2>/dev/null | sed -n 's/^Model name: *//p')"
    echo "cores:  $(nproc)"
    echo "ram:    $(free -h 2>/dev/null | awk '/^Mem:/ {print $2}')"
    echo "os:     $(. /etc/os-release 2>/dev/null; echo "${PRETTY_NAME:-unknown}")"
    echo "kernel: $(uname -r)"
    echo "gcc:    $(gcc --version | head -1)"
    if grep -qi microsoft /proc/version 2>/dev/null; then
        echo "wsl2:   yes"; else echo "wsl2:   no"; fi
} > "$OUT/machine.txt"

run() {
    local exp=$1 csv=$2 pname=$3 pval=$4 rep=$5; shift 5
    $BIN --experiment="$exp" --param-name="$pname" --param-value="$pval" \
         --run="$rep" --seed=$((325 + rep)) --csv="$csv" "$@" \
         > /dev/null 2>&1
}

want() { [[ " $EXPS " == *" $1 "* ]]; }

if want E1; then
    echo "E1: nosync vs sem, gap in {0,1} ms"
    rm -f "$OUT/E1.csv"
    for mode in nosync sem; do
      for g in 0 1; do
        for k in $(seq 1 "$REPS"); do
          run E1 "$OUT/E1.csv" gap_ms "$g" "$k" --mode=$mode --gap-ms=$g
        done
      done
    done
fi

if want E2; then
    echo "E2: K in {5,10,20,40}, sem and monitor"
    rm -f "$OUT/E2.csv"
    for mode in sem monitor; do
      for K in 5 10 20 40; do
        P=2; [ "$K" -lt 10 ] && P=1
        for k in $(seq 1 "$REPS"); do
          run E2 "$OUT/E2.csv" K "$K" "$k" --mode=$mode \
              --capacity=$K --reserved=$P
        done
      done
    done
fi

if want E3; then
    echo "E3: D in {0.5,2,5,10,20,inf} ms, sem and monitor"
    rm -f "$OUT/E3.csv"
    for mode in sem monitor; do
      for D in 0.5 2 5 10 20 inf; do
        for k in $(seq 1 "$REPS"); do
          run E3 "$OUT/E3.csv" D_ms "$D" "$k" --mode=$mode --dwell-ms=$D
        done
      done
    done
fi

if want E4; then
    echo "E4: M in {1,2,3,4}, sem and monitor"
    rm -f "$OUT/E4.csv"
    for mode in sem monitor; do
      for M in 1 2 3 4; do
        for k in $(seq 1 "$REPS"); do
          run E4 "$OUT/E4.csv" M "$M" "$k" --mode=$mode --trains=$M
        done
      done
    done
fi

if want E5; then
    echo "E5: sem / monitor at default and heavy (K = 5)"
    rm -f "$OUT/E5.csv"
    for mode in sem monitor; do
      for k in $(seq 1 "$REPS"); do
        run E5 "$OUT/E5.csv" load default "$k" --mode=$mode
        run E5 "$OUT/E5.csv" load heavy   "$k" --mode=$mode \
            --capacity=5 --reserved=1
      done
    done
    count() { awk "/==== BEGIN $1 ====/{f=1;next} /==== END $1 ====/{f=0} f && NF" src/station.c | wc -l; }
    {
        echo "sem mode   (src/station.c, BEGIN/END SEM, non-blank):     $(count SEM) lines"
        echo "monitor    (src/station.c, BEGIN/END MONITOR, non-blank): $(count MONITOR) lines"
        echo "monitor library (src/monitor.c, non-blank):               $(awk 'NF' src/monitor.c | wc -l) lines"
        echo "nosync     (src/station.c, BEGIN/END NOSYNC, non-blank):  $(count NOSYNC) lines"
    } > "$OUT/E5_loc.txt"
    cat "$OUT/E5_loc.txt"
fi

echo "done: $(ls "$OUT"/*.csv | tr '\n' ' ')"
echo "tables: python3 scripts/summarize.py > results/summary.md"
