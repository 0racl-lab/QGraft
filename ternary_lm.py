# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (C) 2026 0racl-lab
"""
ternary_lm.py - a tiny home-grown ternary language model, in pure numpy.

Two halves:
  1. TRAINING (float, off-chain): master weights in float32, quantised to
     {-1, 0, +1} on every forward pass (absmean scaling), with
     the straight-through estimator for gradients. This plays the role of
     "pretraining the base model" with gradients.
  2. INFERENCE (integer, on-chain friendly): only the ternary weights are
     used, activations are re-quantised to int8 with integer arithmetic,
     and the output is an argmax. No floats are involved, so every
     machine produces bit-identical results. That is what lets Qubic
     computors verify each other's work by recomputation.

The model is a window MLP language model (Bengio-style) rather than a
transformer: it reads the whole sequence so far (padded to a fixed
length) and predicts the next character. That keeps the integer inference
path short enough to read in one sitting. Swapping in ternary attention
would not change anything about the evolution / verification protocol.

Task: character-level arithmetic, e.g. "23+45=068" or "71-09=062".
The model sees the prompt "23+45=" and must GENERATE the answer digits.
"""

import numpy as np

# ---------------------------------------------------------------- vocabulary
VOCAB = list("0123456789+-=") + ["_"]          # "_" = padding
STOI = {c: i for i, c in enumerate(VOCAB)}
V = len(VOCAB)
PAD = STOI["_"]
PROMPT_LEN = 6          # "ab+cd="
ANS_LEN = 3             # "068"
WINDOW = PROMPT_LEN + ANS_LEN - 1   # longest prefix the model ever reads


def make_problems(rng, n, op, subtract_share=None):
    """Return a list of (prompt, answer) strings."""
    out = []
    for _ in range(n):
        o = op
        if op == "mix":
            o = "-" if rng.random() < subtract_share else "+"
        a, b = int(rng.integers(0, 100)), int(rng.integers(0, 100))
        if o == "-" and b > a:
            a, b = b, a
        ans = a + b if o == "+" else a - b
        out.append((f"{a:02d}{o}{b:02d}=", f"{ans:03d}"))
    return out


def encode_prefix(prefix):
    """Prefix string -> padded token ids of length WINDOW."""
    ids = [STOI[c] for c in prefix][:WINDOW]
    return ids + [PAD] * (WINDOW - len(ids))


def one_hot_windows(id_rows):
    """(N, WINDOW) token ids -> (N, WINDOW*V) 0/1 matrix."""
    id_rows = np.asarray(id_rows)
    n = id_rows.shape[0]
    x = np.zeros((n, WINDOW * V), dtype=np.float64)
    cols = np.arange(WINDOW) * V + id_rows
    x[np.arange(n)[:, None], cols] = 1.0
    return x


# ------------------------------------------------------------- quantisation
def ternarise(w):
    """Absmean ternary quantisation: scale by mean |w|, round, clip."""
    gamma = np.abs(w).mean() + 1e-8
    return np.clip(np.round(w / gamma), -1, 1).astype(np.int8)


def requant_int(y):
    """Integer-only int8 re-quantisation of a ReLU output.

    y is int64, >= 0. Each row is scaled so its max becomes 127, using
    floor division, so the result is identical on every machine.
    """
    m = y.max(axis=1, keepdims=True)
    m[m == 0] = 1
    return (y * 127) // m


# ---------------------------------------------------------------- the model
LAYER_SHAPES = None  # filled in by init


def init_master(rng, hidden=256):
    global LAYER_SHAPES
    d_in = WINDOW * V
    LAYER_SHAPES = [(d_in, hidden), (hidden, hidden), (hidden, V)]
    return [rng.normal(0, 1, s).astype(np.float32) for s in LAYER_SHAPES]


def forward_int(tern, x01):
    """Deterministic integer forward pass.

    tern: list of int8 ternary weight matrices
    x01:  (N, WINDOW*V) 0/1 inputs
    returns int64 logits (N, V)

    Matmuls run through float64 BLAS for speed, but every operand is a
    small integer and every partial sum stays far below 2**53, so the
    result is exact - the same integers on any machine, in any order.
    """
    h = x01
    for i, w in enumerate(tern):
        z = (h @ w.astype(np.float64))
        z = np.rint(z).astype(np.int64)          # exact already; makes dtype explicit
        if i < len(tern) - 1:
            z = np.maximum(z, 0)                 # ReLU
            h = requant_int(z).astype(np.float64)
        else:
            return z


