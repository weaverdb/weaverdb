# lock_perf_bench

Test-only benchmark guarding against performance regressions from locking /
CriticalIO changes (checkpoint cart, `EndCriticalIO`, `cntx_lock`, ...).
Not built by default: `cmake --build <dir> --target weaver_lock_perf_bench`.

## Run one build
    initdb -D /tmp/bdb
    weaver_lock_perf_bench -D /tmp/bdb -b 2048 -m core
Modes: `main core concurrent careful cluster ddl scale`. Output lines:
`BENCH,<case>,<buffers>,<threads>,<ops>,<elapsed_ms>,<ops_per_sec>`.

## Compare commits
Build each commit in its own build dir, then:
    python3 compare.py -n 3 -b 2048 build_old build_new
(first dir is the baseline; prints medians and % delta). Use `-m scale -b 16384`
to check that cost does not grow with buffer pool size.

## Caveats
- `cluster`/`ddl` segfault on commits before #48 (renamerel double close).
- `concurrent` (`concurrent_dml_4t`) has an intermittent pre-existing livelock
  (spin in `_bt_wait_unique` -> `_bt_getroot`); a TIMEOUT there is not
  necessarily a regression.
- Compare on a quiet machine; results are wall-clock.
