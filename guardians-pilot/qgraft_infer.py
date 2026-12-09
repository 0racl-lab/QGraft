# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
qgraft_infer.py - reference inference for the Guardians pilot.

Integer-only inference for a tiny ternary language model (weights are
-1, 0 or +1). Every honest machine returns bit-identical output for the
same prompt, so a checker can verify an answer by comparing hashes.

Shared by the operator sidecar (answers checks) and the monitor tools
(prepares expected answers and checks nodes).

The pilot demo model is the QGraft prototype's arithmetic model: it reads
a prompt like "23+45=" and generates three answer characters ("068").
A real pilot would swap in the ~125M home-grown model behind the same
interface: prompt in, output and output hash back.
"""

import hashlib
import os

import numpy as np

VOCAB = list("0123456789+-=") + ["_"]          # "_" = padding
STOI = {c: i for i, c in enumerate(VOCAB)}
V = len(VOCAB)
PAD = STOI["_"]
PROMPT_LEN = 6                                   # "ab+cd="
ANS_LEN = 3
WINDOW = PROMPT_LEN + ANS_LEN - 1

DEFAULT_MODEL_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "model", "model.npz")


def load_model(path=DEFAULT_MODEL_PATH):
    """Load ternary weights and refuse anything that isn't exactly -1/0/+1 int8."""
    with np.load(path) as f:
        weights = [f["w0"], f["w1"], f["w2"]]
    for w in weights:
        if w.dtype != np.int8 or not np.isin(w, (-1, 0, 1)).all():
            raise ValueError("model weights must be int8 ternary")
    return weights


def model_id(weights):
    """SHA-256 of the weight bytes and shapes: the model's identity, independent of file packing."""
    h = hashlib.sha256()
    for w in weights:
        h.update(np.array(w.shape, dtype=np.int64).tobytes())
        h.update(np.ascontiguousarray(w, dtype=np.int8).tobytes())
    return h.hexdigest()


def valid_prompt(prompt):
    """Pilot prompts are exactly 'ab+cd=' or 'ab-cd=' with digits."""
    return (isinstance(prompt, str) and len(prompt) == PROMPT_LEN
            and prompt[0:2].isdigit() and prompt[3:5].isdigit()
            and prompt[2] in "+-" and prompt[5] == "="
            and prompt.isascii())


def _requant(y):
    m = y.max(axis=1, keepdims=True)
    m[m == 0] = 1
    return (y * 127) // m


def _forward(weights, ids):
    """Integer forward pass. Operands are small integers, so float64 BLAS sums are exact."""
    n = len(ids)
    x = np.zeros((n, WINDOW * V), dtype=np.float64)
    cols = np.arange(WINDOW) * V + np.asarray(ids)
    x[np.arange(n)[:, None], cols] = 1.0
    h = x
    for i, w in enumerate(weights):
        z = np.rint(h @ w.astype(np.float64)).astype(np.int64)
        if i < len(weights) - 1:
            h = _requant(np.maximum(z, 0)).astype(np.float64)
        else:
            return z


def _encode(prefix):
    ids = [STOI[c] for c in prefix][:WINDOW]
    return ids + [PAD] * (WINDOW - len(ids))


def generate(weights, prompts):
    """Greedy decoding; ties go to the lowest token id. Returns the answer strings."""
    seqs = list(prompts)
    for _ in range(ANS_LEN):
        logits = _forward(weights, [_encode(s) for s in seqs])
        nxt = logits.argmax(axis=1)
        seqs = [s + VOCAB[t] for s, t in zip(seqs, nxt)]
    return [s[PROMPT_LEN:] for s in seqs]


def output_hash(mid, prompt, output):
    """What a check compares: binds the answer to the model and the prompt."""
    return hashlib.sha256(f"qgraft-pilot-v1|{mid}|{prompt}|{output}".encode()).hexdigest()


def prompts_from_seed(seed_hex, count):
    """Deterministic prompt list from a secret seed (hex). Same seed, same prompts, everywhere."""
    out = []
    i = 0
    while len(out) < count:
        d = hashlib.sha256(f"{seed_hex}|{i}".encode()).digest()
        a, b = d[0] % 100, d[1] % 100
        op = "+" if d[2] % 2 == 0 else "-"
        if op == "-" and b > a:
            a, b = b, a
        out.append(f"{a:02d}{op}{b:02d}=")
        i += 1
    return out
