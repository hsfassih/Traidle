# Backtest Phase 1 Notes

## Applicability amendment (A2)

Custom-signal `valid_timeframes` are now checked at the timeframe where each
reference is evaluated: the step timeframe, an explicit `@scope`, or otherwise
the entry timeframe. The PDH/PDL, kill-zone, and 2h/4h EDT validity rules were
not weakened.

| Strategy | N/A before | N/A after | Change |
|---|---:|---:|---:|
| `amd_power_of_3` | 10 | 9 | -1 |
| `indices_session_sequence` | 4 | 0 | -4 |
| `new_york_retracement` | 6 | 4 | -2 |
| `new_york_reversal` | 6 | 4 | -2 |
| `weekly_profiles_tgif` | 2 | 0 | -2 |
| **Total** | **28** | **17** | **-11** |

The manifest builder was run twice; both generated files had identical SHA-256
hashes after each run.

## Verification, deviations, and limits

- The standalone backtest targets built with MSYS2 MinGW and nlohmann-json;
  no Boost or OpenSSL dependency is used by this project.
- The replay test passed all 387 checks. The optional `tests/data` fixture
  cases were skipped because the named fixture files are absent.
- Independently, the existing `storage/btcusdt/one_week.csv` and
  `storage/fx_eurusd/one_week.csv` both passed `--check-stored-indicators`:
  zero blank mismatches and maximum relative error below `5e-10`.
- The 2.6-million-candle, single-thread synthetic 1m replay reported
  approximately 626,360 candles/second on this Windows MinGW environment.
  Linux performance/build behavior remains unverified.
- Scanner output for the flat `<root>/<symbol>` layout defaults `market` to
  `binance`, because that layout carries no provider directory. This is not
  inferred from the ticker; review/change the market in the draft when needed.
- `pipeline_common.cpp` is compiled to reuse
  `pipeline::englishNameForInterval`. Its otherwise-unused candle writer
  references `VisualizationServer::push`, so the standalone target provides
  a no-op link stub; replay does not call that writer or the stub.
- The main `traidle` target compiled its objects but failed at the MinGW link
  step with extensive unresolved Boost.Beast/Boost runtime symbols from
  `capital_api.cpp`. The root CMake project registers no CTest tests, so no
  existing CTest suite could run in this configuration.
- Deterministic replay content and digests match across worker counts and
  symbol orders. The manifest still records the requested `jobs` value, and
  the replay report retains its explicitly non-deterministic throughput
  section; therefore complete JSON files are not byte-identical across job
  counts. The test compares deterministic fields after excluding those
  execution/performance fields.

## Open questions

- Decision 8 remains proposed: confirm or reject filling a stop/beyond entry
  gapped through at the worse of its trigger and candle open.
- `amd_power_of_3` depends on custom signal `monthly_open`, whose
  `numeric_definition` is null. Resolve as `unresolvable_ref` or exclude the
  affected strategy/run until it is defined.
- Confirm flat-layout scan market assignment and review all generated draft
  classifications before replay.
- The remaining specification questions in section 12 of
  [`backtest_spec.md`](./backtest_spec.md) remain open; Phase 1 does not resolve
  execution assumptions, cost assumptions, inventory assignments, or live
  synchronization policy.
