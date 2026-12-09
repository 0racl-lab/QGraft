# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (C) 2026 0racl-lab
"""
evolve.py - Aigarth-style evolution on top of a frozen ternary base model.

GENOME
    An organism is the frozen base model plus a LINEAGE: an ordered list of
    64-bit seeds. Each seed deterministically expands into a small mutation
    (a handful of trit flips). Replaying the lineage from the base rebuilds
    the organism exactly. So an organism that differs from the base in
    hundreds of weights is stored and transmitted as a few dozen integers -
    tiny enough to put on-chain.

MUTATION
    seed -> PRNG -> pick k random weights across the layers (weighted by
    layer size) -> set each to a random trit in {-1, 0, +1}. Pure ternary,
    no floats, no gradients.

SEARCH
    A miner does (1+1) hill climbing from the current champion: try a fresh
    seed, keep it if the practice score goes up. Accepted seeds extend the
    lineage. Many miners doing this in parallel is the "garden".
"""

import hashlib
import numpy as np

import ternary_lm as T

MAX_FLIPS = 4   # small steps generalise better than big jumps


def mutation_from_seed(base_shapes, seed):
    """Expand one seed into a list of (layer, flat_index, new_trit) edits."""
    r = np.random.default_rng(seed)
    sizes = np.array([a * b for a, b in base_shapes], dtype=np.float64)
    k = int(r.integers(1, MAX_FLIPS + 1))
    edits = []
    for _ in range(k):
        layer = int(r.choice(len(sizes), p=sizes / sizes.sum()))
        pos = int(r.integers(0, int(sizes[layer])))
        trit = int(r.integers(-1, 2))
        edits.append((layer, pos, trit))
    return edits


def apply_seed(weights, seed):
    """Return a NEW weight list with one seed's mutation applied."""
    out = [w.copy() for w in weights]
    for layer, pos, trit in mutation_from_seed([w.shape for w in weights], seed):
        out[layer].flat[pos] = trit
    return out


def rebuild(base, lineage):
    """Base model + lineage of seeds -> organism weights (deterministic)."""
    w = base
    for s in lineage:
        w = apply_seed(w, s)
    return w


def weights_hash(weights):
    h = hashlib.sha256()
    for w in weights:
        h.update(w.astype(np.int8).tobytes())
    return h.hexdigest()


def outputs_hash(answers):
    return hashlib.sha256("|".join(answers).encode()).hexdigest()


def diff_count(a, b):
    return int(sum((x != y).sum() for x, y in zip(a, b)))


# ------------------------------------------------------------------ species
class Species:
    """A lineage that specialises in one skill, guarded against forgetting another."""

    def __init__(self, name, op, guard_op, practice, guard_practice, guard_floor,
                 hidden_guard_floor):
        self.name = name
        self.op = op                    # skill this species is selected on
        self.guard_op = guard_op        # skill it must not forget
        self.practice = practice        # public practice set (miners see it)
        self.guard_practice = guard_practice
        self.guard_floor = guard_floor  # min teacher-forced accuracy on guard skill
        self.hidden_guard_floor = hidden_guard_floor  # min exact-match on hidden guard
        self._p = T.training_examples(practice)
        self._g = T.training_examples(guard_practice)
        self.lineage = []               # champion lineage (list of seeds)

    def practice_score(self, weights):
        """Fitness on PUBLIC data (teacher-forced token accuracy).
        0 if the organism forgot the guard skill."""
        if T.token_accuracy(weights, *self._g) < self.guard_floor:
            return 0.0
        return T.token_accuracy(weights, *self._p)


def mine(base, species, budget, seed_source):
    """One miner's honest work for one epoch: hill-climb from the champion.

    Returns (new_seeds, claimed_practice_score). new_seeds extends the
    champion lineage; an empty list means nothing better was found.
    """
    current = rebuild(base, species.lineage)
    best = species.practice_score(current)
    found = []
    for _ in range(budget):
        seed = int(seed_source.integers(0, 2**63 - 1))
        cand = apply_seed(current, seed)
        s = species.practice_score(cand)
        if s > best:
            best, current = s, cand
            found.append(seed)
    return found, best
