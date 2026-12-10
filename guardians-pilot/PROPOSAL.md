# Proposal: Inference Checks for Network Guardians

2026-12-09 · 0racl-lab

## Summary

Add an opt-in **inference check** to Network Guardians scoring: the monitor sends a fixed prompt to a small AI model running beside a Lite node, and the node must return the exact expected output hash. Correct answers earn points, as uptime and sync do today.

It needs no change to Qubic core, consensus or the Lite node, and no smart contract. It adds one check to the monitor and one optional Docker sidecar for operators. In return, it turns the Lite network from paid availability into a proven, decentralised AI compute network, and tests the key property (identical AI output on every machine) across hundreds of real nodes.

## Try it now

Everything in this proposal can be tried today from this folder: a Docker sidecar for operators, the monitor-side tools, and an optional harness to share an anonymous sample from your machine. See the [pilot README](README.md).

## Why

Guardians rewards currently pay for being online and in sync. That strengthens the network, but the work itself produces nothing anyone outside Qubic would pay for. An inference check makes the same machines prove they can do useful work, and sets up a path where users eventually pay for it.

- **Lite node hardware already fits.** Lite nodes run strong AVX2/AVX512 CPUs with plenty of RAM. A ternary language model, with every weight set to -1, 0 or +1, runs fast on exactly that hardware, with no GPU.
- **The answer can be checked without trust.** Ternary inference can be done entirely in integer maths, so every honest machine returns bit-identical output for the same prompt. The monitor knows the correct output hash in advance, so a node can't fake the work, and the check is as cheap as the existing health checks.
- **It fits Qubic's story.** Ternary logic, CPU-based compute and useful proof-of-work are already Qubic's themes. This puts them to work on the Lite network that Guardians is growing.
- **It's proven at small scale.** The QGraft prototype ([github.com/0racl-lab/qgraft](https://github.com/0racl-lab/qgraft)) trains a small ternary model, evolves it with seed-encoded mutations, and verifies it by recomputation. Rebuilds were bit-identical, and a cheating participant was caught every time.

## How the pilot works

Each check is one short prompt with one known right answer. The monitor never runs the model during checks; it only compares hashes.

1. **A reference model is published.** A small ternary model (about 125M parameters, roughly 25 MB) with its weights hash, tokenizer and integer-only inference code. Anyone can download it and reproduce every answer.
2. **Expected answers are prepared.** Before each epoch, a batch of prompts is generated from a secret seed, whose hash is published, and run through the reference implementation. The monitor stores only each prompt's expected output hash.
3. **The monitor sends a check.** Alongside its usual health check, it sends a node one prompt, picked at random, to the sidecar's inference port.
4. **The node answers.** The sidecar runs the model with fixed (greedy) decoding and returns the hash of its output, within a time limit.
5. **The monitor scores it.** A matching hash in time passes; a wrong hash, a timeout or no answer fails. The pass rate becomes the node's inference score for the epoch.
6. **Results are published.** After the epoch, the prompt seed is revealed so anyone can recompute the expected hashes and audit the scoring.

## What changes

The change is small on both sides, and operators who don't opt in are unaffected.

**For Guardians**

- One new check type in the monitor: send a prompt, compare a hash. No model runs on the monitor during checks.
- An epoch job that generates prompts from the committed seed and computes expected hashes with the reference code (minutes of CPU per epoch).
- A new score column on guardians.qubic.org, and a scoring weight (see the next section).

**For operators**

- One optional Docker container next to `qubiccore/lite`, exposing one inference port. It ships the reference model and code, pinned by hash.
- Expected footprint: a 125M ternary model is about 25 MB on disk and well under 1 GB of RAM while running. Each check takes a fraction of a CPU-second on Lite-class hardware. These are estimates to confirm in the pilot.
- No new identity: the sidecar answers under the node's existing operator ID, so the one-node-per-IP and one-type-per-operator rules stay as they are.

