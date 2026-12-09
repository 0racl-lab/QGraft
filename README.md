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

This prototype is Phase 0 of a wider plan: a **verifiable, paid-per-response AI inference market on Qubic**. Users send a prompt and a fee, a node runs the model, and the network can prove the answer wasn't faked, because ternary integer inference gives bit-identical output on any machine and anyone can re-run it.

The design splits the work by what each part of Qubic is good at:

```
 Users / other contracts
          │  prompt + locked fee
          ▼
 ┌─────────────────────────┐   data query    ┌──────────────────┐
 │   Inference contract    │ ──────────────▶ │ Oracle Machines  │
 │   (on-chain, in tick)   │ ◀────────────── │ (outside data)   │
 └─────────────────────────┘  hash-locked    └──────────────────┘
     │  assign      ▲  answer   snapshot
     ▼              │  + hash
 ┌──────────────────┐   ┌──────────────┐   ┌───────────────────┐
 │ Inference nodes  │   │  Computors   │   │ Evolvers (miners) │
 │ run the model    │   │ spot-check,  │   │ mine seed         │
 │ off the tick     │   │ quorum vote  │   │ lineages          │
 └──────────────────┘   └──────────────┘   └───────────────────┘
```

### What is the smart contract (SC)?

The **inference contract** is the only part that lives on-chain. It runs inside Qubic's tick on every computor, so it must stay small and fast. It holds **rules and money, never the model**:

- the **model's identity**: the hash of the approved base model plus the current champion **lineage** (the seed list this prototype evolves, a few hundred bytes)
- **escrow**: the user's fee is locked when they ask and released only when a valid answer arrives
- the **fee split**, **node bonds** and **slashing** rules
- **routing rules** (which lineage answers which kind of prompt)
- the **hidden-test commits** used to pick each epoch's champion lineage

The model weights themselves (about 400 MB for a 2B ternary model) are far too big for contract state. They're distributed off-chain and anyone can check them against the on-chain hash.

### What is an oracle here?

An **oracle** brings in facts from outside the chain that nobody on-chain can compute, such as a price, a sports result or the contents of a web page. Qubic's **Oracle Machines** already do this: a contract sends a query, Oracle Machine nodes fetch the answer asynchronously, and computors confirm the reply.

In QGraft, oracles do **not** run the AI. Their job is narrower:

- If a prompt needs outside data ("summarise today's QU price action"), the contract first asks an Oracle Machine.
- The oracle's reply is **hashed and locked in** before inference starts.
- The model's input becomes `prompt + model hash + lineage + oracle snapshot`, all fixed, so the answer can still be re-run exactly.

This split matters because the two kinds of work are trusted in opposite ways. **Oracle data can't be recomputed**, so it needs several independent sources agreeing. **Inference can be recomputed**, so one node does the work and a few others check it. Keeping them separate also keeps blame separate: bad oracle data is disputed in the oracle system, never by slashing inference nodes that ran the model correctly.

### What is a node, and who runs them?

A **node** is a machine that does work for the network. Four kinds take part:

| Node | Runs | Proves honesty by | Paid by |
|---|---|---|---|
| **Inference node** | The approved ternary model on a CPU, answering assigned prompts | Posting a bond that is slashed if a spot-check fails | Its share of each fee |
| **Computor** | Qubic consensus, the contract code, and spot-check re-runs | Quorum: 451 of 676 must agree | Verification share of fees |
| **Oracle Machine node** | External data fetches | Agreement between sources, disputes | Oracle fee per query |
| **Evolver (miner)** | Evolution search: tries seeds, submits improved lineages | Computors rebuild and re-score every claim against hidden tests | Royalty each time its seeds are used |

The life of one request:

