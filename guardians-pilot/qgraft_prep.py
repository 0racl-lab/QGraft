# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
qgraft_prep.py - deterministic data-prep jobs for Prep mode.

A Prep job turns raw documents into a training shard:

  1. normalise   Unicode NFC, collapse whitespace, trim
  2. filter      keep documents of 32-20,000 characters that are at least 60% letters/spaces
  3. dedupe      drop exact duplicates (SHA-256 of the normalised text), keep the first
  4. tokenize    UTF-8 bytes, end-of-document token 256, packed as little-endian uint16
  5. hash        SHA-256 of the shard bytes = the job's output hash

Same input, same output hash, on every machine, so a checker verifies a job by
re-running it (or a sample of jobs) and comparing hashes, exactly like inference.

Pilot scope: documents arrive inside the request and tokenization is byte-level.
Real jobs would fetch a dataset chunk by its hash (ContentRead-style) and use the
project's trained tokenizer, with the same verify-by-recomputation rule.
"""

import hashlib
import unicodedata

import numpy as np

PREP_VERSION = "prep-v1"
MIN_CHARS = 32
MAX_CHARS = 20000
MIN_LETTER_RATIO = 0.6
EOD = 256
MAX_DOCS = 2000


def normalise(text):
    text = unicodedata.normalize("NFC", text)
    return " ".join(text.split())


def keep(text):
    if not (MIN_CHARS <= len(text) <= MAX_CHARS):
        return False
    letters = sum(1 for c in text if c.isalpha() or c == " ")
    return letters >= MIN_LETTER_RATIO * len(text)


def run_job(documents):
    """Run one Prep job. Returns (output_hash, stats)."""
    if not isinstance(documents, list) or len(documents) > MAX_DOCS or not all(isinstance(d, str) for d in documents):
        raise ValueError(f"documents must be a list of at most {MAX_DOCS} strings")
    seen = set()
    tokens = []
    stats = {"docs_in": len(documents), "filtered": 0, "duplicates": 0, "docs_kept": 0, "tokens": 0}
    for raw in documents:
        text = normalise(raw)
        if not keep(text):
            stats["filtered"] += 1
            continue
        h = hashlib.sha256(text.encode("utf-8")).digest()
        if h in seen:
            stats["duplicates"] += 1
            continue
        seen.add(h)
        tokens.extend(text.encode("utf-8"))
        tokens.append(EOD)
        stats["docs_kept"] += 1
    shard = np.array(tokens, dtype="<u2").tobytes()
    stats["tokens"] = len(tokens)
    out = hashlib.sha256(f"qgraft-{PREP_VERSION}|".encode() + shard).hexdigest()
    return out, stats


# ------------------------------------------------------------------ test corpora

_WORDS = ("qubic ternary node oracle contract model seed lineage quorum tick epoch "
          "verify answer data shard token train host evolve network guardian lite "
          "weight hash proof useful work open source community compute energy").split()


def documents_from_seed(seed, count):
    """Deterministic synthetic documents for checks: a mix of keepers, near-misses and duplicates.

    Licence-free by construction. Real jobs use chunks of open datasets instead.
    """
    docs = []
    i = 0
    while len(docs) < count:
        d = hashlib.sha256(f"{seed}|doc|{i}".encode()).digest()
        kind = d[0] % 10
        n_words = 6 + d[1] % 60
        words = [_WORDS[d[(2 + k) % 32] % len(_WORDS)] for k in range(n_words)]
        text = " ".join(words).capitalize() + "."
        if kind == 0 and docs:
            text = docs[d[2] % len(docs)]                      # exact duplicate
        elif kind == 1 and docs:
            text = "  " + docs[d[3] % len(docs)].replace(" ", "\n ") + "  "  # duplicate after normalising
        elif kind == 2:
            text = "1234 5678 90 " * (1 + d[4] % 6)             # mostly digits: filtered
        elif kind == 3:
            text = "Too short."                                 # filtered
        elif kind == 4:
            text = text + " Café naïve résumé"                  # accents, NFC
        docs.append(text)
        i += 1
    return docs
