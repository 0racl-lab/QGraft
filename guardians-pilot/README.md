# Guardians pilot: inference checks

A try-it-yourself kit for the proposal in [PROPOSAL.md](PROPOSAL.md): an opt-in **inference check** for Qubic Network Guardians. A small ternary AI model runs in a sidecar next to a Lite node, and the monitor checks it by sending a prompt and comparing the answer's hash with the known right one.

Everything here runs on a normal CPU. No GPU, no change to the Lite node, no smart contract.

| Path | What it is |
|---|---|
| [`PROPOSAL.md`](PROPOSAL.md) | The open letter to the Guardians team |
| `Dockerfile`, `docker-compose.yml` | The operator sidecar, ready to run next to `qubiccore/lite` |
| `sidecar/server.py` | The sidecar: answers checks on port 8471 |
| `monitor/monitor.py` | The Guardians side: prepare an epoch, check nodes, reveal and audit |
| `harness.py` | Collects an anonymous sample from your machine (optional to share) |
| `determinism_test.py` | One-line cross-machine determinism check |
| `qgraft_infer.py` | Reference integer-only inference, shared by all of the above |
| `model/model.npz` | The demo model (about 100 KB) |
| `samples/` | Submitted samples, plus a reference sample |

> **Demo model.** This kit uses the QGraft prototype's tiny arithmetic model (it answers prompts like `23+45=`). A real pilot would swap in the ~125M home-grown model behind the same interface: prompt in, output and output hash back.
>
> **Model id:** `f4f053461466ac13f7f05200a7dc8f777db7473fd50f5ee45b0b6e4a0e12e698`
> **Determinism digest** (10,000 fixed prompts): `6a2582f58adb363eb2e8935906851363a288c847602e2ebb71f707ff6d835b42`

---

## For operators: run the sidecar

With Docker, from this folder:

```bash
docker build -t qgraft-sidecar:pilot-v1 .
docker run -d --name qgraft-sidecar --restart unless-stopped \
  --cpus 1 --memory 512m -p 8471:8471 qgraft-sidecar:pilot-v1
```

Or with Compose (sidecar only, if your Lite node already runs via the Guardians script):

```bash
docker compose up -d qgraft-sidecar
```

Or Lite and the sidecar together: `docker compose --profile with-lite up -d`.

Check it:

```bash
curl -s localhost:8471/health
curl -s -X POST localhost:8471/v1/infer -d '{"prompt":"23+45="}'
# {"model_id": "f4f05346...", "prompt": "23+45=", "output": "068", "output_hash": "93949e12..."}
```

Without Docker: `pip install numpy`, then `python3 sidecar/server.py`.

The sidecar refuses to start if its model isn't the published one, needs no outbound network access, and is capped at 1 CPU and 512 MB in the examples so it can't starve the Lite node.

## Optional: share a sample

If you'd like to help prove determinism across real hardware, run the harness and share the result:

```bash
python3 harness.py --alias mynode                     # determinism, speed, memory
python3 harness.py --node http://127.0.0.1:8471       # plus an end-to-end sidecar check
python3 harness.py --lite-running                     # flag that a Lite node was running too
# inside Docker:
docker run --rm qgraft-sidecar:pilot-v1 python harness.py
```

It writes `samples/sample-<digest>-<time>.json`. **Your digest should equal the one above.** If it doesn't, that's exactly what we want to know.

The report contains the CPU model and flags, core count, RAM, OS, Python and numpy versions, the digest, timings and peak memory. It does **not** contain your hostname, IP address, user name or operator seed. Sharing is optional: open a **Pilot sample** issue, or a pull request adding the file to `samples/`.

## For the Guardians team: try the monitor side

```bash
# 1. Start of epoch: make a secret seed, publish only its commitment
python3 monitor/monitor.py prepare --count 1000 --out epoch.json

# 2. During the epoch: check a node (random prompts from the prepared set)
python3 monitor/monitor.py check --node http://NODE_IP:8471 --epoch epoch.json --n 25
#   node http://NODE_IP:8471: 25/25 passed (100%)
#   {"node": "...", "checks": 25, "passed": 25, "inference_score": 100.0}

# 3. End of epoch: reveal the seed so anyone can audit the expected answers
python3 monitor/monitor.py reveal --epoch epoch.json
python3 monitor/monitor.py audit --seed <seed> --commitment <commitment> --epoch epoch.json
```

The monitor never runs the model during checks; it only compares hashes. Preparing 1,000 expected answers takes well under a second.

## What's been tested

On the reference machine (Intel Xeon, AVX2/AVX512, Linux), outside Docker:

- Sidecar health, inference and input validation (malformed prompts are rejected).
- Monitor `prepare` → `check` (25/25 passed, median 1.1 ms) → `reveal` → `audit` (all expected answers reproduce).
- The same determinism digest with numpy 2.5.3 and with numpy 2.1.3 (the version pinned in the image).
- Harness end to end; see [`samples/reference-sample-x86_64.json`](samples/reference-sample-x86_64.json).

Not yet tested: building and running the Docker image, ARM machines, AMD CPUs, and running alongside a live Lite node. That's what samples are for.

## Licence

MIT OR Apache-2.0, like the rest of the repo. Copyright (c) 2026 0racl-lab.
