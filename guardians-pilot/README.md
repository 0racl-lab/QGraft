# Guardians pilot: Host and Prep modes

A try-it-yourself kit for the proposal in [PROPOSAL.md](PROPOSAL.md). One sidecar runs next to a Bob or Lite node and offers two opt-in modes:

- **Host:** a small ternary AI model answers inference checks. The monitor sends a prompt and compares the answer's hash with the known right one.
- **Prep:** the node runs deterministic data-prep jobs (normalise, filter, deduplicate, tokenize) that turn raw text into training shards for the home-grown model. The monitor re-runs a job and compares the shard hash.

Both are verified the same way: the same input gives the same hash on every honest machine.

Everything here runs on a normal CPU. No GPU, no change to the Lite node, no smart contract.

| Path | What it is |
|---|---|
| [`PROPOSAL.md`](PROPOSAL.md) | The open letter to the Guardians team |
| `Dockerfile`, `docker-compose.yml` | The operator sidecar, ready to run next to a Bob or Lite node |
| `sidecar/server.py` | The sidecar: answers checks on port 8471 |
| `monitor/monitor.py` | The Guardians side: prepare an epoch, check nodes, reveal and audit |
| `harness.py` | Collects an anonymous sample from your machine (optional to share) |
| `determinism_test.py` | One-line cross-machine determinism check |
| `qgraft_infer.py` | Reference integer-only inference (Host mode) |
| `qgraft_prep.py` | Reference data-prep pipeline (Prep mode) |
| `model/model.npz` | The demo model (about 100 KB) |
| `samples/` | Submitted samples, plus a reference sample |

> **Demo model.** This kit uses the QGraft prototype's tiny arithmetic model (it answers prompts like `23+45=`). A real pilot would swap in the ~125M home-grown model behind the same interface: prompt in, output and output hash back.
>
> **Model id:** `f4f053461466ac13f7f05200a7dc8f777db7473fd50f5ee45b0b6e4a0e12e698`
> **Determinism digest** (10,000 fixed prompts): `6a2582f58adb363eb2e8935906851363a288c847602e2ebb71f707ff6d835b42`
> **Prep digest** (one fixed 2,000-document job): `b8971b8785a9f7053f3483ef00f172d4b5809c4be46cbf6249a03c8fd53c4a14`

---

## Who should try it first

**Bob node operators**, then Lite operators who want to. At epoch 243 the Guardians network had about 61 healthy Bob nodes but only about 5 fully healthy Lite nodes, so Bob is where the spare capacity is. The pilot aims for **5–10 volunteer operators**: what matters is how many different operators and machines take part, not the number of nodes one operator runs. If you run several nodes, one sample per distinct machine type is most useful.

## For operators: run the sidecar

With Docker, from this folder:

```bash
docker build -t qgraft-sidecar:pilot-v1 .
docker run -d --name qgraft-sidecar --restart unless-stopped \
  --cpus 1 --memory 512m -p 8471:8471 qgraft-sidecar:pilot-v1
```

Or with Compose (sidecar only, next to a Bob or Lite node you already run):

```bash
docker compose up -d qgraft-sidecar
```

Or Lite and the sidecar together: `docker compose --profile with-lite up -d`.

Both modes are on by default. Choose with `QGRAFT_MODES`, e.g. `-e QGRAFT_MODES=host` or `-e QGRAFT_MODES=prep`.

Check it:

```bash
curl -s localhost:8471/health
curl -s -X POST localhost:8471/v1/infer -d '{"prompt":"23+45="}'
# {"model_id": "f4f05346...", "prompt": "23+45=", "output": "068", "output_hash": "93949e12..."}
```

Without Docker: `pip install numpy`, then `python3 sidecar/server.py`.

The sidecar refuses to start if its model isn't the published one, needs no outbound network access, and is capped at 1 CPU and 512 MB in the examples so it can't starve the Bob or Lite node beside it.

## Optional: share a sample

If you'd like to help prove determinism across real hardware, run the harness and share the result:

```bash
python3 harness.py --alias mynode                     # determinism, speed, memory
python3 harness.py --node http://127.0.0.1:8471       # plus an end-to-end sidecar check
python3 harness.py --lite-running                     # flag that a Bob or Lite node was running too
# inside Docker:
docker run --rm qgraft-sidecar:pilot-v1 python harness.py
```

It writes `samples/sample-<digest>-<time>.json`. **Both your digests should equal the ones above.** If it doesn't, that's exactly what we want to know.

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

Prep mode:

```bash
python3 monitor/monitor.py prep --node http://NODE_IP:8471 --jobs 3 --docs 400
#   job-0: pass in 22 ms (kept 244/400, 39 dupes, 117 filtered, 55829 tokens)
#   {"node": "...", "prep_jobs": 3, "passed": 3}
```

Pilot Prep jobs carry their documents inside the request (synthetic, licence-free text with planted duplicates and junk). Real jobs would point at a chunk of an open Hugging Face dataset, pinned by revision and file hash, and use the project's trained tokenizer; see "Training with Hugging Face data" in the main README.

## What's been tested

On the reference machine (Intel Xeon, AVX2/AVX512, Linux), outside Docker:

- Sidecar health, inference and input validation (malformed prompts and jobs are rejected).
- Prep mode: 3/3 jobs verified; switching a mode off disables its endpoint.
- Monitor `prepare` → `check` (25/25 passed, median 1.1 ms) → `reveal` → `audit` (all expected answers reproduce).
- The same determinism and Prep digests with numpy 2.5.3 and with numpy 2.1.3 (the version pinned in the image).
- Harness end to end; see [`samples/reference-sample-x86_64.json`](samples/reference-sample-x86_64.json).

Not yet tested: building and running the Docker image, ARM machines, AMD CPUs, and running alongside a live Bob or Lite node. That's what samples are for.

## Licence

MIT OR Apache-2.0, like the rest of the repo. Copyright (c) 2026 0racl-lab.