1. A user locks a fee and sends a prompt.
2. (Optional) An Oracle Machine snapshot is fetched and hash-locked.
3. Randomness from the tick picks one inference node, so nobody chooses their requests.
4. The node runs the model and returns the answer plus an output hash.
5. The contract releases the fee split. If the node misses its deadline, the user is refunded and the request is reassigned.
6. A random sample of answers (for example 5%) is re-run by randomly chosen computors.
7. A mismatch goes to a quorum vote; a cheating node loses its bond and the user is refunded.

### The open choices

These are design decisions still to settle, with the current leaning:

- **Who runs inference nodes?**
  - *Computors themselves:* already trusted and staked, but it adds load and politics to the consensus layer.
  - *A separate staked node set (leaning):* anyone with a CPU and a bond can join; computors only check. This keeps consensus lean and needs only a contract, not a core protocol change, mirroring how Oracle Machines sit beside the core.
- **Should inference reuse Oracle Machine plumbing or get its own node type?** Reusing the existing query, reply and reveal flow is faster to build; a dedicated node type is cleaner long-term.
- **How much checking?** Cheating must lose money on average: the bond slashed must exceed the fee saved divided by the check rate. At a 5% check rate, the slash must be over 20 times the fee. New nodes start at a higher check rate and earn their way down.
- **Which base model?**
  - *Home-grown (planned):* Qubic trains its own ternary model, about 125M parameters for testnet, 500M for mainnet v1 and 2B general-purpose, published with its code and data list so anyone can reproduce it.
  - *Optional fast track:* launch on Microsoft's open BitNet b1.58 2B4T weights, run in Qubic's own integer-only code, then swap to the home-grown model by computor vote. It's faster to launch, but seeds mined on BitNet don't carry over and it weakens the community story while it's live.
  - *Long-term research:* growing the base model itself with Aigarth/Neuraxon instead of gradients.
- **Who writes the hidden tests?** Whoever writes the tests steers the model, so tests come from several staked providers, are used once each and can be challenged by anyone.
- **What does the fee split look like?** A starting proposal for a computor vote: 55% serving node, 10% verifiers, 10% evolver royalties, 5% oracle pass-through when used, 20% burned. The burn makes fake requests to yourself a guaranteed loss.

### Privacy tiers

Checking answers by re-running them means checkers see the prompt, so users choose a tier:

| Tier | How it works | Speed | Who can see the prompt |
|---|---|---|---|
| Public | Plain inference, spot-checked | Fastest, cheapest | Assigned node and checkers |
| Confidential | Hardware enclave nodes | Near normal | Chip vendor, in theory |
| Private | Prompt split across 3 nodes (multi-party computation) | Roughly 10–100x slower (estimate) | Nobody, unless all 3 collude |
| Local | User runs the model themselves: one-off download, then seed-only updates | Their own hardware | Nobody |

Ternary integer models suit the Private tier unusually well: with public weights of -1, 0 or +1, most of the work is additions each node can do on its own share without talking to the others.

### Roadmap

| Phase | What | Gate to the next phase |
|---|---|---|
| 0 · Prototype | This repo: evolution, verification, cheat detection | Done |
| 1 · Spec + first model | Integer-only reference kernels, tokenizer and decoding spec; train a 125M home-grown model | Bit-identical outputs across 3 CPU types and 2 operating systems |
| 2 · Testnet market | Contract and node software on testnet; escrow, assignment, spot-checks, slashing, oracle snapshots | Every planted cheat caught; zero determinism faults |
| 3 · Mainnet v1 | 500M model, narrow public tasks, fees and bonds set by vote | Computor vote (451 of 676) |
| 4 · Evolution live | Staked test providers, evolved lineages, router, evolver royalties, 2B model | Ongoing |

## Author

Concept and design by **[0racl-lab](https://github.com/0racl-lab)**, December 2026.

## License

Copyright (c) 2026 0racl-lab.

QGraft is dual-licensed under either of

- MIT License ([LICENSE-MIT](LICENSE-MIT))
- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))

at your option. Any contribution you submit is dual-licensed the same way, unless you state otherwise.