## An optional second mode: Prep

The same sidecar can also run **Prep** jobs: deterministic data preparation (normalise, filter, deduplicate, tokenize) that turns open datasets into training shards for the home-grown model. A job's output hash is identical on every honest machine, so the monitor verifies it by re-running a sample, exactly like an inference check. It gives operators useful work that helps build the model before there is any demand for answers. The pilot kit includes it; it can be scored later, or simply left on as a contribution.

## Scoring proposal

Start the inference check as a bonus, so no operator loses rewards by not opting in during the pilot. Fold it into the main score only once it has proven reliable.

| Score | Today | Pilot (bonus) | After the pilot |
| --- | --- | --- | --- |
| Uptime | 60% | 60% | 50% |
| Sync | 40% | 40% | 30% |
| Inference checks | none | up to +10% on top, opt-in | 20% |

The pass rate for inference checks would count the same way as uptime: successful checks divided by total checks sent. The pool split (80% Lite, 20% Bob) and the eligibility thresholds stay unchanged. The percentages are a starting point for the Guardians team to set.

## After the pilot

The pilot is the first of three steps. Each later step happens only if the one before it works, and none is required for the pilot to be worth doing.

1. **Pilot: inference checks in Guardians scoring.** Proves identical output across hundreds of real machines, and measures footprint and response times.
2. **Testnet market.** An inference smart contract (escrow, bonded nodes, random assignment, spot-check re-runs and slashing) runs on a Core Lite devnet with real requests. A design sketch already exists in the QGraft repo.
3. **Paid, verified inference.** Guardians nodes that opt in serve paid requests through the contract. Rewards shift from a pool split by uptime towards fees for verified answers, so the network starts to pay for itself.

Later work, outside this proposal: a larger home-grown model, evolving specialist versions of it Aigarth-style, and privacy options for prompts.

## Risks and open questions

The main technical risk is non-determinism across CPUs; the main abuse risk is one machine answering for many. Both are things the pilot is designed to measure.

| Risk | What could happen | Mitigation |
| --- | --- | --- |
| Output differs across CPUs | Honest nodes fail checks | Integer-only reference code, no floating point; a pre-pilot test on several CPU types (AVX2, AVX512, AMD and Intel) |
| One machine answers for many nodes | Relay abuse, unearned points | Existing one-node-per-IP rule; tight time limits; unpredictable prompts from a committed secret seed |
| Answers shared between nodes | Points without running the model | Prompts are random per check and unknown until sent; at most a few seconds to answer |
| Sidecar slows the Lite node | Worse sync scores | Small model, CPU limits on the container; measured during the pilot |
| Model or code tampering | Wrong expected answers | Weights and code pinned by hash; seed revealed after each epoch so anyone can audit |

**Open questions for the Guardians team**

- [ ] Is a bonus-only score acceptable for the pilot, and how large?
- [ ] Which inference port and time limit fit the current monitor?
- [ ] How many pilot nodes would be enough before folding the check into the main score?
- [ ] Should the reference model and sidecar live under the Qubic GitHub organisation or stay community-maintained?

## Next steps

The ask is a yes in principle to a small pilot; everything on the operator side can be built before any change to the monitor.

1. **0racl-lab:** publish the 125M reference model, integer-only inference code and sidecar image, all pinned by hash.
2. **0racl-lab:** run the determinism test across several CPU types and publish the results.
3. **Guardians team:** add the check to the monitor for a handful of volunteer nodes.
4. **Together:** run one epoch as a pilot, review pass rates, footprint and response times, then decide on scoring.

**Links**

- [QGraft prototype and plan](https://github.com/0racl-lab/qgraft)
- [Network Guardians](https://github.com/qubic/network-guardians)
- [Qubic Core Lite](https://github.com/qubic/core-lite)
- [Qubic oracle designs (HttpRead, ContentRead)](https://github.com/0racl-lab/qubic-oracle-designs)
