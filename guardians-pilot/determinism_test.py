# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
determinism_test.py - run on any machine, compare the digest with others.

  python3 determinism_test.py            # or: docker run --rm qgraft-sidecar python determinism_test.py

Runs the reference model on 10,000 fixed prompts and one fixed Prep job,
and prints a digest for each.
Every machine that prints the same digest produced bit-identical output.
Post your digest with your CPU model (lscpu | grep 'Model name').
"""

import hashlib
import platform

import numpy as np

import qgraft_infer as Q
import qgraft_prep as P

FIXED_SEED = "qgraft-pilot-determinism-v1"

weights = Q.load_model()
mid = Q.model_id(weights)
prompts = Q.prompts_from_seed(FIXED_SEED, 10000)
outputs = Q.generate(weights, prompts)
digest = hashlib.sha256("|".join(Q.output_hash(mid, p, o) for p, o in zip(prompts, outputs)).encode()).hexdigest()

prep_digest, _ = P.run_job(P.documents_from_seed(FIXED_SEED, 2000))

print(f"model_id  {mid}")
print(f"digest    {digest}")
print(f"prep      {prep_digest}")
print(f"machine   {platform.machine()} / {platform.processor() or 'unknown cpu'} / numpy {np.__version__}")
