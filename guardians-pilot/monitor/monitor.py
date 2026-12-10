# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
monitor.py - the Guardians side of the inference-check pilot.

  prepare   new secret seed -> commitment + expected answers for the epoch
  check     send random prompts to a node's sidecar and score the answers
  reveal    print the seed after the epoch so anyone can audit
  audit     recompute expected answers from a revealed seed and compare
  prep      send a Prep-mode job (fresh random documents) and check its output hash

Examples
  python3 monitor/monitor.py prepare --count 1000 --out epoch.json
  python3 monitor/monitor.py check --node http://127.0.0.1:8471 --epoch epoch.json --n 25
  python3 monitor/monitor.py reveal --epoch epoch.json
  python3 monitor/monitor.py audit --seed <hex> --commitment <hex> --epoch epoch.json
  python3 monitor/monitor.py prep --node http://127.0.0.1:8471 --jobs 3 --docs 400

The epoch file holds the secret seed: keep it on the monitor, publish only
the commitment until the epoch is over.
"""

import argparse
import hashlib
import json
import os
import secrets
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import qgraft_infer as Q  # noqa: E402
import qgraft_prep as P  # noqa: E402


def commitment(seed_hex):
    return hashlib.sha256(f"qgraft-pilot-seed|{seed_hex}".encode()).hexdigest()


def cmd_prepare(args):
    weights = Q.load_model(args.model)
    mid = Q.model_id(weights)
    seed = args.seed or secrets.token_hex(32)
    prompts = Q.prompts_from_seed(seed, args.count)
    outputs = Q.generate(weights, prompts)
    epoch = {
        "model_id": mid,
        "seed": seed,
        "commitment": commitment(seed),
        "checks": [{"prompt": p, "expected_hash": Q.output_hash(mid, p, o)} for p, o in zip(prompts, outputs)],
    }
    with open(args.out, "w") as f:
        json.dump(epoch, f, indent=1)
    print(f"model_id   {mid}")
    print(f"commitment {epoch['commitment']}   <- publish this now")
    print(f"{len(prompts)} checks written to {args.out} (keep it private: it contains the seed)")


def ask(node, prompt, timeout):
    req = urllib.request.Request(node.rstrip("/") + "/v1/infer",
                                 data=json.dumps({"prompt": prompt}).encode(),
                                 headers={"Content-Type": "application/json"})
    t0 = time.monotonic()
    with urllib.request.urlopen(req, timeout=timeout) as r:
        body = json.loads(r.read())
    return body, time.monotonic() - t0


def cmd_check(args):
    with open(args.epoch) as f:
        epoch = json.load(f)
    rng = secrets.SystemRandom()
    passed, times, reasons = 0, [], {}
    for _ in range(args.n):
        c = rng.choice(epoch["checks"])
        try:
            body, dt = ask(args.node, c["prompt"], args.timeout)
            times.append(dt)
            if body.get("model_id") != epoch["model_id"]:
                reasons["wrong model"] = reasons.get("wrong model", 0) + 1
            elif body.get("output_hash") != c["expected_hash"]:
                reasons["wrong answer"] = reasons.get("wrong answer", 0) + 1
            else:
                passed += 1
        except (urllib.error.URLError, TimeoutError, ValueError, OSError) as e:
            key = "timeout/unreachable" if not isinstance(e, ValueError) else "bad response"
            reasons[key] = reasons.get(key, 0) + 1
    rate = passed / args.n
    print(f"node {args.node}: {passed}/{args.n} passed ({rate:.0%})")
    if times:
        times.sort()
        print(f"response time: median {times[len(times)//2]*1000:.1f} ms, worst {times[-1]*1000:.1f} ms")
    for k, v in reasons.items():
        print(f"  failed: {k} x{v}")
    print(json.dumps({"node": args.node, "checks": args.n, "passed": passed, "inference_score": round(rate * 100, 2)}))


def cmd_reveal(args):
    with open(args.epoch) as f:
        epoch = json.load(f)
    print(f"seed       {epoch['seed']}")
    print(f"commitment {epoch['commitment']}")
    print(f"model_id   {epoch['model_id']}")


def cmd_audit(args):
    if commitment(args.seed) != args.commitment:
        sys.exit("FAIL: seed does not match the published commitment")
    weights = Q.load_model(args.model)
    mid = Q.model_id(weights)
    with open(args.epoch) as f:
        epoch = json.load(f)
    prompts = Q.prompts_from_seed(args.seed, len(epoch["checks"]))
    outputs = Q.generate(weights, prompts)
    bad = sum(1 for c, p, o in zip(epoch["checks"], prompts, outputs)
              if c["prompt"] != p or c["expected_hash"] != Q.output_hash(mid, p, o))
    print("OK: every expected answer reproduces" if bad == 0 else f"FAIL: {bad} expected answers do not reproduce")


def cmd_prep(args):
    passed = 0
    for j in range(args.jobs):
        seed = secrets.token_hex(16)
        docs = P.documents_from_seed(seed, args.docs)
        expected, stats = P.run_job(docs)
        req = urllib.request.Request(args.node.rstrip("/") + "/v1/prep",
                                     data=json.dumps({"job_id": f"job-{j}", "documents": docs}).encode(),
                                     headers={"Content-Type": "application/json"})
        try:
            t0 = time.monotonic()
            with urllib.request.urlopen(req, timeout=args.timeout) as r:
                body = json.loads(r.read())
            dt = time.monotonic() - t0
            ok = body.get("output_hash") == expected
            passed += ok
            print(f"job-{j}: {'pass' if ok else 'FAIL'} in {dt*1000:.0f} ms "
                  f"(kept {stats['docs_kept']}/{stats['docs_in']}, {stats['duplicates']} dupes, "
                  f"{stats['filtered']} filtered, {stats['tokens']} tokens)")
        except (urllib.error.URLError, TimeoutError, ValueError, OSError) as e:
            print(f"job-{j}: FAIL ({e})")
    print(json.dumps({"node": args.node, "prep_jobs": args.jobs, "passed": passed}))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model", default=Q.DEFAULT_MODEL_PATH)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("prepare"); p.add_argument("--count", type=int, default=1000)
    p.add_argument("--seed", help="hex seed (default: random)"); p.add_argument("--out", default="epoch.json")
    p = sub.add_parser("check"); p.add_argument("--node", required=True); p.add_argument("--epoch", default="epoch.json")
    p.add_argument("--n", type=int, default=25); p.add_argument("--timeout", type=float, default=3.0)
    p = sub.add_parser("reveal"); p.add_argument("--epoch", default="epoch.json")
    p = sub.add_parser("audit"); p.add_argument("--seed", required=True); p.add_argument("--commitment", required=True)
    p.add_argument("--epoch", default="epoch.json")
    p = sub.add_parser("prep"); p.add_argument("--node", required=True); p.add_argument("--jobs", type=int, default=3)
    p.add_argument("--docs", type=int, default=400); p.add_argument("--timeout", type=float, default=10.0)
    args = ap.parse_args()
    {"prepare": cmd_prepare, "check": cmd_check, "reveal": cmd_reveal, "audit": cmd_audit, "prep": cmd_prep}[args.cmd](args)


if __name__ == "__main__":
    main()
