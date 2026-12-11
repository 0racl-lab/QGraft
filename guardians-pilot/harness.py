# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
harness.py - collect a pilot sample from your machine.

  python3 harness.py                                  # determinism + speed + memory
  python3 harness.py --node http://127.0.0.1:8471     # also check a running sidecar end to end
  python3 harness.py --alias mynode                   # optional display name in the report
  docker run --rm qgraft-sidecar python harness.py    # same, inside the container

It writes samples/sample-<digest8>-<timestamp>.json. Submitting it is optional:
open a "Pilot sample" issue on the repo, or a pull request adding the file to
guardians-pilot/samples/.

What the report contains: CPU model, core count, total RAM, OS, Python and
numpy versions, the determinism digest, timings and peak memory. It does NOT
contain your hostname, IP address, user name or operator seed.
"""

import argparse
import hashlib
import json
import os
import platform
import resource
import secrets
import sys
import time
import urllib.error
import urllib.request

import numpy as np

import qgraft_infer as Q
import qgraft_prep as P

FIXED_SEED = "qgraft-pilot-determinism-v1"
HARNESS_VERSION = "pilot-v1"


def cpu_model():
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.lower().startswith("model name"):
                    return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or platform.machine()


def cpu_flags():
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.startswith("flags"):
                    flags = set(line.split(":", 1)[1].split())
                    return sorted(x for x in ("avx2", "avx512f", "avx512bw", "avx512vl") if x in flags)
    except OSError:
        pass
    return []


def total_ram_gb():
    try:
        with open("/proc/meminfo") as f:
            for line in f:
                if line.startswith("MemTotal"):
                    return round(int(line.split()[1]) / 1024 / 1024, 1)
    except OSError:
        pass
    return None


def determinism(weights, mid):
    prompts = Q.prompts_from_seed(FIXED_SEED, 10000)
    t0 = time.perf_counter()
    outputs = Q.generate(weights, prompts)
    batch_s = time.perf_counter() - t0
    digest = hashlib.sha256("|".join(Q.output_hash(mid, p, o) for p, o in zip(prompts, outputs)).encode()).hexdigest()
    return digest, batch_s


def prep_fixed():
    docs = P.documents_from_seed(FIXED_SEED, 2000)
    t0 = time.perf_counter()
    out, stats = P.run_job(docs)
    return out, round(time.perf_counter() - t0, 3), stats


def single_latency(weights, n=200):
    """One prompt at a time, the way a check arrives."""
    prompts = Q.prompts_from_seed("qgraft-pilot-latency-v1", n)
    times = []
    for p in prompts:
        t0 = time.perf_counter()
        Q.generate(weights, [p])
        times.append(time.perf_counter() - t0)
    times.sort()
    return {"median_ms": round(times[n // 2] * 1000, 3),
            "p95_ms": round(times[int(n * 0.95)] * 1000, 3),
            "max_ms": round(times[-1] * 1000, 3)}


def node_check(node, weights, mid, n=25, timeout=3.0):
    """End to end: send fresh random prompts to a sidecar and compare with local reference answers."""
    prompts = Q.prompts_from_seed(secrets.token_hex(16), n)
    expected = Q.generate(weights, prompts)
    passed, times, errors = 0, [], 0
    for p, o in zip(prompts, expected):
        req = urllib.request.Request(node.rstrip("/") + "/v1/infer", data=json.dumps({"prompt": p}).encode(),
                                     headers={"Content-Type": "application/json"})
        try:
            t0 = time.monotonic()
            with urllib.request.urlopen(req, timeout=timeout) as r:
                body = json.loads(r.read())
            times.append(time.monotonic() - t0)
            if body.get("model_id") == mid and body.get("output_hash") == Q.output_hash(mid, p, o):
                passed += 1
        except (urllib.error.URLError, TimeoutError, ValueError, OSError):
            errors += 1
    times.sort()
    return {"checks": n, "passed": passed, "errors": errors,
            "median_ms": round(times[len(times) // 2] * 1000, 2) if times else None}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--node", help="URL of a running sidecar to check end to end")
    ap.add_argument("--alias", default="", help="optional display name for the report")
    ap.add_argument("--lite-running", action="store_true", help="tick if a Bob or Lite node was running on this machine")
    ap.add_argument("--out-dir", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "samples"))
    args = ap.parse_args()

    weights = Q.load_model()
    mid = Q.model_id(weights)
    print(f"model_id    {mid}")

    digest, batch_s = determinism(weights, mid)
    print(f"digest      {digest}")
    print(f"batch       10,000 prompts in {batch_s:.2f} s")

    prep_digest, prep_s, prep_stats = prep_fixed()
    print(f"prep        {prep_digest}")
    print(f"prep job    2,000 documents in {prep_s:.2f} s ({prep_stats['docs_kept']} kept, {prep_stats['tokens']} tokens)")

    lat = single_latency(weights)
    print(f"single      median {lat['median_ms']} ms, p95 {lat['p95_ms']} ms")

    node = None
    if args.node:
        node = node_check(args.node, weights, mid)
        print(f"sidecar     {node['passed']}/{node['checks']} passed, {node['errors']} errors, median {node['median_ms']} ms")

    peak_mb = round(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024, 1)
    print(f"peak memory {peak_mb} MB (this process)")

    report = {
        "harness": HARNESS_VERSION,
        "alias": args.alias[:32],
        "utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "model_id": mid,
        "determinism_digest": digest,
        "prep_digest": prep_digest,
        "machine": {
            "cpu_model": cpu_model(),
            "cpu_flags": cpu_flags(),
            "logical_cpus": os.cpu_count(),
            "ram_gb": total_ram_gb(),
            "os": f"{platform.system()} {platform.release()}",
            "arch": platform.machine(),
            "in_container": os.path.exists("/.dockerenv"),
            "lite_node_running": bool(args.lite_running),
        },
        "software": {"python": platform.python_version(), "numpy": np.__version__},
        "timing": {"batch_10000_s": round(batch_s, 3), "single_prompt": lat, "prep_2000_docs_s": prep_s},
        "peak_memory_mb": peak_mb,
        "sidecar_check": node,
    }
    os.makedirs(args.out_dir, exist_ok=True)
    path = os.path.join(args.out_dir, f"sample-{digest[:8]}-{time.strftime('%Y%m%dT%H%M%SZ', time.gmtime())}.json")
    with open(path, "w") as f:
        json.dump(report, f, indent=1)
    print(f"\nsample written to {path}")
    print("Submitting it is optional: open a 'Pilot sample' issue or a pull request adding it to guardians-pilot/samples/.")


if __name__ == "__main__":
    main()
