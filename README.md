# CSE325 Group 7 — Metro Rail Station Boarding

Passengers arrive on a platform at random times. Trains come in a fixed
order, open their doors, board up to **K** passengers and leave when they
are **full or after the dwell time D**. At the next station **every
passenger must get off** before the train may come back. **P** of the K
seats are reserved for priority passengers. A display process prints the
announcements it reads from a named FIFO.

This is the **roller-coaster problem** (Downey, *The Little Book of
Semaphores*, §5.7) with a timeout, several cars that may not overtake,
and reserved seats. It is solved twice: with **semaphores only** and with
a **monitor built from semaphores** (Hoare semantics, Silberschatz §6.7).
C11, `fork()`, POSIX shared memory, unnamed POSIX semaphores (pshared = 1),
one named FIFO. No threads.

## Processes

| process | count | role |
|---|---|---|
| coordinator (`main`) | 1 | creates the shared memory, every semaphore and the FIFO; forks the display, the M trains and the passenger generator; waits for all of them; checks the run, prints the summary and the `CHECK` lines; removes every IPC object (also on Ctrl+C) |
| display | 1 | reads announcement lines from `/tmp/cse325_g7_display_<pid>` and prints them with a timestamp |
| train | M | loop: wait for its turn → open doors → wait until full or D ms → close and pass the turn on → travel 5 ms → unload (barrier) → return 5 ms |
| passenger generator | 1 | forks the N passengers with a random 0..gap ms between arrivals and reaps them |
| passenger | N | arrive → board (waits on the platform if needed) → ride → get off at the next station → exit |

## Build and run

```
make            # gcc -std=c11 -Wall -Wextra -O0 -g, zero warnings
make run        # one default run (mode sem)
make demo       # short --verbose runs in sem and monitor mode
make test       # sem and monitor, also with --dwell-ms=inf and 3 trains:
                # prints only CHECK ... PASS lines
make nosync     # the baseline without synchronization: CHECKs FAIL
make clean      # binaries, build/, leftover /dev/shm and FIFO objects
```

Requires Linux or WSL2 with gcc. `-pthread` and `-lrt` are link flags only
(older glibc keeps `sem_*` in libpthread and `shm_open` in librt).

## Modes (`--mode=`)

| mode | how it works |
|---|---|
| `nosync` | shared counters updated without any lock; passengers poll the platform; no capacity limit; trains do not wait for their turn or for the last passenger to get off. Same work, so the CHECKs show what goes wrong. |
| `sem` | semaphores only: `mutex`, `board_q[2]` (one queue per class) with tickets, `all_aboard` + `sem_timedwait` for "full or D", `unload[m]` / `all_off[m]` for the barrier, `turn[m]` for the order |
| `monitor` | monitor **Station** with the procedures `board()`, `alight()`, `train_arrive()`, `train_depart()`, `train_unload()` and the conditions `c_board[2]`, `c_full`, `c_turn[m]`, `c_unload[m]`, `c_all_off[m]`; the dwell time is `cond_timedwait(&mon, &c_full, D)` |

## Options

| option | meaning | default |
|---|---|---|
| `--mode=NAME` | `nosync`, `sem`, `monitor` | `sem` |
| `--passengers=N` / `--items=N` | number of passenger processes (work items) | 400 |
| `--seconds=T` | passengers keep arriving for T seconds (at most N) | off |
| `--trains=M` | number of train processes (1–8) | 2 |
| `--capacity=K` | seats per train (1–200) | 20 |
| `--reserved=P` | reserved seats of the K (0 ≤ P ≤ K) | 2 |
| `--dwell-ms=D` | dwell time in ms (decimals allowed), or `inf` = leave only when full | 10 |
| `--gap-ms=G` | random 0..G ms between two arrivals | 2 |
| `--travel-ms=T` | time to the next station | 5 |
| `--return-ms=T` | time back to the platform | 5 |
| `--prio-pct=X` | percent of priority passengers | 10 |
| `--seed=S` | random seed (all random choices) | 325 |
| `--csv=FILE` | append one result row to FILE (header written if the file is new) | off |
| `--experiment=`, `--param-name=`, `--param-value=`, `--run=` | labels written into the CSV row | — |
| `--verbose` | print every event and the display lines (demo only) | off |
| `--help` | usage | — |

Unknown options print the usage message and exit with status 2.

## Self-checks (printed in every run)

