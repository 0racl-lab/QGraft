# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (C) 2026 0racl-lab
"""
qubic_sim.py - a mock of how Qubic could run the evolution as useful proof-of-work.

One EPOCH (a Qubic week, compressed to seconds here):

  1. COMMIT   The computors pick a secret and publish sha256(secret). The
              hidden test set for this epoch is generated from that secret,
              so nobody can see it yet, but nobody can change it later.
  2. MINE     Miners take each species' current champion lineage, hill-climb
              on the PUBLIC practice set, and submit
              (species, new_seeds, claimed_practice_score).
              One miner is dishonest and submits random seeds with an
              inflated claim.
  3. REVEAL   The secret is revealed; anyone can check it against the commit.
  4. VERIFY   Every computor independently rebuilds every submission from
              base + seeds, re-scores it, and hashes its outputs. Because
              inference is pure integer maths, honest computors get
              bit-identical hashes. A quorum (here 4 of 5, Qubic uses 451 of
              676) must agree. One computor is faulty and gets outvoted.
              Claims that don't reproduce are rejected.
  5. SELECT   For each species, the verified submission with the best
              HIDDEN-test score wins, but only if it beats the current
              champion on the same hidden set. Its seeds are appended to
              the champion lineage and the miner is rewarded.

Everything that would go on-chain is appended to ledger.json.
"""

import hashlib
import json
import secrets
from collections import Counter

import numpy as np

import ternary_lm as T
import evolve as E

N_COMPUTORS = 5
QUORUM = 4
HIDDEN_N = 1000


def hidden_tests(secret_hex, op, guard_op):
    rng = np.random.default_rng(int(secret_hex[:16], 16))
    return T.make_problems(rng, HIDDEN_N, op), T.make_problems(rng, HIDDEN_N, guard_op)


def computor_evaluate(base, sp, lineage, hidden, hidden_guard, faulty=False):
    """What ONE computor computes for one candidate lineage."""
    w = E.rebuild(base, lineage)
    if faulty:                                   # e.g. buggy node or bad actor
        w = E.apply_seed(w, 12345)
    practice = sp.practice_score(w)
    answers = T.generate(w, [p for p, _ in hidden])
    acc = float(np.mean([a == t for a, (_, t) in zip(answers, hidden)]))
    guard = T.accuracy(w, hidden_guard)
    return {
        "practice": round(practice, 6),
        "hidden_acc": round(acc, 6),
        "hidden_guard": round(guard, 6),
        "outputs_hash": E.outputs_hash(answers),
    }


def quorum_result(results):
    """Return the result agreed by >= QUORUM computors, or None."""
    keyed = Counter(json.dumps(r, sort_keys=True) for r in results)
    best, votes = keyed.most_common(1)[0]
    return (json.loads(best), votes) if votes >= QUORUM else (None, votes)


def run_epoch(epoch, base, species_list, miners, ledger, log):
    secret = secrets.token_hex(16)
    commit = hashlib.sha256(secret.encode()).hexdigest()
    log(f"\n=== EPOCH {epoch} ===  commit {commit[:16]}...")

    # ---- 2. mining
    submissions = []
    for m in miners:
        sp = species_list[m["species"]]
        if m["honest"]:
            seeds, claim = E.mine(base, sp, m["budget"], m["rng"])
            if not seeds:
                continue
        else:
            seeds = [int(m["rng"].integers(0, 2**63 - 1)) for _ in range(5)]
            claim = 0.99
        submissions.append({"miner": m["name"], "species": sp.name,
                            "seeds": seeds, "claim": round(claim, 6)})
        log(f"  {m['name']:<10} -> {sp.name:<10} submits {len(seeds):2d} seeds, "
            f"claims practice {claim:.3f}")

    # ---- 3. reveal
    assert hashlib.sha256(secret.encode()).hexdigest() == commit
    log(f"  reveal OK (sha256(secret) == commit)")

    # ---- 4. verify + 5. select, per species
    epoch_record = {"epoch": epoch, "commit": commit, "secret": secret, "species": {}}
    for sp in species_list.values():
        hidden, hidden_guard = hidden_tests(secret, sp.op, sp.guard_op)
        champ = computor_evaluate(base, sp, sp.lineage, hidden, hidden_guard)
        best_sub, best_res = None, None
        for sub in [s for s in submissions if s["species"] == sp.name]:
            lineage = sp.lineage + sub["seeds"]
            results = [computor_evaluate(base, sp, lineage, hidden, hidden_guard,
                                         faulty=(c == N_COMPUTORS - 1))
                       for c in range(N_COMPUTORS)]
            res, votes = quorum_result(results)
            if res is None:
                log(f"  [{sp.name}] {sub['miner']}: no quorum ({votes}/{N_COMPUTORS})")
                continue
            if abs(res["practice"] - sub["claim"]) > 1e-6:
                log(f"  [{sp.name}] {sub['miner']}: REJECTED - claimed "
                    f"{sub['claim']:.3f}, quorum measured {res['practice']:.3f}")
                sub["status"] = "rejected_false_claim"
                continue
            sub["status"] = "verified"
            sub["hidden"] = res
            log(f"  [{sp.name}] {sub['miner']}: verified {votes}/{N_COMPUTORS}, "
                f"hidden {sp.op} {res['hidden_acc']:.3f}, guard {res['hidden_guard']:.3f}"
                f"  hash {res['outputs_hash'][:10]}")
            if res["hidden_guard"] < sp.hidden_guard_floor:
                continue
            if best_res is None or res["hidden_acc"] > best_res["hidden_acc"]:
                best_sub, best_res = sub, res

        rec = {"champion_before": champ["hidden_acc"], "winner": None}
        if best_res and best_res["hidden_acc"] > champ["hidden_acc"]:
            sp.lineage = sp.lineage + best_sub["seeds"]
            rec.update(winner=best_sub["miner"], new_hidden=best_res["hidden_acc"],
                       seeds_added=best_sub["seeds"])
            log(f"  [{sp.name}] WINNER {best_sub['miner']}: hidden "
                f"{champ['hidden_acc']:.3f} -> {best_res['hidden_acc']:.3f}  "
                f"(lineage now {len(sp.lineage)} seeds)")
        else:
            log(f"  [{sp.name}] no submission beat the champion on hidden "
                f"({champ['hidden_acc']:.3f}); champion kept")
        rec["lineage_len"] = len(sp.lineage)
        epoch_record["species"][sp.name] = rec

    epoch_record["submissions"] = submissions
    ledger.append(epoch_record)
