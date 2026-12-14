# QGraft.h: execution fee and state-size review

> **Status: implemented in v8.** The contract uses a 4,096-slot checks ring rather than the 1,024 proposed below (a check now holds the server back, so more headroom is cheap), giving 3,777,112 bytes of state (v7: 10,715,728). The keeper fee is 100 QU, settable by vote. All three attacks (T8 sample flood, T9 empty reserve, T10 keeper spam) are in qgraft-sim step 14, and v8 clears them.

A review of contract v7 against Qubic's execution-fee model, as documented in qubic/core-lite's `doc/execution_fees.md`. Nothing in the contract has been changed yet; this lists what to change and why.

## How Qubic charges contracts

- Every contract has an **execution fee reserve**, set at IPO to the final IPO price × 676. While it's positive the contract runs; at zero it goes **dormant**: user procedures fail (any QU sent is refunded) and tick procedures are skipped. `BEGIN_EPOCH` and `END_EPOCH` still run.
- The reserve is charged in proportion to execution time, and **every tick in which a contract's state changes (`state.mut()`) also costs the time to recompute the digest of its state.** For a large state that can cost more than the procedures themselves.
- A contract refills its reserve by **burning QU**: `qpi.burn(amount)` adds to its own reserve. Anyone can also top it up through QUtil's `BurnQubicForContract`.
- The doc's advice: check inputs before any `state.mut()`, keep arrays reasonably small, charge for procedures, and don't fully refund failed calls, because cheap failed calls can drain the reserve.

## Measured state size

Compiled against the mock QPI (`Array<T, N>` is exactly `N × sizeof(T)`, as in the real QPI; hash maps are estimated separately):

| Table | Entries | Size | Peak live entries in the 600-node simulation |
|---|---|---|---|
| `checks` | 16,384 | 3.54 MB | 107 |
| `sessions` | 16,384 | 2.62 MB | 3,181 |
| `votes` | 4,096 | 1.54 MB | 70 |
| `samples` | 16,384 | 1.18 MB | 5 |
| `requests` | 4,096 | 1.11 MB | 0 (the scale run uses sessions only) |
| `lineages` | 16 × 512 seeds | 0.33 MB | |
| `nodes` | 1,024 | 0.25 MB | |
| Everything else, plus hash maps (estimated) | | about 0.45 MB | |
| **Total** | | **about 11 MB** | |

The peaks come from `qgraft-sim`'s scale run (contract v7, 10 minutes, 60% utilisation), which now records them as `ring_peaks`: about 3,200 sessions, 107 checks, 5 samples, 70 votes. The tables were sized in v7 for safety against flooding (the T1–T3 exhaustion findings), not for real load.

## Findings

| # | Severity | Finding | Fix |
|---|---|---|---|
| E1 | High | **State is about 11 MB and is written nearly every tick under load**, so the contract pays to re-digest 11 MB per tick. Over 90% of it is empty ring slots. | Size each table to evidence, and make flooding impossible with per-node caps instead of huge tables (below). Target about 3 MB, roughly 70% less digest work. |
| E2 | High | **Most calls are free.** 19 of the 26 public procedures return the whole invocation reward at the top, whether the call succeeds or not, and Qubic has no transaction fees. Junk calls mostly exit early, before any write, which is cheap; but every call still costs the reserve execution time. | Follow the doc: keep calls free only where the caller is already bound (a computor attesting, the node that owns the session). For keeper and reporting procedures (`ExpireRequest`, `ExpireSample`, `FinalizeSession`, `ReassignPeer`, `ReportShard`), require a small minimum reward and burn it, which also refills the reserve. On errors, burn a small part instead of refunding everything. |
| E3 | Medium | **Writes before failing.** `RequestInference` and `OpenSession` advance their ID counters while probing for a free slot, so a call that then fails as full, or finds no host, still writes state and still triggers a digest. A user repeatedly opening sessions for a model with no hosts causes a write every time. | Probe using a local copy of the counter and write it once, only on success. |
| E4 | Medium | **No dormancy plan.** QGraft holds users' escrow and nodes' bonds. If the reserve ever hits zero, `CloseSession`, `FinalizeSession` and `ExitNode` fail, and that money is stuck until someone refills the reserve. | `END_EPOCH` runs even when dormant, so give it a safety valve: when `qpi.queryFeeReserve(SELF_INDEX)` is below a threshold, close expired sessions and return their escrow there. Expose the reserve in `GetInfo`, and make the burn share a shareholder-voted parameter so it can be raised before trouble. |
| E5 | Low | `PickNode` loops over every node, twice when the operator cap blocks the first pass, on every `OpenSession`: up to 2,048 node reads per call at 1,024 nodes. | Acceptable now. Later, keep a per-model list of hosts with free capacity. |
| E6 | Good | **QGraft's burns refill its own reserve.** After the 60% node, 10% verifier and 10% royalty shares, the rest of every fee is burned (the shareholder share defaults to 0), and so are slashes and forfeited deposits. `qpi.burn(amount)` adds all of that to QGraft's reserve, so the contract's fee income grows with its usage. | Keep it. Confirm on a testnet that the one-argument `qpi.burn` credits the calling contract's own reserve, as the doc says. |
| E7 | Good | **Nothing runs per tick.** QGraft has no `BEGIN_TICK` or `END_TICK`, so an idle QGraft costs nothing between calls, and the epoch procedures only loop over small tables (models, lineages, submissions, 676 computors). | None. |
| E8 | Info | **The IPO price sets the starting reserve** (final price × 676). QGraft's IPO is also its runway. | Factor the reserve into the IPO proposal; on the testnet, measure what a busy epoch costs. |

## Proposed table sizes (v8)

| Table | Now | Proposed | Bound that makes it safe |
|---|---|---|---|
| `sessions` | 16,384 | 8,192 | Open sessions can't exceed nodes × max sessions per node: 1,024 × 6 = 6,144 |
| `checks` | 16,384 | 1,024 | Peak 107 at 600 nodes; add a cap of 4 open checks per node |
| `samples` | 16,384 | 4,096 | Peak 5; add a cap of 4 unrevealed samples per node, so the worst case is 1,024 × 4 |
| `votes` | 4,096 | 1,024 | Peak 70; live votes are still never evicted (T2 fix) |
| `requests` | 4,096 | 512 | The one-off path; sessions carry the load |

With the per-node caps, a single node can no longer fill a table, which is what the exhaustion findings were really about; the large tables were the blunt fix. Estimated new total: about 3.2 MB.

## How to verify

1. Port QGraft.h into core-lite, the node behind the [all-in-one Qubic dev kit](https://github.com/double-k-3033/aio-qubic-dev-kit), and build the contract unit tests (`BUILD_TESTS=ON`, GoogleTest).
2. Run it on the kit's local 676-computor testnet and read the reserve with `qpi.queryFeeReserve`, or `qubic-cli -qutilqueryfeereserve`, over a busy epoch, before and after the v8 sizes.
3. Re-run `qgraft-sim`'s exhaustion step (14) with the v8 sizes and per-node caps; it must still pass T1–T7.

Source: qubic/core-lite, `doc/execution_fees.md`; measurements from this repo's contract and qgraft-sim v7.