def generate(tern, prompts):
    """Greedy autoregressive generation of ANS_LEN characters per prompt."""
    seqs = list(prompts)
    for _ in range(ANS_LEN):
        ids = [encode_prefix(s) for s in seqs]
        logits = forward_int(tern, one_hot_windows(ids))
        # tie-break deterministically: lowest token id wins (np.argmax does this)
        nxt = logits.argmax(axis=1)
        seqs = [s + VOCAB[t] for s, t in zip(seqs, nxt)]
    return [s[PROMPT_LEN:] for s in seqs]


def token_accuracy(tern, ids, targets):
    """Teacher-forced next-character accuracy: a smoother fitness signal
    than exact-match, still pure integer maths."""
    logits = forward_int(tern, one_hot_windows(ids))
    return float((logits.argmax(axis=1) == targets).mean())


def accuracy(tern, problems):
    preds = generate(tern, [p for p, _ in problems])
    return float(np.mean([p == a for p, (_, a) in zip(preds, problems)]))


# ------------------------------------------------------------- training (STE)
def training_examples(problems):
    """Teacher forcing: one (prefix -> next char) example per answer digit."""
    ids, targets = [], []
    for p, a in problems:
        full = p + a
        for k in range(ANS_LEN):
            ids.append(encode_prefix(full[:PROMPT_LEN + k]))
            targets.append(STOI[full[PROMPT_LEN + k]])
    return np.array(ids), np.array(targets)


def train_base(rng, problems, hidden=256, steps=4000, batch=256, lr=3e-3, log_every=500):
    """Pretrain with gradients: float master weights, ternary forward, STE backward."""
    master = init_master(rng, hidden)
    log_scale = np.float32(-4.0)          # learnable logit temperature (training only)
    ids, tg = training_examples(problems)
    m = [np.zeros_like(w) for w in master] + [0.0]
    v = [np.zeros_like(w) for w in master] + [0.0]
    b1, b2 = 0.9, 0.999

    for step in range(1, steps + 1):
        idx = rng.integers(0, len(tg), batch)
        x = one_hot_windows(ids[idx]).astype(np.float32)
        y = tg[idx]

        # forward - mirrors forward_int but in float, keeping caches
        tq = [ternarise(w).astype(np.float32) for w in master]
        acts, pre, norms = [x], [], []
        h = x
        for i, w in enumerate(tq):
            z = h @ w
            pre.append(z)
            if i < len(tq) - 1:
                r = np.maximum(z, 0)
                mx = r.max(axis=1, keepdims=True) + 1e-6
                norms.append(mx)
                h = np.round(r * 127 / mx)        # int8 activation (STE in backward)
                acts.append(h)
        logits = pre[-1] * np.exp(log_scale)
        logits -= logits.max(axis=1, keepdims=True)
        p = np.exp(logits)
        p /= p.sum(axis=1, keepdims=True)
        loss = -np.log(p[np.arange(batch), y] + 1e-9).mean()

        # backward
        d = p.copy()
        d[np.arange(batch), y] -= 1
        d /= batch
        g_scale = float((d * pre[-1]).sum() * np.exp(log_scale))
        dz = d * np.exp(log_scale)
        grads = [None] * len(tq)
        for i in reversed(range(len(tq))):
            grads[i] = acts[i].T @ dz             # STE: grad to ternary == grad to master
            if i > 0:
                dh = dz @ tq[i].T
                dh = dh * 127 / norms[i - 1]      # through requant (max treated as const)
                dz = dh * (pre[i - 1] > 0)        # ReLU

        # Adam
        params = master + [log_scale]
        gs = grads + [g_scale]
        for j in range(len(params)):
            m[j] = b1 * m[j] + (1 - b1) * gs[j]
            v[j] = b2 * v[j] + (1 - b2) * gs[j] ** 2
            mh = m[j] / (1 - b1 ** step)
            vh = v[j] / (1 - b2 ** step)
            upd = lr * mh / (np.sqrt(vh) + 1e-8)
            if j < len(master):
                master[j] -= upd.astype(np.float32)
            else:
                log_scale = np.float32(log_scale - upd)

        if log_every and step % log_every == 0:
            print(f"    step {step:5d}  loss {loss:.3f}")

    return [ternarise(w) for w in master]
