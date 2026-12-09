# QGraft

**Evolve AI by grafting tiny seed-encoded mutations onto a home-grown ternary language model, verified the Qubic way.**

QGraft is a laptop-sized prototype of **Aigarth-style evolution on top of a home-grown ternary language model**, run as a mock Qubic useful-proof-of-work protocol.

Pure Python + numpy. No GPU, no torch, and no outside model weights or code: everything here, from training to integer inference, is written from scratch.

```
python3 run_demo.py --quick   # ~2 min smoke test
python3 run_demo.py           # full run, ~10 min on 2 cores
```

## What it does

1. **Pretrain a base model with gradients (off-chain).** A tiny window-MLP language model with ternary {-1, 0, +1} weights (absmean ternary quantisation and the straight-through estimator, both published, open techniques). It learns character-level arithmetic: given `23+45=` it generates `068`. Its training mix is 95% addition, 5% subtraction, so it ends up good at `+` and weak at `-`.
2. **Freeze it and publish its hash.**
3. **Evolve species on top of it**, once per epoch:
   - **Genome = base hash + a lineage of 64-bit seeds.** Each seed expands deterministically into 1-4 trit flips. An organism that differs from the base in hundreds of weights is a few hundred bytes on-chain.
   - **Miners** hill-climb from the current champion on a public practice set and submit `(seeds, claimed score)`.
   - **Commit-reveal hidden tests.** Computors commit to `sha256(secret)` before mining and reveal afterwards. The hidden test set is generated from the secret.
   - **Verification by recomputation.** Each of 5 computors rebuilds every submission from base + seeds and re-scores it. Inference is pure integer maths, so honest computors get bit-identical output hashes. A 4/5 quorum must agree (Qubic uses 451/676).
   - **Selection.** The verified submission with the best hidden-test score wins, but only if it beats the champion on the same hidden set and hasn't forgotten its guard skill.
   - A **dishonest miner** (inflated claims) and a **faulty computor** (wrong results) are included to show both get caught.
4. **Report**: before/after accuracy on fresh data, weights changed, bytes on-chain, a determinism check, and a mini "chatbot" that routes each prompt to the right species.

## Results of the full run (6 epochs)

| | Addition | Subtraction | Weights changed | On-chain size |
|---|---|---|---|---|
| Base model | 92.8% | 33.8% | - | base hash only |
| `subtractor` lineage | 92.2% | 36.9% | 162 | 77 seeds = 616 bytes |
| `adder` lineage | 93.5% | 33.8% | 56 | 24 seeds = 192 bytes |

Accuracy is measured on 2,000 fresh problems per operation that nobody optimised against. The cheating miner was rejected in all 6 epochs, the faulty computor was outvoted every time, and rebuilds from base + seeds were bit-identical.

## Files

| File | What it is |
|---|---|
| `ternary_lm.py` | Ternary model: float STE training, integer-only deterministic inference, generation |
| `evolve.py` | Seed-encoded trit-flip mutations, lineage rebuild, species, miner hill-climbing |
| `qubic_sim.py` | One epoch of the protocol: commit, mine, reveal, quorum verify, select |
| `run_demo.py` | The whole pipeline end to end |
| `ledger.json` | Written by each run: everything that would go on-chain, epoch by epoch |
| `demo_output.txt` | Console log of the last full run |

## What I learned building it

- **The protocol side works cleanly.** Determinism, seed genomes, commit-reveal and quorum verification are cheap and robust. Cheating is trivially caught because anyone can recompute.
- **The learning side is the bottleneck.** Random trit flips *nudge* a pretrained model; they don't teach it a new skill quickly. Fresh-data gains are a few percentage points over thousands of mutations.
- **Overfitting is the main trap.** A first version with a small (600-problem) practice set and exact-match fitness improved practice scores from 37% to 44% while fresh-data accuracy didn't move. Larger practice sets, teacher-forced token accuracy (a smoother fitness), and small mutations (≤4 flips) fixed that. This is exactly why hidden commit-reveal tests matter in the real thing.
- **Gradients for pretraining, evolution for adaptation** is the realistic split. A more sample-efficient next step would be proper evolution strategies (many seeded perturbations combined into one update, all integer), instead of (1+1) hill-climbing.

## Simplifications vs. a real Qubic deployment

- Window MLP instead of a transformer (same protocol, shorter integer inference path).
- One process simulates every miner and computor; "epochs" take seconds instead of a week.
- The router is hard-coded by operator symbol. In the full idea it would also be evolved.
- Practice and hidden sets are synthetic arithmetic. Real ones would be rotating, community-contributed test suites (maths, code with unit tests, Qubic contract tasks).

## Where this goes next

This prototype is Phase 0 of a wider plan for a verifiable, paid-per-response inference market on Qubic: the contract holds the model hash, lineage seeds and escrow, staked inference nodes run the model off the tick path (in the same pattern as Oracle Machines), and computors spot-check answers by re-running them.

- **Base model.** Qubic trains its own ternary base model (125M for testnet, 500M for mainnet v1, 2B general-purpose). An optional fast track launches on Microsoft's open BitNet b1.58 2B4T weights, run in Qubic's own integer-only kernels, and swaps to the home-grown model by computor vote once it's ready.
- **Privacy tiers.** Checking answers by re-running them means checkers see prompts, so users pick a tier:

| Tier | How it works | Who can see the prompt |
|---|---|---|
| Public | Plain inference, spot-checked | Assigned node and checkers |
| Confidential | Hardware enclave nodes | Chip vendor, in theory |
| Private | Prompt split across 3 nodes (multi-party computation) | Nobody, unless all 3 collude |
| Local | User runs the model themselves (one-off download, then seed-only updates) | Nobody |

Ternary integer models suit the Private tier well: with public weights of -1, 0 or +1, most of the work is additions each node can do on its own share.

## Author

Concept and design by **[0racl-lab](https://github.com/0racl-lab)**, December 2026.

## License

Copyright (c) 2026 0racl-lab.

QGraft is dual-licensed under either of

- MIT License ([LICENSE-MIT](LICENSE-MIT))
- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))

at your option. Any contribution you submit is dual-licensed the same way, unless you state otherwise.
