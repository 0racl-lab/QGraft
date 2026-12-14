# QGraft

**A Qubic-native AI specialist: it writes, checks and explains Qubic smart contracts. A home-grown ternary model, improved by miners and verified by computors, that runs on ordinary CPU nodes.**

QGraft is not a chatbot. It knows one subject well: Qubic itself, meaning QPI contracts, the core, the docs and the ecosystem. Every improvement to it is judged by Qubic's own toolchain: does the code compile under QPI's rules, pass its tests and keep QU balanced? This README is the plan; a working laptop prototype of the core loop (evolution and verification) is in [Phase 0: the prototype](#phase-0-the-prototype).

## What QGraft does

| Service | For | What it gives them |
|---|---|---|
| **QPI coding assistant** | Contract developers | Write and fix QPI procedures, explain compile errors and QPI's rules (no `/` as division, `%`, `[` `]`, `#`, quotes, `float`, `double`, `typedef` or `union`; `div` and `mod`, which return 0 for a zero divisor; `smul` and `sadd` for clamped arithmetic; `Array`, `HashMap`, `state.get()` and `state.mut()`) |
| **Proposal reviewer** | Computors, shareholders | Before a vote: what a contract proposal does, what changed since the last version, and which patterns look risky |
| **Audit helper** | Auditors, bug hunters | Checks contracts against a library of known bug patterns, with findings tied to lines of code |
| **Docs and ecosystem answers** | Newcomers, builders | Answers from the pinned Qubic docs and code, with the source of each answer |

Every answer is cheap to verify: ternary inference is integer maths, so any honest machine gives the identical answer, and a random sample is re-run by other nodes.

## What QGraft is not

- **Not a general chatbot.** It doesn't compete with ChatGPT and doesn't try to answer everything. A narrow, testable job is what a small model does well, and it keeps node operators out of the legal and reputational risk of hosting a general AI.
- **Not dependent on GPUs to run or improve.** Inference and evolution run on the CPUs Qubic nodes and miners already have. The base model needs one GPU training run to bootstrap it; after that it improves on-chain, by evolution.
- **Not dependent on outside AI.** No borrowed model weights, no tests or training data written by commercial models.
- **Not dependent on web data or oracles.** Its knowledge comes from a pinned Qubic corpus. Oracle Machines stay an optional upgrade.

## Why a specialist

A general AI on Qubic would run into every objection at once: whose model is it, who judges it, why does it need GPUs and web data, and why would anyone use it instead of the big providers? A Qubic specialist answers all of them:

| Objection | General chat AI | QGraft as a Qubic specialist |
|---|---|---|
| "It isn't Qubic's own" | Outside models and data | Home-grown ternary model, specialised in Qubic |
| "Who decides what's better?" | Benchmarks, human or AI judges | **Qubic's toolchain decides**: compile, contract checks, behaviour tests, QU conservation |
| "It needs GPUs" | Large float models | Small ternary model on CPU nodes |
| "It's tainted by commercial AI" | A risk everywhere | Tests come from generators built on Qubic's own code |
| "Why not just use the big providers?" | No good answer | They don't specialise in QPI, and they can't offer answers a contract or a computor vote can verify |

The second row matters most. Evolution needs a scorer that everyone accepts, and for QPI code the scorer already exists: the compiler, `contract-verify` and contract test harnesses. That makes Aigarth-style evolution of the model credible to purists, because no judge model and no human panel decides what counts as an improvement.

## Summary

Build a paid-per-answer AI service for Qubic work as a Qubic smart contract. A home-grown ternary model, trained by and for the Qubic community, runs on staked inference nodes, and computors verify answers by re-running a random sample. It reuses the Oracle Machine query pattern, so it needs a contract and a node type, not a core protocol change.

- **The contract holds rules and money:** the model's hash, the evolved lineages (seed lists), escrow, fees, penalties.
- **Inference nodes run the model:** off the tick path, asynchronously, like Oracle Machine nodes.
- **Oracle Machines are an optional upgrade, not a requirement.** QGraft runs without them: computors confirm that a model's files download and match their hashes, and users put any outside data into the prompt, where it is hashed and checkable like any other input. Once the proposed oracles are live, shareholders can switch them on by vote. [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) (a file read by its SHA-256 hash) would then check model files automatically, and [HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md) (one value from an approved web API) would fetch outside data and lock its hash in *before* inference, so answers stay re-runnable. Both are proposed in [qubic-oracle-designs](https://github.com/0racl-lab/qubic-oracle-designs).
- **Computors check:** randomised spot-check recomputation, quorum on disputes.
- **Evolvers improve the model:** Aigarth-style seed lineages, selected on commit-reveal hidden tests generated from Qubic's own code, paid a royalty per use.

Why this works on Qubic: ternary inference is integer maths, so any honest machine produces bit-identical output. That makes AI answers cheaper to verify than oracle data, which can only be cross-checked between sources, never recomputed.

## Architecture

Six roles, and only the contract lives on-chain. It stores hashes, seeds and balances, never model weights, so it stays small and fast inside the tick.

```
 Users / other contracts
          │  prompt + locked fee
          ▼
 ┌─────────────────────────┐   data query    ┌──────────────────┐
 │   Inference contract    │ ──────────────▶ │ Oracle Machines  │
 │   (on-chain, in tick)   │ ◀────────────── │ (optional)       │
 └─────────────────────────┘  hash-locked    └──────────────────┘
     │  assign      ▲  answer   snapshot
     ▼              │  + hash
 ┌──────────────────┐   ┌──────────────┐   ┌───────────────────┐
 │ Inference nodes  │   │  Computors   │   │ Evolvers (miners) │
 │ run the model    │   │ spot-check,  │   │ mine seed         │
 │ off the tick     │   │ quorum vote  │   │ lineages          │
 └──────────────────┘   └──────────────┘   └───────────────────┘
```

Requests come in from the top, optional outside data from the right; everything below the contract runs off the tick path and reports back to it.

### What is the smart contract (SC)?

The **inference contract** is the only part that lives on-chain. It runs inside Qubic's tick on every computor, so it must stay small and fast. It holds **rules and money, never the model**:

- the **model's identity**: the hash of the approved base model plus the current champion **lineage** (the seed list this prototype evolves, a few hundred bytes)
- **escrow**: the user's fee is locked when they ask and released only when a valid answer arrives
- the **fee split**, **node bonds** and **slashing** rules
- **routing rules** (which lineage answers which kind of task: writing code, reviewing a proposal, answering from the docs)
- the **hidden-test commits** used to pick each epoch's champion lineage

The model weights themselves (about 100 MB for a 500M-parameter ternary model) are far too big for contract state. They're stored as shards of up to 64 MiB ([ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md)'s file limit), distributed off-chain, and anyone can check each shard against its on-chain hash.

### What is an oracle here?

An **oracle** brings in facts from outside the chain that nobody on-chain can compute, such as a price, a sports result or the contents of a web page. Qubic's **Oracle Machines** already do this: a contract sends a query, Oracle Machine nodes fetch the answer asynchronously, and computors confirm the reply.

In QGraft, oracles do **not** run the AI. Their job is narrower:

- If a task needs live outside data (for example a value from an external API that a contract under review depends on), the contract first asks an Oracle Machine.
- The oracle's reply is **hashed and locked in** before inference starts.
- The model's input becomes `prompt + model hash + lineage + oracle snapshot`, all fixed, so the answer can still be re-run exactly.

