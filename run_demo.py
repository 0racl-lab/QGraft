# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (C) 2026 0racl-lab
"""
run_demo.py - the whole loop, end to end.

  python3 run_demo.py            # full run (~5 minutes on a laptop)
  python3 run_demo.py --quick    # smaller run for a smoke test

Stages:
  1. Pretrain a tiny ternary base model WITH GRADIENTS (off-chain).
     It is trained on a mix that is 95% addition, 5% subtraction, so it
     ends up good at "+" and weak at "-".
  2. Freeze it. Publish its hash.
  3. Run several Qubic epochs of evolution with two species:
        "subtractor" - selected on subtraction, must keep addition >= floor
        "adder"      - selected on addition, must keep subtraction >= floor
     Miners hill-climb with seed-encoded trit flips; computors verify by
     deterministic recomputation; a cheating miner and a faulty computor
     are caught.
  4. Report: before/after accuracy on fresh data, how many weights changed,
     how many bytes the evolved organisms take on-chain, a determinism
     check, and a mini "chatbot" that routes each prompt to a species.
"""

import json
import sys
import time

import numpy as np

import ternary_lm as T
import evolve as E
import qubic_sim as Q

QUICK = "--quick" in sys.argv
BASE_STEPS = 3000 if QUICK else 10000
EPOCHS = 3 if QUICK else 6
MINER_BUDGET = 40 if QUICK else 120

lines = []


def log(msg=""):
    print(msg, flush=True)
    lines.append(msg)


def main():
    t0 = time.time()
    log("STAGE 1 - pretrain ternary base model with gradients (off-chain)")
    rng = np.random.default_rng(0)
    corpus = T.make_problems(rng, 20000, "mix", subtract_share=0.05)
    base = T.train_base(rng, corpus, steps=BASE_STEPS, log_every=2000)
    np.savez("base_model.npz", *base)
    n_params = sum(w.size for w in base)
    dist = Counter_trits(base)
    log(f"  {n_params:,} ternary weights  (-1: {dist[-1]:.0%}, 0: {dist[0]:.0%}, +1: {dist[1]:.0%})")
    log(f"  packed size at 1.58 bits/weight: ~{n_params * 1.58 / 8 / 1024:.0f} KB")
    log(f"  base model hash (published on-chain): {E.weights_hash(base)[:32]}...")

    fresh = np.random.default_rng(2024)
    test_add = T.make_problems(fresh, 2000, "+")
    test_sub = T.make_problems(fresh, 2000, "-")
    base_add, base_sub = T.accuracy(base, test_add), T.accuracy(base, test_sub)
    log(f"  base accuracy on fresh data:  addition {base_add:.1%}   subtraction {base_sub:.1%}")

    log("\nSTAGE 2/3 - Qubic epochs: evolve species on the frozen base")
    prng = np.random.default_rng(7)
    def make_species(name, op, guard_op, base_guard_exact):
        guard = T.make_problems(prng, 600, guard_op)
        floor = T.token_accuracy(base, *T.training_examples(guard)) - 0.01
        return E.Species(name, op, guard_op, T.make_problems(prng, 3000, op), guard,
                         guard_floor=floor, hidden_guard_floor=base_guard_exact - 0.03)
    species = {"subtractor": make_species("subtractor", "-", "+", base_add),
               "adder": make_species("adder", "+", "-", base_sub)}
    for sp in species.values():
        log(f"  species {sp.name:<10}: selected on '{sp.op}', must not forget '{sp.guard_op}'")

    miners = []
    for i in range(3):
        miners.append({"name": f"miner-S{i}", "species": "subtractor", "honest": True,
                       "budget": MINER_BUDGET, "rng": np.random.default_rng(100 + i)})
    for i in range(1):
        miners.append({"name": f"miner-A{i}", "species": "adder", "honest": True,
                       "budget": MINER_BUDGET, "rng": np.random.default_rng(200 + i)})
    miners.append({"name": "cheater", "species": "subtractor", "honest": False,
                   "budget": 0, "rng": np.random.default_rng(666)})
    log(f"  {len(miners)} miners (1 dishonest), {Q.N_COMPUTORS} computors "
        f"(1 faulty), quorum {Q.QUORUM}/{Q.N_COMPUTORS}")

    ledger = []
    for ep in range(1, EPOCHS + 1):
        Q.run_epoch(ep, base, species, miners, ledger, log)

    with open("ledger.json", "w") as f:
        json.dump(ledger, f, indent=1)

    log("\nSTAGE 4 - results on fresh data nobody optimised against")
    organisms = {n: E.rebuild(base, sp.lineage) for n, sp in species.items()}
    for n, w in organisms.items():
        a, s = T.accuracy(w, test_add), T.accuracy(w, test_sub)
        lin = species[n].lineage
        log(f"  {n:<10}: addition {base_add:.1%} -> {a:.1%}   "
            f"subtraction {base_sub:.1%} -> {s:.1%}")
        log(f"              {E.diff_count(base, w)} weights changed, "
            f"lineage = {len(lin)} seeds = {len(lin) * 8} bytes on-chain")

    log("\n  determinism check: rebuild the subtractor 3 times from base + seeds")
    hashes = {E.outputs_hash(T.generate(E.rebuild(base, species['subtractor'].lineage),
                                        [p for p, _ in test_sub[:300]])) for _ in range(3)}
    log(f"  distinct output hashes: {len(hashes)}  -> {'bit-identical' if len(hashes) == 1 else 'MISMATCH'}")

    log("\n  mini 'chatbot': route each prompt to the species for its operator")
    router = {"+": organisms["adder"], "-": organisms["subtractor"]}
    demo = np.random.default_rng(31337)
    for p, a in T.make_problems(demo, 8, "mix", subtract_share=0.5):
        w_base = T.generate(base, [p])[0]
        w_evo = T.generate(router[p[2]], [p])[0]
        log(f"    {p}  base: {w_base} {'ok' if w_base == a else 'x '}   "
            f"evolved: {w_evo} {'ok' if w_evo == a else 'x '}   (true {a})")

    log(f"\n  total time {time.time() - t0:.0f}s; ledger written to ledger.json")
    with open("demo_output.txt", "w") as f:
        f.write("\n".join(lines) + "\n")


def Counter_trits(ws):
    allw = np.concatenate([w.ravel() for w in ws])
    return {t: float((allw == t).mean()) for t in (-1, 0, 1)}


if __name__ == "__main__":
    main()
