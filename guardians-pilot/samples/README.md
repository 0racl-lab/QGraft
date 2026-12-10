# Pilot samples

One JSON file per machine, written by `harness.py`. Every honest machine should report the same two digests:

- `determinism_digest`: `6a2582f58adb363eb2e8935906851363a288c847602e2ebb71f707ff6d835b42`
- `prep_digest`: `b8971b8785a9f7053f3483ef00f172d4b5809c4be46cbf6249a03c8fd53c4a14`

| File | CPU | Digests match |
|---|---|---|
| `reference-sample-x86_64.json` | Intel Xeon @ 2.10 GHz (AVX2, AVX512) | yes (reference) |

To add yours, run `python3 harness.py` and open a pull request with the file, or paste its contents into a **Pilot sample** issue. Samples contain no hostname, IP address, user name or seed.