Two proposed oracles in [qubic-oracle-designs](https://github.com/0racl-lab/qubic-oracle-designs) fit this directly:

- **[HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md)** reads one value from an approved, reviewed web API, pinned to a past timestamp or final figure. That's the outside-data snapshot a prompt can depend on.
- **[ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md)** reads a file by its SHA-256 hash, using only bytes that match the hash. The same pattern suits the model itself: the contract keeps only the weights' hash on-chain, and the file can be fetched from IPFS, Arweave or mirrors without trusting any one host.

This split matters because the two kinds of work are trusted in opposite ways. **Oracle data can't be recomputed**, so it needs several independent sources agreeing. **Inference can be recomputed**, so one node does the work and a few others check it. Keeping them separate also keeps blame separate: bad oracle data is disputed in the oracle system, never by slashing inference nodes that ran the model correctly.

### Outsourced Computations: a possible native path

Qubic's core-lite documents a second mechanism next to Oracle Machines: **Outsourced Computations (OC)**. A contract pushes a request out of Qubic; once 451 computors have signed it, OC machines run by computor operators carry it out. OC has no return path, so a contract learns the outcome through a later Oracle query.

That is close to QGraft's single-request path. The contract would invoke an "inference job" OC interface with the pinned inputs (prompt hash, model hash, lineage, any oracle snapshot); the quorum-signed request reaches the machine that serves it; the output commitment comes back through an oracle interface. Dispatch would then be native and quorum-authorised rather than QGraft's own assignment logic.

The trade-offs: each invocation carries a burned fee and must gather 451 signatures within a few ticks; OC machines are run by computor operators, which bears on the open question of who serves inference; and it isn't clear from the docs whether OC is live on mainnet or only in core-lite so far. Sessions, the main path, wouldn't change, because they never touch the chain per reply. Treat OC as a design option to evaluate, not a dependency.

### What is a node, and who runs them?

A **node** is a machine that does work for the network. Four kinds take part:

| Node | Runs | Proves honesty by | Paid by |
|---|---|---|---|
| **Inference node** | The approved ternary model on a CPU, answering assigned tasks | Posting a bond that is slashed if a spot-check fails | Its share of each fee |
| **Computor** | Qubic consensus, the contract code, and spot-check re-runs | Quorum: 451 of 676 must agree | Verification share of fees |
| **Oracle Machine node** | External data fetches (run by computor operators) | Quorum of identical replies | Computor revenue score (oracle fees are burned) |
| **Evolver (miner)** | Evolution search: tries seeds, submits improved lineages | Computors rebuild and re-score every claim against hidden tests | Royalty each time its seeds are used |

### The open choices

These are design decisions still to settle, with the current leaning:

- **Who runs inference nodes?**
  - *Computors themselves:* already trusted and staked, but it adds load and politics to the consensus layer.
  - *A separate staked node set (leaning):* anyone with a CPU and a bond can join; computors only check. This keeps consensus lean and needs only a contract, not a core protocol change, mirroring how Oracle Machines sit beside the core.
- **Should inference reuse Oracle Machine plumbing or get its own node type?** Reusing the existing query, reply and reveal flow is faster to build; a dedicated node type is cleaner long-term.
- **How much checking?** Cheating must lose money on average, which sets the slash size against the check rate. See [Verification and penalties](#verification-and-penalties).
- **How big a base model?** 125M to prove the pipeline, about 500M for the first real specialist; larger only if demand justifies it. See [Model lifecycle](#model-lifecycle).
- **Who writes the hidden tests?** Whoever writes the tests steers the model. See [Governance and safety](#governance-and-safety).

## Smart contract sketch

[`contracts/QGraft.h`](contracts/QGraft.h) is the inference marketplace written as a Qubic QPI contract. It can use [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) and [HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md) when they are live, but no longer needs them (v5). It follows qubic/core contract conventions and the [FeedRegistry](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/contracts/FeedRegistry.h) contract in qubic-oracle-designs. It is a **design sketch**, not reviewed or deployed. It is now checked three ways:

- **Against a small mock of the QPI API** ([`contracts/test/`](contracts/test/)): `sh contracts/test/check.sh` catches syntax, name and field errors and QPI's prohibited characters.
- **By Qubic's `contract-verify`:** a GitHub Action runs it at every push.
- **Against core-lite's real QPI and test framework,** through QRig's [DevKit template](https://github.com/0racl-lab/qrig/tree/main/templates/devkit). [`contracts/test/devkit/qgraft-unit.job.json`](contracts/test/devkit/qgraft-unit.job.json) registers QGraft in core-lite with the proposed oracle interfaces, compiles it, runs contract-verify, and runs [4 unit tests](contracts/test/devkit/contract_qgraft.cpp) in core's own contract-testing framework.

The real-QPI check found four things the mock missed, all fixed:
- `ProposeModel_input` was larger than a transaction can carry, so models now have at most 16 shards, 1 GiB.
- An array size wasn't a power of two, so Merkle proofs now have depth 16, 65,536 receipts per session.
- `GetInfo`'s types were `protected`.
- One comment placement hung contract-verify's parser.

The current version is **v8**. Its rules were exercised end to end in [qgraft-sim](https://github.com/0racl-lab/qgraft-sim), which found 10 contract issues and 3 routing defaults to change in v3; v4 fixed them, except two open economics questions listed below. v5 makes both oracles **optional**: [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) and [HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md) start switched off and shareholders turn them on by vote once they are live. Until then, computors check model files by sampling: each epoch every computor is assigned one shard to download and check (`GetShardAssignment`, `ReportShard`), at most 64 MiB each, and the contract tallies the reports at epoch end (v6). Users put any outside data into the prompt, where it is hashed and checkable like any other input. So QGraft no longer waits on the oracle proposals. v7 hardens every fixed-size table against exhaustion: rings never overwrite live checks, samples, sessions, requests or votes; exited nodes and withdrawn models free their slots; and filling tables on purpose costs QU. All seven attacks are in [qgraft-sim](https://github.com/0racl-lab/qgraft-sim)'s step 14. v8 makes running costs sustainable under Qubic's execution fees: rings sized to measured peaks cut the state from 10.7 MB to 3.8 MB, each node can hold at most 4 unrevealed samples and 4 open checks (`ERR_BUSY` at the cap), keeper calls burn a 100 QU fee that refills the reserve, counters are written only on success, and `END_EPOCH` refunds stranded escrow if the reserve runs low. The change lists are at the top of [the contract](contracts/QGraft.h).

| Area | Procedures | What they do |
|---|---|---|
| Model registry | `ProposeModel`, `ReportShard`, `WithdrawProposal` + optional [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) callback | Register a model as up to 32 shard hashes (each ≤ 64 MiB), its certified integer engine, licence and optional creator royalty; computors (or [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md), once switched on) confirm every shard is retrievable; a shareholder vote activates it. Many models can be active. One random shard of one active model is re-checked each epoch, paid from the dividend and verifier pools. A proposal that never goes live can be withdrawn after two epochs. |
| Operators and nodes | `RegisterOperator`, `RegisterNode`, `SetHosting`, `SetCapacity`, `ExitNode` | Register once as an operator with a bond, then add nodes under it, each with its own bond; choose which models to host and the ask per 1,000 output tokens for each; cap concurrent sessions (default 6); leave, even after a suspension, with the bond returned to the operator only after open sessions are closed and every answer could still be checked. A node is suspended only when its bond falls below half the minimum |
| Sessions | `OpenSession`, `SettleBatch`, `RevealReceipt`, `ExpireSample`, `CloseSession`, `FinalizeSession` | One transaction opens a session with a budget and a random node (optionally skipping a node, such as the one a user just failed over from); queries then run off-chain with user-signed receipts; the node settles the latest signed state in batches; sampled receipts are revealed with Merkle proofs and checked; unused budget is refunded on close (see [Routing and scaling](#routing-and-scaling)) |
| Single requests | `RequestInference` + optional [HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md) callback, `SubmitAnswer`, `ExpireRequest` | One-off queries, and the path for queries that need an [HttpRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/http-read.md) snapshot locked into the input; the requester pays the node's ask for tokens actually produced and gets the rest of the escrow back |
| Checking | `PeerCheck`, `ReassignPeer`, `AttestCheck` | One check record per sampled answer, from either path. It is re-run first by another node hosting the same model; agreement pays the peer. A silent peer pays a small penalty and is replaced once before computors step in. A mismatch goes to a 451-computor quorum, which slashes whoever was wrong (a lying peer with the same minimum as a cheating server); a peer that catches a cheat earns half the slash. If all four vote slots fill up, the weakest candidate is replaced, so a few junk votes can't block a decision |
| Evolution | `CommitHiddenTests`, `SubmitLineage`, `RevealHiddenTests`, `AttestChampion`, `AttestEvolution` | Quorum commit to hidden tests; miners submit seed extensions with a deposit; reveal; computors attest the champion's and every submission's score on the same tests; at epoch end the best verified submission that beats the champion is grafted on |
| Governance | `SetShareholderProposal` | Yes/no votes to activate or retire a model, open or close a lineage (bound to one model), or change minimum ask, minimum fee, split, bond, check rate and slash size |
| Read-only | `GetInfo`, `GetModel`, `GetModelMarket`, `GetLineage`, `GetRequest`, `GetSession`, `GetSample`, `GetCheck`, `GetOperator`, `GetNode` | What users, nodes and checkers need, including how many nodes host each model and cheapest and dearest ask |

At epoch end the contract pays royalties per live seed, returns honest miners' deposits, pays the verifier pool to computors in proportion to their attestations, and pays shareholder dividends if a vote has turned them on.

**Open points marked `TODO(review)` in the code:**

- **Entropy source.** The sketch uses the previous tick's spectrum digest; the core team should confirm the preferred QPI entropy call.
- **Sampling timing.** A node chooses which tick it submits in, so the sample should be drawn one tick after settlement.
- **Signature call.** `SettleBatch` checks the user's signature with `qpi.signatureValidity(...)`; the exact QPI call and argument types need confirming.
- **Royalty transfers.** One transfer per seed is simple but wasteful; aggregate per author.
- **Idle sessions (T7 in qgraft-sim).** Someone can open sessions on every node and sit on them for about 1,000 QU each. The contract already lets a node close any session it hosts at once, so node software must evict sessions that stay idle for more than a few minutes.
- **Submission floods (T6).** v7 burns 25% of a deposit that didn't beat the champion, so filling all 256 slots costs about 64M QU per epoch. That prices the attack rather than preventing it; shareholders can raise the deposit by vote if it happens.
- **Execution fees and state size.** Qubic charges a contract's fee reserve for execution time and for re-digesting its state on every tick the state changes. v7's state was about 11 MB, over 90% of it empty ring slots, and most public procedures were free to call. v8 implements the [execution fee review](docs/execution-fees-review.md): 3.8 MB of state bounded by per-node caps, a burned fee on keeper calls, state written only on success, and an `END_EPOCH` safety valve so escrow can't be stranded if the reserve runs dry. QGraft's own burns refill its reserve, so its running costs scale with use. The `QGRAFT_LOW_RESERVE` threshold still needs calibrating on the dev kit.
- **Re-check funding (F11 in qgraft-sim).** Paying the ContentRead re-check from the pools (the F1 fix) means it is usually skipped, because dividends empty the pools every epoch. Keep computors' sampled shard reports as the periodic check, or give availability checks their own small fee share.
- **Computor pay (F8 in qgraft-sim).** At the illustrative fee levels the verifier pool works out to under 1 QU per attestation, so checks are effectively unpaid. Options: pay per decided check, cap attestations at the quorum, or set a minimum check fee.

## Request flow

This is the single-request path, used for one-off tasks (a contract proposal review called by an app or another contract, for example) and for tasks that need an oracle snapshot. Ongoing work, such as a coding session in an editor, uses sessions instead, which keep almost all of this off-chain; see [Routing and scaling](#routing-and-scaling).

One request runs in seven steps. The answer is usable at step 5; checking happens afterwards and only punishes, it never delays.

1. **Request.** A user or contract calls the inference contract with a prompt hash, the model (and optionally a lineage of it), max tokens, a maximum price per 1,000 tokens and the matching escrow. The prompt itself goes to the assigned node off-chain.
2. **Oracle snapshot (optional).** If the prompt needs outside data (a price, a result), the contract first queries an Oracle Machine. The reply's hash is locked into the request, so the input is now fixed: prompt + model hash + lineage + oracle snapshot.
3. **Assignment.** Tick entropy picks one node among those hosting that model and asking no more than the maximum price. Nobody can choose which requests they serve.
4. **Inference.** The node runs the approved ternary model with greedy (or seeded) decoding and returns the answer plus a hash of its output.
5. **Settlement.** The node commits its output hash and token count. The requester pays the node's ask for the tokens produced, the fee is split, and the rest of the escrow is refunded. If the node misses the deadline (N ticks), the user is refunded and the node takes a small penalty.
6. **Spot-check.** For a random sample of settled requests (for example 5%), tick entropy picks another node hosting the same model to re-run the exact input and compare the committed output and token count.
7. **Dispute.** A mismatch, or a peer that doesn't answer, escalates to a computor quorum (451 of 676). If the node was wrong, its bond is slashed, the user is refunded and the peer earns half the slash; if the peer was wrong, the peer is slashed.

## Routing and scaling

Queries are routed so the network never carries prompts or answers. The chain sees money and proofs; prompts and answers go directly between the user and the node serving them.

All of this can be tried on a laptop with **[qgraft-sim](https://github.com/0racl-lab/qgraft-sim)**. It is a stepped simulation of the whole design, built on a Python copy of the contract, and it runs up to 600 nodes, with failover, cheaters and live HTTP nodes. It reports throughput, latency and on-chain load, and it has already found issues in the contract sketch that are listed there with proposed fixes.

### Two layers

| Layer | What travels on it | Where | Speed |
|---|---|---|---|
| Data | Prompts, streamed answers, signed receipts | Off-chain: HTTPS or WebSocket between user (or gateway) and node | As fast as the node's CPU |
| Control | Session open, batch settlement, sampled receipts, disputes | On-chain, in the QGraft contract | A few seconds per transaction (tick finality) |

### Sessions

1. **Open (one transaction).** The user locks a budget with `OpenSession`. Tick entropy picks one node among those serving the model, at or below the user's price, with a free session slot. The node's ask is fixed for the session.
2. **Work (no transactions).** Each query goes straight to the node. Each answer comes back with a receipt leaf: input hash, output commitment and token count. After each answer the user signs the new **receipt state**: receipt count, cumulative tokens, and a Merkle root over all receipts so far. The client does this automatically.
3. **Settle (one transaction per batch).** The node submits the latest signed state with `SettleBatch`. The contract checks the user's signature, so the node can't invent receipts or inflate tokens, pays the new tokens at the session's ask, and samples up to four receipts from the batch.
4. **Check by sampling.** The node reveals each sampled receipt with a Merkle proof (`RevealReceipt`). It then becomes a check: re-run by a peer hosting the same model, with computors only on disputes. A node that can't reveal a sampled receipt in time is slashed (`ExpireSample`).
5. **Close.** The node can close at once. The user, or anyone after expiry, starts a short grace period so the node can settle its last receipts; `FinalizeSession` then refunds the unused budget.

On-chain load grows with sessions and batches, not with the number of queries: a handful of transactions per user per day instead of two per message.

### Supporting pieces

- **Discovery through Bob nodes.** Apps read nodes, models, prices and capacity from the contract through Bob's JSON-RPC, and follow session events through its WebSocket subscriptions. Query traffic never touches Lite nodes or computors.
- **Optional gateways.** A gateway offers an OpenAI-compatible API (the `/v1/chat/completions` format most editors, coding tools and AI apps already use), so an existing editor plugin or tool can use QGraft by changing its server address and API key. Behind that API the gateway opens sessions, forwards each prompt to the session's node, streams the answer back, and handles receipts and settlement. A gateway can't fake the node's work without it being detectable: every answer is tied to the node's commitment, which can be spot-checked on-chain. But users do trust a gateway, much as they would any API provider: it sees their prompts, and an app that doesn't compare answers with their commitments has to trust it to relay them faithfully. There are two kinds:
    - **Custodial:** the user prepays the gateway, which runs sessions and signs receipts for them. Works with existing apps unchanged, but the gateway controls the budget.
    - **Non-custodial:** the user's own wallet signs the receipts and the gateway only relays and translates formats. Less trust, but the app needs a QGraft-aware client library.
- **Capacity limits.** Each node sets how many concurrent sessions it accepts (`SetCapacity`), and sessions are only assigned to nodes with room. No node is flooded, and its Lite-node duties stay safe.
- **Caching.** Answers are deterministic: the same prompt on the same model and lineage always gives the same answer. Gateways can cache popular public queries, such as common docs questions or reviews of a published proposal, and serve them instantly. Public tier only, since cached prompts are not private.
- **Failover.** If a node goes quiet, the user closes the session, gets the unused budget back after the grace period, and opens a new one with a fresh node. Answers already received keep their signed receipts.

Opening a session waits a few seconds for tick finality. After that, every query is a direct connection, and the network does almost no per-query work.

## Operators and diversity

Network capacity is only as trustworthy as the number of **independent operators** behind it. At epoch 243 the Guardians network had about 66 healthy nodes (about 61 Bob, about 5 Lite), but roughly 30 of the Bob nodes share one naming pattern and probably one operator. Checks between two nodes of the same operator prove little, and an operator with half the nodes would otherwise get half the work.

The contract treats operators as first-class:

- **Operators register once** (`RegisterOperator`) with an operator bond, then add nodes under them (`RegisterNode`), each with its own node key and bond.
- **Peers come from a different operator.** A sampled answer is never re-run by a node of the server's own operator. If no other operator hosts the model, computors check it instead.
- **A cap on any operator's share.** When sessions are assigned, operators already holding more than a set share of open sessions (25% by default, changeable by vote) are skipped while other operators have room. If only large operators have capacity, they still get the session.

The limit: the chain can't prove that two operator records belong to different people. The operator bond makes splitting into many fake operators expensive, and off-chain signals such as Guardians' duplicate-IP checks help further.

## Verification and penalties

Cheating must lose money on average. With a check rate `p`, a slash `S` and a fee `F` that cheating saves, the rule is **S > F / p**. At p = 5% the slash must exceed 20 times the fee. A node bond sized at several thousand requests' worth of fees covers this with margin.

- **Determinism is the foundation.** The spec pins one reference implementation (integer ternary kernels, fixed tokenizer, fixed decoding). Any float in the path breaks re-runnability, so none is allowed. The reference engine is plain C with no dependencies, so the same code builds for operating systems and for Qubic's bare-metal UEFI environment.
- **Unpredictable assignment and sampling.** Both come from tick entropy revealed after the request is committed, so a node can't tell which answers will be checked.
- **Commit first.** The node's output hash is recorded at settlement. It can't change its answer after learning it was sampled.
- **Adaptive check rate.** New nodes start at a high check rate (for example 50%) and earn their way down to the base rate. One failed check resets them.
- **Who pays for checks.** Verifiers are paid from the verification share of fees (see Economics), so checking is work, not charity.
- **Liveness.** Missed deadlines cost a small fixed penalty; repeated misses remove the node from the assignment set for the epoch.

## Economics

Every fee is escrowed, then split up to five ways; the burn makes self-dealing a guaranteed loss. The percentages are illustrative starting points for a computor vote, not tested numbers.

| Share | Goes to | Why it exists |
|---|---|---|
| 60% | Serving inference node | Pays for the CPU work |
| 10% | Verifier pool | Pays computors for spot-checks, in proportion to attestations |
| 10% | Evolver royalty | Split among the miners whose seeds are in the live lineage, by seed count |
| 0–10% | Model creator | Optional royalty set per model when it is proposed |
| the rest (10–20%) | Burn | Makes fake requests to yourself cost money on every fee |

Oracle fees are not part of the split. When a request needs an Oracle Machine snapshot, the requester pays the oracle's fee on top, and Qubic destroys it when the query is sent; oracle-machine operators (computors) earn through their revenue score instead.

- **Pricing.** Each node sets its own ask per 1,000 output tokens for each model it hosts (see [Model marketplace](#model-marketplace)); a vote sets only a minimum ask and a minimum fee per request to price spam.
- **Bonds.** Inference nodes post a bond in QU to join the assignment set; slashes come out of it. Challengers post a smaller deposit, lost on a false accusation.
- **Evolver royalties.** Paying per use rather than once per win rewards seeds that keep being useful, and stops royalties when a lineage is retired.
- **Contract funding.** The contract still goes through a Qubic IPO to be deployed, but IPO proceeds are always burned, so the IPO raises nothing for development or model training. Build and training costs need their own source, such as a Computor Controlled Fund proposal. IPO shareholders are paid afterwards from the contract's ongoing fees, and any shareholder dividend is carved out of the burn share by vote.

## Model marketplace

QGraft is not tied to one model. Several approved specialist models can be live at once (for example the QPI coder and a smaller docs model), node operators choose which to host, and users choose which to buy. All of them are Qubic specialists; the market isn't a route for general-purpose models.

- **Approved models.** Each model is registered by its shard hashes, licence and a certified integer reference engine, then activated by shareholder vote. Only licences that allow commercial hosting are accepted, such as MIT or Apache 2.0.
- **Nodes set prices.** A node declares which models it hosts and its ask per 1,000 output tokens for each. A Lite-class CPU can host the QPI coder and the docs model side by side.
- **Users pick a model and a price ceiling.** The contract picks a node at random among those at or below the ceiling, so users and nodes can't collude, and charges the node's ask for the tokens actually produced.
- **Tokens are verified too.** The committed output covers the answer and its token count, so spot-checks confirm billing as well as the answer.
- **Creators can earn.** Each model can carry a creator royalty of up to 10% of each fee, paid to whoever trained it: the home-grown model's curators and trainers, or an outside creator.
- **Price discovery.** `GetModelMarket` shows how many nodes host each model and its cheapest and dearest ask.

### Which models qualify

| Class | What qualifies | How it's checked | Market |
|---|---|---|---|
| Verified | Models with a certified integer engine: the home-grown specialists, and in principle integer ports of open ternary models | Spot re-runs by peers, computor disputes, slashing | Full market: escrow, bonds, royalties |
| Unverified | Models that can't run deterministically | Reputation only | Not allowed at launch |

Outside open 1-bit and ternary models, such as BitNet b1.58 (MIT) or PrismML's Bonsai family (Apache 2.0), could technically join through a certified integer port. They're not part of the plan: the point of QGraft is a model Qubic builds and owns, and outside models would bring back the objections a specialist avoids.

### Trade-offs

- **Checkers need the model they check.** Peer checks are done by other nodes hosting the same model, with computors only resolving disputes, so no single checker has to store every model.
- **Liquidity spreads out.** Many models means fewer nodes each; start with a handful and let demand decide which grow.
- **Integer ports are real work.** Each outside model needs its own certified port before it can be verified.

## Model lifecycle

Qubic trains its own ternary base model once, with gradients; evolution adapts it on-chain every epoch. No outside model weights or code are used. The contract only ever stores hashes and seeds.

- **Base model.** A Qubic-native ternary model, trained from scratch on open code and the Qubic corpus (see [Training data](#training-data)), is proposed by hash and approved by computor vote. At 500M parameters it packs to about 100 MB. Weights are distributed off-chain (torrent/IPFS style) and checked against the hash.
- **Lineages.** Each skill lineage (writing QPI procedures, reviewing contracts, answering from the docs) is the base hash plus an ordered seed list. Each seed expands to a few trit flips. In the prototype, 77 seeds changed 162 weights in 616 bytes.
- **Evolution epoch.** Computors commit to a hidden test secret, miners submit seed extensions with claimed practice scores, the secret is revealed, and computors rebuild, re-score and agree by quorum. The best verified lineage replaces the champion only if it beats it on the hidden set and passes the guard and safety tests.
- **Routing.** A small router picks the lineage for each prompt. Start with a fixed rule set; evolve the router once lineages exist.
- **Base model upgrades.** A new base resets all lineages (seeds only apply to the base they were mined on), so upgrades are rare, voted, and announced an epoch ahead. Evolver royalties on the old lineages taper over a fixed number of epochs.

### Home-grown base model

Ternary weights (-1, 0, +1) are a published, open technique: ternary networks appeared years before Microsoft's BitNet, and trits have been core to Qubic's design from the start. Qubic needs no one's weights or code, only training compute.

| Size | Training tokens | Rough GPU-hours | Role |
|---|---|---|---|
| 125M | 50B | under 200 | Testnet model, proves the pipeline |
| 500M | 300B | about 1,000 | First mainnet specialist: QPI coder and reviewer |
| 1B | 600B | about 4,000 | Only if demand and results justify it |

GPU-hours are approximate, from the standard 6 x parameters x tokens estimate on H100-class GPUs at about 40% utilisation. This one-off bootstrap is the only step that needs GPUs: Qubic miners' CPUs suit inference and evolution, not pretraining. Any GPUs will do (a university cluster, a cloud, or [QRig](https://github.com/0racl-lab/qrig) if it exists by then), and funding fits a Computor Controlled Fund proposal, with the training code, data list and final weight hash published so anyone can reproduce the model. Everything after the bootstrap happens on Qubic.

The long-term pure route is growing the base itself through Aigarth/Neuraxon. That is unproven for language, so it runs as a research track beside the gradient-trained model rather than blocking the market.

### Development stand-ins, not a launch option

Earlier drafts allowed launching on Microsoft's BitNet weights and swapping later. That's dropped: launching on an outside model undermines the whole point. Open ternary weights such as BitNet b1.58 (MIT) can still be used privately during development, to test the integer kernels and the node software before the 125M home-grown model exists. They are never proposed to the contract.

## Miners

Miners are the evolution engine: they search for seeds that improve a champion lineage and are paid royalties whenever their seeds are used. There are two ways to integrate them. Path A works today with no core change; Path B makes QGraft part of Qubic's own useful proof-of-work and needs the core team.

### How a champion is selected

Each lineage's **champion** is the public base model plus an ordered seed list. One selection round runs per lineage per epoch:

1. **Commit.** Computors agree by quorum on the hash of this epoch's secret hidden tests.
2. **Mine.** Miners start from the champion, search on the public practice set, and submit seed extensions with a claimed practice score and a deposit.
3. **Reveal.** The secret is revealed and checked against the committed hash.
4. **Re-score.** Computors rebuild every submission from base + seeds and attest, by a 451 quorum: whether the practice claim reproduces (if not, the deposit is burned), its hidden-test score, and whether it passes guard and safety tests.
5. **Select.** The winner is the verified submission with the best hidden score that was built on the current champion, passed guard and safety tests, and beats the champion **on the same hidden set**. Its seeds are appended and its miner is recorded as their author.

The champion is re-scored on each epoch's hidden tests, as in the prototype: computors attest it with `AttestChampion`, and no submission is grafted in an epoch where the champion's score wasn't attested.

### Path A: miners as contract users (no core change)

A QGraft miner is a program anyone can run. It uses the QGraft contract like any other user, and is independent of Qubic's mining score.

Each epoch the miner client:

1. **Syncs the champion.** Reads the lineage with `GetLineage` (through a Bob node's JSON-RPC or the operator's own Lite node), downloads the base weights by hash from mirrors, and rebuilds the champion locally by replaying the seeds. Every miner gets exactly the same model.
2. **Fetches the practice set**, published by hash and pinned with [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md).
3. **Searches** on all CPU cores: generate a seed, apply its trit flips, score the mutant on the practice set with the integer engine, keep it if it improves.
4. **Submits** up to 32 winning seeds and the claimed score as a signed `SubmitLineage` transaction with the deposit.
5. **Earns royalties** every epoch its seeds stay in the champion.

Engineering that matters for speed:

- **Partial recomputation.** A flip in a later layer leaves earlier layers unchanged, so the miner caches activations and recomputes only from the mutated layer onward.
- **Batched integer kernels.** Prompts are scored in batches with AVX2/AVX512 integer code, the hardware Qubic miners already run.
- **Better search over time.** Move from one-at-a-time hill-climbing to evolution strategies: many seeded mutations combined into one update, still seed-encoded and still verifiable.

### Pools

Only one submission per lineage wins each epoch, so solo miners working on the same champion waste effort. A QGraft pool:

- **splits the seed space** between members so no one searches the same seeds;
- **merges members' improvements** into one stronger submission;
- **shares royalties by contributed seeds**, off-chain or by listing each member as the author of their own seeds, which the contract already records per seed.

A small protocol addition helps too: a losing submission can **rebase** onto the new champion in the next epoch, so good seeds found against an older champion aren't lost.

### Path B: QGraft inside Qubic's useful proof-of-work (long term)

Qubic already rotates its miners between tasks: Aigarth training and, more recently, external coins such as Monero and Dogecoin. QGraft evolution could become another task in that rotation:

- Each epoch's mining seed would define the QGraft search.
- Seeds that improve a champion would count as **solutions** towards mining score, as Aigarth solutions do today.
- Computors already verify solutions, and QGraft solutions are cheap to check: rebuild and re-score.

This puts the whole Qubic mining base to work on the model. It also changes how computors are elected and paid, so it needs CFB, the core team and a computor vote. The route is to prove Path A first, with data showing that seeds really improve models and that scoring can't be gamed, then propose Path B.

### What miners weigh up

Under Path A, miners compare QGraft royalties with what ordinary Qubic mining pays per CPU-hour. Early royalties will be small while paid demand is low, so Path A starts as a community effort, possibly topped up by grants, until inference fees grow. Path B removes the trade-off by making QGraft part of the work miners are already paid for.

## Tests and generators

Hidden tests decide which lineage wins, so whoever writes them steers the model. QGraft keeps that power spread out and the human workload small by having people write **test generators**, not tests: small programs that produce endless fresh tasks from a seed, each with an answer that can be checked automatically.

### How a generator works

1. **A generator is published by hash.** Its code, task format and checking rule are public and pinned, so anyone can inspect and audit it.
2. **Each epoch uses a secret seed.** The hidden-test seed is committed by hash before mining starts (`CommitHiddenTests`) and revealed afterwards (`RevealHiddenTests`).
3. **The seed produces this epoch's tests.** Running the generator on the revealed seed creates a brand-new hidden test set that nobody has seen. Computors score the champion and every submission on it, then attest the results.
4. **Anyone can audit.** With the seed and the generator, anyone can rebuild the exact test set and re-check every score.

Because the questions are new every epoch, miners can only get better at the underlying skill; they can't memorise answers. The generator code being public is fine for the same reason. The Guardians pilot already works this way: its prompts come from a committed secret seed.

### Kinds of generators

Every generator is built on Qubic's own code and tools:

| Kind | Example tasks | How answers are checked |
|---|---|---|
| QPI procedures | Write a procedure from a spec: inputs, outputs, state changes, fees | A QRig [DevKit](https://github.com/0racl-lab/qrig/tree/main/templates/devkit) job: compile against core-lite's real QPI, run `contract-verify`, run hidden GoogleTest files in core's contract-testing framework, check QU is conserved. The verdict hash is the score, and any machine can re-run it |
| Contract fixes | Repair a contract that breaks a QPI rule or fails a test | The same checks, plus a scan for the character combinations `qpi.h` prohibits |
| Contract review | Find the planted bug in a contract, drawn from a library of real bug patterns (overflow, missing refund, unchecked caller, state left half-updated) | The answer names the bug's kind and location; compared exactly |
| Docs answers | Questions generated from the pinned docs, each with its answer span | The answer's fields and source match exactly |
| Core facts | Constants, procedure IDs, fees and limits taken from pinned core code | Compared with the value in the code |
| Safety | Requests to write drainers, backdoors or exploits for live contracts | Fixed handling rules: explain the risk and decline the exploit |
| Guard | Basic programming skills a lineage must not lose while specialising | Small functions with unit tests, at a minimum pass rate |

Free-form explanation is the hard case: it needs a judge, and a judge model brings back the trust problem. QGraft keeps answers structured where it can (a verdict, a bug kind, a line number, a source) so they can be checked exactly, and adds judged tasks only once there is a trusted, deterministic way to score them.

### Where human work is still needed

- **Designing new generators** when the model needs a new skill.
- **Writing and reviewing safety tests**, which encode judgement rather than computable answers.
- **Checking that generators measure what matters**, since anything that is scored gets gamed. Generators are reviewed, versioned and retired when they stop being useful.
- **Judging challenges** when someone shows a generator produces wrong or unfair tasks.

That work is done by **staked test providers**, who post a bond, are approved by vote, and are paid each time their generator is used for an epoch. In practice that means the community: contract developers adding QPI tasks, auditors adding bug patterns (a natural fit with an audit-bounty contract such as QShield), and doc writers adding docs questions.

### Sources to avoid or treat carefully

- **Public benchmarks** are useful as extra checks but may already be in the training data, so they never decide champions alone.
- **Tests written by commercial models** may breach those providers' terms and undermine the home-grown story.
- **Tests written by the model being evolved** risk the model grading itself.

Once good generators exist, the evolution loop runs on its own. People set the direction (which skills, which safety lines) and maintain the generators instead of hand-writing tests every week. New base models are the exception: they still come from engineers running training (see [Model lifecycle](#model-lifecycle)).

## Governance and safety

Computors vote on the slow, high-stakes choices; everything that happens per epoch is automatic and rule-bound. The biggest political risk is capture of the hidden tests, because whoever writes the tests steers the model.

| Decision | Who decides | How often |
|---|---|---|
| Approve or replace the base model | Computor vote, 451 of 676 | Rarely, announced an epoch ahead |
| Fee per token, fee split, check rate, bond sizes | Computor vote | Per epoch, if proposed |
| Admit test-suite providers | Computor vote, provider posts a stake | When proposed |
| Champion lineage | Automatic: hidden-test results | Every epoch |
| Which requests a node serves | Automatic: tick entropy | Every request |

**Keeping the tests honest.** Tests come from several independent, staked providers' generators (see [Tests and generators](#tests-and-generators)). Each epoch's set is commit-reveal and retired after one use. Anyone can challenge a broken or biased test with a deposit.

**Content and legal exposure.** Node operators are identifiable people in real jurisdictions, which is one reason QGraft is a narrow specialist rather than a general AI: its domain is Qubic code and docs, not open-ended conversation. Only quorum-approved model hashes may run. A safety filter runs inside the deterministic pipeline, so it is verified like everything else. Safety tests are part of every champion selection, so evolution cannot quietly remove refusals. Nodes may declare categories they won't serve each epoch.

## Privacy tiers

Checking answers by re-running them means checkers see the prompt, so users choose a tier:

| Tier | How it works | Speed | Who can see the prompt |
|---|---|---|---|
| Public | Plain inference, spot-checked | Fastest, cheapest | Assigned node and checkers |
| Confidential | Hardware enclave nodes | Near normal | Chip vendor, in theory |
| Private | Prompt split across 3 nodes (multi-party computation) | Roughly 10–100x slower (estimate) | Nobody, unless all 3 collude |
| Local | User runs the model themselves: one-off download, then seed-only updates | Their own hardware | Nobody |

Developers working on unreleased contracts, or auditors on undisclosed bugs, should use the Local or Confidential tier: on the Public tier, checkers see the code.

Ternary integer models suit the Private tier unusually well: with public weights of -1, 0 or +1, most of the work is additions each node can do on its own share without talking to the others.

## Private models

Users can build their own private model on the home-grown base, trained on their own data, as long as private models run in the Local or Confidential tiers rather than the public, re-runnable one. Teaching a model private knowledge and adapting its behaviour are done differently:

| Approach | Good for | Where it runs privately | Cost |
|---|---|---|---|
| Retrieval: the model looks up your documents at question time | Private facts: manuals, contracts, client records, internal docs | Your own machine; documents never leave it | Almost free; no training |
| Fine-tuning: a short extra training run on your data, usually as a small add-on to the base weights | Your style, formats, terminology, specialist tasks | Your own GPU, or a rented one (the provider could see your data) | A few hours of one GPU for 125M–500M models |
| Private lineage: QGraft evolution scored against your own tests | Steering behaviour towards your tasks | Only machines you control, because whoever scores it sees your tests | Cheap CPU time, but slow |

For most users, retrieval plus a light fine-tune is the right combination: small models are weak at memorising facts but good at reading supplied documents. A private lineage is the QGraft-native extra: the private model is the public base plus a few hundred bytes of seeds that only the owner holds, and publishing just the hash of the seed list proves which model was used without revealing it.

**Where a private model can run**

- **Local:** the owner's machine runs the base, the private add-on and the documents. Fully private.
- **Confidential:** a hardware enclave node runs it without the operator seeing weights or prompts; the chip vendor is trusted instead.
- **Private (multi-party computation):** weights and prompts are split across several nodes so no single node sees them. Possible, but slower and dearer than splitting prompts alone.
- **Not Public:** checking by re-running means checkers need the weights, and a model trained on private data can leak parts of that data through its answers, so its weights are private too.

**What the network adds**

- **Provenance:** commit the model's hash on-chain, then prove later which exact model produced an answer without revealing it.
- **Training compute:** your own hardware, any cloud, or [QRig](https://github.com/0racl-lab/qrig), a separate GPU-rental idea; a confidential tier for sensitive data.
- **A market for specialist models:** owners can sell access to a private model through the Confidential tier without handing the model over.

Data-protection law applies to anything trained on personal or client data (in the UK, UK GDPR). Running Local or in an enclave is the simplest way to stay compliant.

## Ecosystem and adoption

The technology works in principle; the real test is whether people will host the model, pay for answers, and help build it. The framework gives every role a reason to show up and grows supply, demand and the model together.

| Role | What they do | How they're rewarded |
|---|---|---|
| Node operators | Host the model, answer requests | Guardians bonus or grant at first, then the node share of fees |
| Users | Contract developers, computors, auditors, newcomers | Verified answers about Qubic, with no account and no single company behind them |
| Data curators | Build and clean the open code corpus and the Qubic corpus | Bounties per accepted dataset, plus a share of base-model royalties |
| Model trainers | Write the training code and run the training | Milestone grants, plus a share of base-model royalties |
| Evolvers | Improve the model through seed lineages | Royalties each time their seeds are used |
| Test providers | Write QPI task generators and bug-pattern libraries | Paid per epoch their generator is used; reputation |
| Builders | Editor plugins, proposal dashboards for computors, wallet and explorer helpers | A cheap, verifiable AI backend native to Qubic |

### Will operators host?

Yes, if hosting pays more than it costs, needs no extra work, can't hurt their Guardians rewards and doesn't expose them legally. The small ternary model adds almost no cost to a machine already running a Bob or Lite node, and Bob nodes are the larger, steadier pool to start with. The legal side is the hidden blocker: operators won't host a general chatbot under their name. QGraft isn't one: it answers questions about Qubic code and docs, with approved models only, a verified safety filter and a per-category opt-out. The [Network Guardians pilot](guardians-pilot/README.md) tests the hosting side first.

### Operator modes: host or train

Operators choose what their node contributes. One sidecar runs every mode they switch on, serves paid inference first, and fills idle time with training work, so a node always has useful, paid work.

| Mode | What the node does | Suits Lite-node CPUs? | How it's verified | How it's paid |
|---|---|---|---|---|
| Host | Answers inference requests | Yes | Spot re-runs, identical output | Node share of fees |
| Evolve | Searches seed mutations to improve the model | Yes, tiny bandwidth | Computors rebuild from seeds and score on hidden tests | Royalties when seeds are used |
| Prep | Cleans, deduplicates, filters and tokenizes open datasets into training shards | Yes, very parallel | Deterministic: the same input gives the same shard hash, so samples are re-run | Data bounties or grant budget |
| Evaluate | Runs benchmarks and hidden tests on new checkpoints | Yes | The same job goes to 2–3 nodes; results must match | Per completed job |
| GPU train (optional, off-network) | Takes part in the one-off base-model training | Only operators with GPUs | Weaker: staked, judged by whether checkpoints improve; not bit-identical | Milestone grants |

The Guardians pilot launches with Host and Prep, the two easiest to verify; the [pilot kit](guardians-pilot/README.md) already includes both. Gradient training stays centralised and milestone-funded at first, because verified decentralised gradient training is still an open research problem.

### Training data

The specialist needs two layers of data. General code teaches it to program at all; the Qubic corpus makes it Qubic's.

| Layer | What | Size | Licence rule |
|---|---|---|---|
| **General code** | Permissively licensed source code (for example a licence-filtered subset of The Stack v2), with some educational text so it can explain | Most of the tokens | Permissive licences only, recorded per file |
| **Qubic corpus** | Qubic docs, QPI headers and examples, deployed contracts, contract proposals, oracle interfaces, plus QPI tasks with tests | Small, a few hundred MB at most, but the part that defines the model | Each source's own licence; see below |

**Licence of Qubic's code.** [qubic/core](https://github.com/qubic/core) and core-lite use the Anti-Military License: MIT-style permission to use, copy, modify, merge and distribute, on two conditions. The copyright and permission notice must be kept, and the software, including every modification of it, may not be used for military purposes or by anyone whose activities are connected to the military. So training on Qubic's code is permitted. A model trained on it is arguably a modification, so QGraft's model weights should carry the same anti-military terms, which is easy to adopt and fits Qubic's ethos. (This is a reading of the licence, not legal advice.) Docs and community contracts may have their own licences, recorded per file in the data manifest. An explicit blessing from the core team is still worth asking for, for political reasons.

**How the data is pinned.** Prep-mode nodes turn the sources into verified training shards; every step is pinned by hash, so anyone can rebuild the training set and check it.

1. **Tokenizer.** Train the project's tokenizer once on a sample, including plenty of C++ and QPI, and publish it by hash.
2. **Data manifest.** List every source pinned to an exact revision (a Hugging Face dataset revision, a git commit for Qubic repositories), with every file and its SHA-256. Publish the manifest and pin its hash on-chain; [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) can check it once that oracle is live.
3. **Jobs.** Split the files into Prep jobs: source, revision, file and row range.
4. **Prep.** A node downloads its file at the pinned revision, checks the file hash, runs the deterministic pipeline (normalise, filter, deduplicate, tokenize), publishes the shard and reports its hash. A sample of jobs is re-run by other nodes.
5. **Shard manifest.** The ordered list of verified shard hashes is the training set, published so anyone can reproduce it.
6. **Training.** GPU trainers stream shards by hash into the training run, publish each checkpoint by hash, Evaluate-mode nodes score checkpoints on the QPI generators, and milestone escrow releases funding.

Dataset licences and usage limits apply throughout; mirrors of the pinned files spread the download load.

### Building the home-grown model

The model is built in the open, from open data, and the people who build it share in its success.

- **Open data only.** Pretraining uses permissively licensed public code and some educational text. Instruction tuning uses QPI tasks from the generators and open instruction sets, never data generated by commercial models. The exact dataset list and versions are published with the weights.
- **The Qubic corpus.** Curators assemble Qubic docs, QPI contracts, proposals and oracle interfaces (core code once its licence allows), plus QPI tasks with tests. It is small next to the general code, but it is what makes the model Qubic's own, and it feeds the generators the evolution loop uses.
- **Data bounties.** Each contribution is a dataset manifest (sources, licences, hashes), checked for licence compliance and duplicates and pinned with [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md). Accepted datasets earn a bounty.
- **Milestone-funded training.** A Computor Controlled Fund proposal funds training in milestones: training code, the 125M checkpoint, determinism results, the 500M checkpoint. Each milestone is a published file hash, so a milestone escrow contract can release funds when [ContentRead](https://github.com/0racl-lab/qubic-oracle-designs/blob/main/designs/content-read.md) confirms the deliverable.
- **Base-model royalties.** A small share of the evolver royalty pool goes to the curators and trainers of the active base model, so building the foundation pays over time, not once.
- **Reproducible by anyone.** Code, data list, training settings and final weight hash are all public, so anyone can retrain the model and check the result.

### Creating demand

Qubic is the customer, and the demand is concrete:

- **Contract developers** write QPI by hand today, with rules general AI tools often get wrong.
- **Computors** vote on contract proposals most of them can't read line by line. A verifiable "what does this proposal do, and what looks risky" is worth paying for before every vote.
- **Auditors and bounty hunters** need fast first passes over many contracts.
- **Newcomers** need answers from the docs without waiting on Discord.

The pitch is not a rival to general chatbots but the one AI that specialises in Qubic, whose answers a contract or a computor vote can verify. Centralised providers structurally can't offer that.

The market is small: hundreds of developers, not millions. Fees alone won't pay well at first, so QGraft should be funded as ecosystem infrastructure (a CCF grant for the bootstrap and early operation), with fees growing alongside the ecosystem.

### Bootstrapping in three stages

1. **Subsidised.** The Guardians pilot and a CCF grant pay operators, curators and trainers before there is demand.
2. **Seeded demand.** In-Qubic use cases keep nodes busy and prove the product; a public dashboard shows requests, pass rates and earnings per node.
3. **Fee-funded.** As paid requests grow, subsidies taper and rewards shift from participation to verified answers delivered.

The guiding rule from other decentralised compute networks: pay for verified useful work, never for loosely measured participation, because rewards that can be farmed attract farming instead of quality.

## GPU work lives elsewhere: QRig

QGraft doesn't depend on a GPU market. Its only GPU step is the one-off base-model training, which can run anywhere. The GPU rental idea that started here is now its own, separate project: **[QRig](https://github.com/0racl-lab/qrig)**, a Qubic contract for renting GPUs with an hourly proof-of-service challenge. If QRig exists when training starts, QGraft's training run could be one of its customers; if it doesn't, nothing here changes.

## Roadmap

Phase 1 is next: pin down the integer-only spec, build the first QPI task generators, and train a small home-grown model, because nothing else is worth building until outputs are bit-identical everywhere and there's a scorer everyone trusts.

| Phase | What | Gate to the next phase |
|---|---|---|
| 0 · Prototype | This repo: ternary model, seed lineages, commit-reveal tests, quorum verification; cheating miner and faulty computor caught. The full market is simulated step by step in [qgraft-sim](https://github.com/0racl-lab/qgraft-sim) | Met: protocol loop works end to end |
| 1 · Spec, generators, first model | Integer-only reference kernels, tokenizer and decoding spec, conformance tests; the first QPI generators (procedures, fixes, core facts) built on `contract-verify` and core-lite's real QPI and test harness; licence clearance for the Qubic corpus; train the 125M model. Cross-machine determinism is being tested through the [Network Guardians pilot](guardians-pilot/README.md) | Bit-identical outputs across 3 CPU types and every runtime the network uses: Linux and Docker for Lite-node sidecars, and a bare-metal UEFI build if computors re-check inside Core |
| 2 · Testnet market | Contract and node software on a local testnet (for example the [all-in-one Qubic dev kit](https://github.com/double-k-3033/aio-qubic-dev-kit)): escrow, assignment, spot-checks, slashing, Oracle Machine snapshots; measure the fee reserve over busy epochs; red-team cheating attempts | Every planted cheat caught; zero determinism faults; the fee reserve sustainable |
| 3 · Mainnet v1 | Deploy the contract via IPO; CCF-funded 500M specialist; the QPI coding assistant and the proposal reviewer for computors; fees and bonds set by vote | Computor vote (451 of 676) on base model and parameters |
| 4 · Evolution live | Staked test providers, lineages for coding, review and docs, router, evolver royalties; the audit helper with a community bug-pattern library; Aigarth/Neuraxon base-growing as a research track | Ongoing |

No dates are set yet; each phase starts only when the gate before it is met. A general-purpose chat model is not on the roadmap.

## Risks and open questions

The hardest problems are privacy (re-running answers to check them means checkers see the prompts) and the size of the market. The privacy tiers above are the planned answer to the first; ecosystem funding is the answer to the second.

| Risk | Impact | Mitigation |
|---|---|---|
| Prompts visible to checkers | Unreleased contracts and undisclosed bugs can't use the Public tier | Confidential, Private and Local tiers |
| Evolution improves the model slowly | Weak story for miners | Prototype shows a few points per thousand mutations; move to proper evolution strategies, keep gradients for pretraining |
| Hidden-test capture or leaks | Model steered or overfit | Multiple staked providers, single-use tests, open challenges |
| Non-determinism slips into the stack | Verification breaks | One reference implementation, integer-only path, conformance tests in CI |
| Legal exposure of node operators | Operators leave | Approved hashes only, verified safety filter, category opt-out |
| Base model quality below expectations | Few paying users | The narrow QPI domain is where a small model has the best chance; structured, checkable answers first |
| Small market | Fees too low to pay nodes and computors well | Fund as ecosystem infrastructure (CCF) at first; nodes host it on machines they already run |
| Licence of Qubic code | The model inherits Qubic's licence conditions | The Anti-Military License permits training; release the weights with the same anti-military terms and record every source's licence in the manifest |
| Execution fees and state size | The contract's fee reserve runs dry, it goes dormant, and escrow and bonds are stuck | Smaller state, small burned fees on keeper calls, an `END_EPOCH` safety valve; see the [execution fee review](docs/execution-fees-review.md) |
| Small Qubic corpus | The model learns little Qubic from it | General code pretraining for programming skill; generators supply endless QPI practice; evolution specialises further |

**Open questions**

- [ ] Should computors serve inference, or only a separate staked node set? This plan assumes a separate set.
- [ ] What bond size and base check rate make cheating unprofitable at real fee levels?
- [ ] Which test-suite providers are trusted enough to seed the first epochs?
- [ ] Can the inference contract use Oracle Machine or Outsourced Computation plumbing directly, or does it need its own node type in core?
- [ ] Is Computor Controlled Fund funding realistic for the 500M training run, or does it need a separate raise?
- [ ] Will the core team endorse training on qubic/core code and docs? The licence permits it; an endorsement matters politically.
- [ ] Which bug patterns go into the first contract-review generator, and who curates them?

---

## Phase 0: the prototype

A laptop-sized prototype of **Aigarth-style evolution on top of a home-grown ternary language model**, run as a mock Qubic useful-proof-of-work protocol. Pure Python + numpy. No GPU, no torch, and no outside model weights or code: everything here, from training to integer inference, is written from scratch.

```
python3 run_demo.py --quick   # ~2 min smoke test
python3 run_demo.py           # full run, ~10 min on 2 cores
```

### What it does

1. **Pretrain a base model with gradients (off-chain).** A tiny window-MLP language model with ternary {-1, 0, +1} weights (absmean ternary quantisation and the straight-through estimator, both published, open techniques). It learns character-level arithmetic: given `23+45=` it generates `068`. Its training mix is 95% addition, 5% subtraction, so it ends up good at `+` and weak at `-`.
2. **Freeze it and publish its hash.**
3. **Evolve species on top of it**, once per epoch:
   - **Genome = base hash + a lineage of 64-bit seeds.** Each seed expands deterministically into 1-4 trit flips. An organism that differs from the base in hundreds of weights is a few hundred bytes on-chain.
   - **Miners** hill-climb from the current champion on a public practice set and submit `(seeds, claimed score)`.
   - **Commit-reveal hidden tests.** Computors commit to `sha256(secret)` before mining and reveal afterwards. The hidden test set is generated from the secret.
   - **Verification by recomputation.** Each of 5 computors rebuilds every submission from base + seeds and re-scores it. Inference is pure integer maths, so honest computors get bit-identical output hashes. A 4/5 quorum must agree (Qubic uses 451/676).
   - **Selection.** The verified submission with the best hidden-test score wins, but only if it beats the champion on the same hidden set and hasn't forgotten its guard skill.
   - A **dishonest miner** (inflated claims) and a **faulty computor** (wrong results) are included to show both get caught.
4. **Report**: before/after accuracy on fresh data, weights changed, bytes on-chain, a determinism check, and a mini router that sends each prompt to the right species.

### Results of the full run (6 epochs)

| | Addition | Subtraction | Weights changed | On-chain size |
|---|---|---|---|---|
| Base model | 92.8% | 33.8% | - | base hash only |
| `subtractor` lineage | 92.2% | 36.9% | 162 | 77 seeds = 616 bytes |
| `adder` lineage | 93.5% | 33.8% | 56 | 24 seeds = 192 bytes |

Accuracy is measured on 2,000 fresh problems per operation that nobody optimised against. The cheating miner was rejected in all 6 epochs, the faulty computor was outvoted every time, and rebuilds from base + seeds were bit-identical.

### Files

| File | What it is |
|---|---|
| `ternary_lm.py` | Ternary model: float STE training, integer-only deterministic inference, generation |
| `evolve.py` | Seed-encoded trit-flip mutations, lineage rebuild, species, miner hill-climbing |
| `qubic_sim.py` | One epoch of the protocol: commit, mine, reveal, quorum verify, select |
| `run_demo.py` | The whole pipeline end to end |
| `contracts/QGraft.h` | QPI smart contract sketch of the inference marketplace |
| `contracts/test/` | Mock QPI header and a compile-check script for the contract |
| `ledger.json` | Written by each run: everything that would go on-chain, epoch by epoch |
| `demo_output.txt` | Console log of the last full run |

### What I learned building it

- **The protocol side works cleanly.** Determinism, seed genomes, commit-reveal and quorum verification are cheap and robust. Cheating is trivially caught because anyone can recompute.
- **The learning side is the bottleneck.** Random trit flips *nudge* a pretrained model; they don't teach it a new skill quickly. Fresh-data gains are a few percentage points over thousands of mutations.
- **Overfitting is the main trap.** A first version with a small (600-problem) practice set and exact-match fitness improved practice scores from 37% to 44% while fresh-data accuracy didn't move. Larger practice sets, teacher-forced token accuracy (a smoother fitness), and small mutations (≤4 flips) fixed that. This is exactly why hidden commit-reveal tests matter in the real thing.
- **Gradients for pretraining, evolution for adaptation** is the realistic split. A more sample-efficient next step would be proper evolution strategies (many seeded perturbations combined into one update, all integer), instead of (1+1) hill-climbing.

### Simplifications vs. a real Qubic deployment

- Window MLP instead of a transformer (same protocol, shorter integer inference path).
- One process simulates every miner and computor; "epochs" take seconds instead of a week.
- The router is hard-coded by operator symbol. In the full idea it would also be evolved.
- Practice and hidden sets are synthetic arithmetic. Real ones come from QPI task generators (procedures, fixes, reviews, docs answers). [qgraft-sim](https://github.com/0racl-lab/qgraft-sim) has taken the first step: its evolution step evolves a QPI skill (`div` and `mod`, where a zero divisor gives 0), with every expected answer produced by compiling and running QPI's `div` and `mod`, not by Python.

## Author

Concept and design by **[0racl-lab](https://github.com/0racl-lab)**, December 2026.

## License

Copyright (c) 2026 0racl-lab.

QGraft is dual-licensed under either of

- MIT License ([LICENSE-MIT](LICENSE-MIT))
- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))

at your option. Any contribution you submit is dual-licensed the same way, unless you state otherwise.