| CHECK | PASS when |
|---|---|
| `capacity` | max load ≤ K, 0 overloaded departures, 0 boardings while the doors were closed |
| `rode_once` | every passenger rode exactly once (0 stranded, 0 twice) |
| `order` | departures sorted by time are trains 0, 1, …, M−1, 0, … |
| `barrier` | no train opened its doors again before the last passenger of its previous trip got off |
| `reserved` | 0 reserved seats given to a normal passenger while a priority passenger was waiting |
| `ipc_clean` | the shared memory object and the FIFO are gone after the run |

The exit status is 0 only if every CHECK passed.

## Experiments

```
scripts/run_experiments.sh          # E1..E5, 5 runs each (about 1.5 min)
EXPS="E2 E3" scripts/run_experiments.sh 5
python3 scripts/summarize.py > results/summary.md   # median [min–max] tables
```

| file | experiment |
|---|---|
| `results/E1.csv` | nosync vs sem, gap ∈ {0, 1} ms |
| `results/E2.csv` | K ∈ {5, 10, 20, 40}, sem and monitor |
| `results/E3.csv` | D ∈ {0.5, 2, 5, 10, 20, ∞} ms, sem and monitor |
| `results/E4.csv` | M ∈ {1, 2, 3, 4}, sem and monitor |
| `results/E5.csv` | sem vs monitor at default load and at the heaviest E2 load (K = 5) |
| `results/E5_loc.txt` | lines of code of each synchronization part |
| `results/machine.txt` | CPU, cores, RAM, OS, kernel, gcc, WSL2 |

CSV columns: the 12 common columns
`group,experiment,mode,param_name,param_value,run,elapsed_s,ops,throughput_ops_s,avg_wait_ms,max_wait_ms,violations`,
then `overloaded,avg_load_factor,departures,stranded,max_load,closed_door,order_violations,barrier_violations,reserved_violations,rode_twice,sem_ops,sem_ops_per_op,N,M,K,P,D_ms,gap_ms,announcements,checks_failed`.
`ops` = passengers who rode; wait = arrival → boarding.

## Layout

```
include/common.h     shared-memory layout, constants, IPC names, prototypes
include/monitor.h    monitor library interface
src/monitor.c        monitor from semaphores: mon_enter/leave, cond_wait/signal/timedwait
src/ipc.c            create / destroy the shm, every semaphore and the FIFO
src/station.c        the synchronization: SEM, MONITOR and NOSYNC sections
src/main.c           coordinator: options, forks, Ctrl+C, report
src/passenger.c      passenger generator and passenger process
src/train.c          train process
src/display.c        display process (FIFO reader)
src/stats.c          timing, announcements, summary, CHECK lines, CSV
scripts/             run_experiments.sh, summarize.py
```

## Sample output

```
$ ./bin/metro --mode=sem
=== Metro summary: mode=sem N=400 M=2 K=20 P=2 D=10ms gap=0-2ms seed=325 ===
elapsed             : 0.478 s
passengers rode     : 400 of 400 (0 stranded)
throughput          : 836.6 passengers/s
wait (arrive->board): avg 0.016 ms, max 0.747 ms (priority avg 0.005, others avg 0.017)
departures          : 46, avg load factor 0.43, max load 12/20
announcements       : 139 lines on the display
semaphore ops       : 3724 (9.31 per passenger)
CHECK capacity: PASS (sem: max load 12/20, 0 overloaded departures, 0 boardings with closed doors)
CHECK rode_once: PASS (sem: 400 of 400 rode, 0 stranded, 0 rode twice)
CHECK order: PASS (sem: 0 of 46 departures out of the order 0..1)
CHECK barrier: PASS (sem: 0 boardings started before the last rider got off)
CHECK reserved: PASS (sem: 0 reserved seats given to others while a priority passenger waited)
CHECK ipc_clean: PASS (sem: /cse325_g7_shm_9095 and /tmp/cse325_g7_display_9095 removed)
```

Short verbose run (`./bin/metro --mode=sem --passengers=6 --capacity=3 --reserved=1 --verbose`):

```
[    1.757 ms] passenger   0 (norm) boarded train 0, waited 0.008 ms
[    3.644 ms] passenger   1 (norm) boarded train 0, waited 0.005 ms
[    4.459 ms] train 0 departed, trip 0, 3/3 seats
[    5.371 ms] DISPLAY | Train 0 boarding (trip 0)
[    5.391 ms] DISPLAY | Train 0 departed with 3 passengers
...
[    9.770 ms] DISPLAY | Train 0: all 3 passengers off
[   19.319 ms] DISPLAY | All 6 passengers done
```

Not implemented: the optional bonus (a second station with two platforms).
