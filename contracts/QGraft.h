using namespace QPI;

// ============================================================================================
// QGraft: verifiable AI inference marketplace (contract sketch, v8)
// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 0racl-lab
//
// STATUS: design sketch. Not compiled against qubic/core, not reviewed, not deployed.
// It follows the conventions of qubic/core contracts and of FeedRegistry.h in
// 0racl-lab/qubic-oracle-designs. Two PROPOSED oracle interfaces are optional upgrades:
//   - OI::ContentRead  (read a file by SHA-256: size / byte range / JSON field, max 64 MiB)
//   - OI::HttpRead     (one value from an approved web API, pinned to a timestamp)
// Both start switched OFF and are turned on by shareholder vote (variables 17 and 18) once the
// oracles are live. Until then computors check model availability (ReportShard) and users put
// any outside data into the prompt. If qubic/core doesn't define these OI types at deployment
// time, remove the code marked "optional oracle" plus NotifyContentRead / NotifyHttpRead and
// their registrations; nothing else depends on them.
//
// v7 CHANGES (table exhaustion)
//   Rings never overwrite live entries: checks, samples, sessions, requests and votes look up to
//   32 slots ahead for a free one. A check or sample that finds none is skipped and counted
//   (checksSkipped, samplesSkipped); a session, request or vote gets ERR_FULL.
//   Rings sized for traffic: 16,384 checks, samples and sessions; 4,096 votes.
//   Slots are reused: a node that has exited and been paid becomes GONE and its slot, key and
//   host counts are freed; a withdrawn model proposal frees its slot.
//   Exhaustion costs QU: WithdrawProposal burns 10% of the deposit; a verified submission that
//   didn't beat the champion has 25% of its deposit burned.
//
// v8.1 (first compile against core-lite's real QPI, via QRig's DevKit template)
//   Models have at most 16 shards (32 shard hashes made ProposeModel_input 1,152 bytes; transactions
//   carry 1,024). Receipt proofs have depth 16 (QPI arrays need a power-of-two size; 24 failed).
//   GetInfo's types are public. A comment between "}" and "else" hung contract-verify; moved.
//
// v8 CHANGES (execution fees; see docs/execution-fees-review.md)
//   Qubic charges a contract for re-digesting its state on every tick it changes, so state shrank
//   from about 11 MB to about 4 MB: 8,192 sessions, 4,096 checks and samples, 1,024 votes,
//   512 one-off requests. Per-node caps now bound the rings instead of sheer size: a node with
//   4 unrevealed samples or 4 open checks can't settle (ERR_BUSY) or take new work until they
//   resolve, so no node can flood a ring, and nothing is skipped to make room.
//   Keeper calls (ExpireRequest, ExpireSample, FinalizeSession, ReassignPeer) pay keeperFee
//   (100 QU, variable 19), burned to refill the execution fee reserve.
//   RequestInference and OpenSession advance their id counters only on success.
//   Safety valve: END_EPOCH runs even when the reserve is empty, so when the reserve is low it
//   finalizes sessions and refunds overdue requests, and escrow can't be stranded.
//   GetInfo reports the fee reserve and keeper fee.
//
// v6 CHANGES
//   Sampled shard checks: instead of every computor downloading a whole model to vote, each
//   computor is assigned one shard per epoch (GetShardAssignment) and reports it (ReportShard).
//   END_EPOCH tallies the reports: a VERIFYING model becomes a CANDIDATE when every shard is
//   confirmed; an ACTIVE model with a missing shard gets a failed check. At most 64 MiB per
//   computor per epoch, and the reports count as paid attestations.
//
// v5 CHANGES
//   Oracles optional: ContentRead and HttpRead are off by default and switched on by vote.
//   AttestShards (replaced by sampled ReportShard in v6): computors confirm shards (model activation and
//   per-epoch re-checks) while ContentRead is off.
//
// v4 CHANGES (found by the stepped simulation, github.com/0racl-lab/qgraft-sim)
//   F1  BEGIN_EPOCH's ContentRead re-check is paid from the dividend/verifier pools, never from
//       escrow or bonds; skipped if the pools can't cover it
//   F2  a node is suspended only below half of minBond, not by its first small penalty
//   F3  a lying peer's slash has the same floor as a wrong server's
//   F4  CastVote replaces the weakest candidate when all 4 slots are full, so junk votes
//       raced in first can't lock honest votes out
//   F5  OpenSession takes excludeNode (e.g. the node a user just failed over from)
//   F6  a suspended node can exit and recover the rest of its bond
//   F7  AttestEvolution votes are keyed by epoch + submissionId (ids restart each epoch)
//   F9  WithdrawProposal returns the deposit of a model that never went live
//   F10 ExitNode returns the bond to the operator that paid it, not to the node's hot key
//   R1  default maxSessions per node lowered from 16 to 6
//   R3  ReassignPeer: a silent peer pays minFee and one more peer is tried before computors
//   Open: F8 (computors earn <1 QU per attestation at current fee levels) is an economics
//   question, not a code fix.
//
// WHAT LIVES HERE (on-chain)              WHAT DOES NOT (off-chain)
//   approved models (shard hashes, spec)    model weights (fetched by hash, ContentRead-checked)
//   evolved lineages (seed lists)           prompts and answers (only their hashes are stored)
//   which node hosts which model, at what   the inference itself (bonded nodes)
//   price; escrow, fee split, slashing      evolution search (miners)
//   computor and peer attestations
//
// MARKETPLACE
//   - Many models can be ACTIVE at once (the home-grown model, certified integer ports of
//     BitNet or Bonsai, ...). Each is approved by shareholder vote and must come with an
//     integer reference engine (specHash) so answers can be re-run bit for bit.
//   - Nodes choose which models they host and set their own ask per 1,000 output tokens.
//   - A request names a model (and optionally a lineage of that model), a token limit and a
//     maximum price. A node is picked at random among hosts of that model asking no more than
//     the maximum. The requester pays the node's ask for the tokens actually produced; the
//     rest of the escrow is refunded.
//   - Each model can carry a creator royalty (up to 10% of each fee).
//
// SESSIONS (the scalable path for ongoing work, such as a coding session)
//   - OpenSession: one transaction locks a budget and assigns one host at random (among hosts
//     of the model, at or below the user's price, with a free session slot).
//   - Queries and answers then go directly between user and host, off-chain. After each answer
//     the user signs a receipt state: receipt count, cumulative tokens and a Merkle root over
//     every receipt (input hash, output commitment, tokens). Nothing touches the chain.
//   - SettleBatch: the host periodically submits the latest signed state; the contract checks
//     the user's signature, pays the new tokens, and samples receipts from the batch.
//   - RevealReceipt: the host reveals each sampled receipt with a Merkle proof; it then goes to
//     a peer check like any other answer. A host that can't reveal is slashed.
//   - Close/FinalizeSession: unused budget is refunded after a short grace period.
//   On-chain load grows with sessions and batches, not with the number of queries.
//
// OPERATORS
//   - An operator registers once (with a bond) and adds nodes under it. Peer checks always use
//     a node from a DIFFERENT operator, and no operator is assigned more than a set share of
//     open sessions while other operators have room. One operator running many nodes can't
//     check its own work or dominate assignment.
//   - Limit: the chain can't prove two operator records are different people. The operator
//     bond makes splitting into many fake operators costly; off-chain signals (Guardians'
//     duplicate-IP checks) help further.
//
// CHECKING
//   - A random sample of answers is re-run. First by a PEER: another node hosting the same
//     model, picked at random. Agreement settles it and pays the peer. A mismatch goes to a
//     computor quorum of 451, which slashes whoever was wrong. A silent peer pays minFee and is
//     replaced once (ReassignPeer) before computors step in. A peer that catches a cheat earns
//     half of the slash.
//   - The committed output covers the answer AND its token count, so billing is checked too.
//
// EVOLUTION (per lineage, per epoch)
//   computors commit to hidden tests -> miners submit seed extensions -> reveal ->
//   computors attest each submission's score AND the champion's score on the same tests ->
//   END_EPOCH grafts the best verified submission that beats the champion.
//
// FEES (illustrative, shareholder-adjustable): node 60%, verifiers 10%, lineage royalty 10%,
// model creator 0-10% (set per model), burn = the rest. Oracle fees are paid on top by the
// requester and destroyed by QUERY_ORACLE. IPO proceeds are burned too.
// ============================================================================================

constexpr uint64 QGRAFT_CONTRACT_ASSET_NAME = 92660720355153;   // "QGRAFT"
constexpr uint32 QGRAFT_PROPOSAL_SLOTS = 16;
constexpr uint32 QGRAFT_QUORUM = 451;
constexpr uint32 QGRAFT_COMPUTORS = 676;

constexpr uint64 QGRAFT_MAX_MODELS = 16;
constexpr uint64 QGRAFT_MAX_SHARDS = 16;           // 16 x 64 MiB = 1 GiB per model (32 hashes broke MAX_INPUT_SIZE)
constexpr uint64 QGRAFT_SHARD_MAX_SIZE = 67108864; // ContentRead MAX_FILE_SIZE
constexpr uint64 QGRAFT_MAX_LINEAGES = 16;
constexpr uint64 QGRAFT_NO_LINEAGE = 255;          // "base model only"
constexpr uint64 QGRAFT_MAX_SEEDS = 512;           // per lineage
constexpr uint64 QGRAFT_MAX_SUBMIT_SEEDS = 32;     // per submission
constexpr uint64 QGRAFT_MAX_SUBMISSIONS = 256;     // per epoch
constexpr uint64 QGRAFT_MAX_NODES = 1024;
constexpr uint64 QGRAFT_MAX_REQUESTS = 512;        // ring; the one-off path (sessions carry the load)
constexpr uint64 QGRAFT_MAX_VOTES = 1024;          // ring of quorum votes; live ones are never overwritten
constexpr uint64 QGRAFT_VOTE_CANDIDATES = 4;
constexpr uint64 QGRAFT_NONE = 0xFFFFFFFFFFFFFFFFULL;

constexpr uint32 QGRAFT_ORACLE_TIMEOUT_MS = 60000;
constexpr uint32 QGRAFT_ANSWER_DEADLINE_TICKS = 30;
constexpr uint32 QGRAFT_PEER_WINDOW_TICKS = 60;
constexpr uint32 QGRAFT_CHECK_WINDOW_TICKS = 600;
constexpr uint32 QGRAFT_REVEAL_WINDOW_TICKS = 120;
constexpr uint32 QGRAFT_SESSION_GRACE_TICKS = 120;
constexpr uint32 QGRAFT_MAX_SESSION_TICKS = 200000;  // roughly days, depending on tick time

constexpr uint64 QGRAFT_MAX_SESSIONS = 8192;         // ring; open sessions are never overwritten (max 1,024 nodes x 6)
constexpr uint64 QGRAFT_MAX_CHECKS = 4096;           // ring; open checks are never overwritten (max 1,024 nodes x 4)
constexpr uint64 QGRAFT_MAX_SAMPLES = 4096;          // ring; unrevealed samples are never overwritten (max 1,024 nodes x 4)
constexpr uint32 QGRAFT_MAX_OPEN_SAMPLES_PER_NODE = 4;   // unrevealed samples a node may have before it must reveal
constexpr uint32 QGRAFT_MAX_OPEN_CHECKS_PER_NODE = 4;    // open checks against a node before it must wait
constexpr sint64 QGRAFT_LOW_RESERVE = 50000000;      // TODO(review): calibrate on testnet; below this END_EPOCH runs the safety valve
constexpr uint64 QGRAFT_RING_PROBE = 32;             // how far a new entry looks ahead for a free slot
constexpr sint64 QGRAFT_WITHDRAW_BURN_BPS = 1000;    // 10% of a withdrawn model deposit is burned
constexpr sint64 QGRAFT_NO_GAIN_BURN_BPS = 2500;     // 25% of a submission deposit burned if it didn't beat the champion
constexpr uint64 QGRAFT_MAX_SAMPLES_PER_BATCH = 4;
constexpr uint32 QGRAFT_MERKLE_DEPTH = 16;           // up to 65,536 receipts per session; QPI arrays need 2^N
constexpr uint32 QGRAFT_DEFAULT_MAX_SESSIONS_PER_NODE = 6;     // ~1.5x a 4-slot CPU node; set from a benchmark via SetCapacity
constexpr uint64 QGRAFT_MAX_OPERATORS = 512;

constexpr sint64 QGRAFT_MAX_CREATOR_BPS = 1000;          // creator royalty cap: 10%

// defaults (shareholder-adjustable)
constexpr sint64 QGRAFT_DEFAULT_MIN_ASK = 1;             // QU per 1,000 output tokens, floor
constexpr sint64 QGRAFT_DEFAULT_MIN_FEE = 1000;          // per request
constexpr sint64 QGRAFT_DEFAULT_MIN_BOND = 100000000;
constexpr sint64 QGRAFT_DEFAULT_SUBMIT_DEPOSIT = 1000000;
constexpr sint64 QGRAFT_DEFAULT_MODEL_DEPOSIT = 1000000000;
constexpr sint64 QGRAFT_DEFAULT_NODE_BPS = 6000;
constexpr sint64 QGRAFT_DEFAULT_VERIFIER_BPS = 1000;
constexpr sint64 QGRAFT_DEFAULT_ROYALTY_BPS = 1000;
constexpr sint64 QGRAFT_DEFAULT_SHAREHOLDER_BPS = 0;     // share of the burn part
constexpr sint64 QGRAFT_DEFAULT_BASE_CHECK_BPS = 500;
constexpr sint64 QGRAFT_DEFAULT_NEW_NODE_CHECK_BPS = 5000;
constexpr sint64 QGRAFT_DEFAULT_SLASH_MULTIPLE = 50;
constexpr sint64 QGRAFT_DEFAULT_PEER_CHECK_FEE = 1000;   // paid to a peer checking a session receipt
constexpr sint64 QGRAFT_DEFAULT_OPERATOR_BOND = 100000000;
constexpr sint64 QGRAFT_DEFAULT_KEEPER_FEE = 100;           // burned on keeper calls; refills the execution fee reserve
constexpr sint64 QGRAFT_DEFAULT_MAX_OPERATOR_SHARE_BPS = 2500;  // max 25% of open sessions per operator

// proposal variables
constexpr uint64 QGRAFT_VAR_ACTIVATE_MODEL = 1;    // value = modelId
constexpr uint64 QGRAFT_VAR_RETIRE_MODEL = 2;      // value = modelId
constexpr uint64 QGRAFT_VAR_OPEN_LINEAGE = 3;      // value = lineageId + 256 * modelId
constexpr uint64 QGRAFT_VAR_CLOSE_LINEAGE = 4;     // value = lineageId
constexpr uint64 QGRAFT_VAR_MIN_ASK = 5;
constexpr uint64 QGRAFT_VAR_MIN_FEE = 6;
constexpr uint64 QGRAFT_VAR_MIN_BOND = 7;
constexpr uint64 QGRAFT_VAR_NODE_BPS = 8;
constexpr uint64 QGRAFT_VAR_VERIFIER_BPS = 9;
constexpr uint64 QGRAFT_VAR_ROYALTY_BPS = 10;
constexpr uint64 QGRAFT_VAR_SHAREHOLDER_BPS = 11;
constexpr uint64 QGRAFT_VAR_BASE_CHECK_BPS = 12;
constexpr uint64 QGRAFT_VAR_SLASH_MULTIPLE = 13;
constexpr uint64 QGRAFT_VAR_PEER_CHECK_FEE = 14;
constexpr uint64 QGRAFT_VAR_MAX_OPERATOR_SHARE_BPS = 15;
constexpr uint64 QGRAFT_VAR_OPERATOR_BOND = 16;
constexpr uint64 QGRAFT_VAR_CONTENTREAD = 17;      // value 1 = use the ContentRead oracle, 0 = computor votes
constexpr uint64 QGRAFT_VAR_HTTPREAD = 18;         // value 1 = allow HttpRead snapshots on requests
constexpr uint64 QGRAFT_VAR_KEEPER_FEE = 19;       // QU burned per keeper call

// licences accepted for commercial hosting
constexpr uint8 QGRAFT_LICENCE_MIT = 1;
constexpr uint8 QGRAFT_LICENCE_APACHE2 = 2;
constexpr uint8 QGRAFT_LICENCE_OTHER_APPROVED = 3; // named in the proposal, reviewed by vote

// statuses
constexpr uint32 QGRAFT_MODEL_VERIFYING = 1;
constexpr uint32 QGRAFT_MODEL_CANDIDATE = 2;
constexpr uint32 QGRAFT_MODEL_ACTIVE = 3;
constexpr uint32 QGRAFT_MODEL_RETIRED = 4;

constexpr uint32 QGRAFT_NODE_ACTIVE = 1;
constexpr uint32 QGRAFT_NODE_EXITING = 2;
constexpr uint32 QGRAFT_NODE_SUSPENDED = 3;
constexpr uint32 QGRAFT_NODE_GONE = 4;              // exited and paid out: the slot can be reused

constexpr uint32 QGRAFT_REQ_AWAITING_DATA = 1;
constexpr uint32 QGRAFT_REQ_ASSIGNED = 2;
constexpr uint32 QGRAFT_REQ_SETTLED = 3;
constexpr uint32 QGRAFT_REQ_REFUNDED = 4;

constexpr uint32 QGRAFT_SESSION_OPEN = 1;
constexpr uint32 QGRAFT_SESSION_CLOSING = 2;
constexpr uint32 QGRAFT_SESSION_CLOSED = 3;

constexpr uint32 QGRAFT_SAMPLE_AWAITING = 1;      // host must reveal the receipt
constexpr uint32 QGRAFT_SAMPLE_REVEALED = 2;
constexpr uint32 QGRAFT_SAMPLE_EXPIRED = 3;       // not revealed in time: host slashed

constexpr uint32 QGRAFT_CHECK_PEER = 1;           // waiting for the peer
constexpr uint32 QGRAFT_CHECK_COMPUTORS = 2;      // no peer, or peer silent: computors decide
constexpr uint32 QGRAFT_CHECK_DISPUTED = 3;       // peer disagreed: computors decide
constexpr uint32 QGRAFT_CHECK_VERIFIED = 4;
constexpr uint32 QGRAFT_CHECK_SLASHED = 5;

constexpr uint32 QGRAFT_SUB_OPEN = 1;
constexpr uint32 QGRAFT_SUB_VERIFIED = 2;
constexpr uint32 QGRAFT_SUB_REJECTED = 3;
constexpr uint32 QGRAFT_SUB_GRAFTED = 4;

constexpr uint64 QGRAFT_VOTE_CHECK = 1;
constexpr uint64 QGRAFT_VOTE_TEST_COMMIT = 2;
constexpr uint64 QGRAFT_VOTE_EVOLUTION = 3;
constexpr uint64 QGRAFT_VOTE_CHAMPION = 4;
constexpr uint64 QGRAFT_VOTE_SHARDS = 5;            // computors: "every shard downloads and matches its hash"

// return codes
constexpr uint32 QGRAFT_OK = 0;
constexpr uint32 QGRAFT_ERR_PAYMENT = 1;
constexpr uint32 QGRAFT_ERR_BAD_INPUT = 2;
constexpr uint32 QGRAFT_ERR_NOT_FOUND = 3;
constexpr uint32 QGRAFT_ERR_NOT_ALLOWED = 4;
constexpr uint32 QGRAFT_ERR_FULL = 5;
constexpr uint32 QGRAFT_ERR_NO_MODEL = 6;
constexpr uint32 QGRAFT_ERR_NO_HOSTS = 7;
constexpr uint32 QGRAFT_ERR_ORACLE_REFUSED = 8;
constexpr uint32 QGRAFT_ERR_WRONG_STATE = 9;
constexpr uint32 QGRAFT_ERR_NOT_COMPUTOR = 10;
constexpr uint32 QGRAFT_ERR_ALREADY_VOTED = 11;
constexpr uint32 QGRAFT_ERR_TOO_LATE = 12;
constexpr uint32 QGRAFT_ERR_BAD_REVEAL = 13;
constexpr uint32 QGRAFT_ERR_BAD_SIGNATURE = 14;
constexpr uint32 QGRAFT_ERR_BAD_PROOF = 15;
constexpr uint32 QGRAFT_ERR_BUSY = 16;            // node has too many unrevealed samples or open checks

struct QGRAFT2
{
};

struct QGRAFT : public ContractBase
{
public:
    DEFINE_SHAREHOLDER_PROPOSAL_TYPES(QGRAFT_PROPOSAL_SLOTS, QGRAFT_CONTRACT_ASSET_NAME);

    // ------------------------------------------------------------------------ data

    // An approved model. Weights are split into shards of at most 64 MiB (ContentRead's
    // limit); nodes download them by hash and accept only matching bytes. specHash pins the
    // certified integer reference engine (tokenizer, kernels, decoding) that makes answers
    // bit-identical everywhere. Only models with such an engine can be verified.
    struct Model
    {
        Array<id, QGRAFT_MAX_SHARDS> shardSha256;
        id specHash;
        id licenceTextHash;                         // full licence text, readable via ContentRead
        id creator;                                 // receives the creator royalty
        id proposer;
        sint64 deposit;
        uint64 shortName;                           // up to 8 ASCII chars, e.g. "QGRAFT1", "BONSAI8"
        uint64 shardCount;
        uint64 shardsVerified;                      // bit i = shard i confirmed retrievable
        uint64 hostCount;                           // active nodes currently hosting it
        sint64 creatorBps;                          // creator royalty, <= QGRAFT_MAX_CREATOR_BPS
        uint32 status;
        uint16 proposedEpoch;
        uint8 licence;
        uint8 failedChecks;                         // consecutive availability checks missed
    };

    struct Lineage
    {
        Array<uint64, QGRAFT_MAX_SEEDS> seeds;
        Array<id, QGRAFT_MAX_SEEDS> seedAuthor;
        uint64 seedCount;
        uint64 modelId;                             // seeds only apply to this base model
        uint64 championScore;                       // attested THIS epoch on this epoch's hidden tests
        id testCommit;
        sint64 royaltyPool;
        uint64 requestsServed;
        uint16 championScoreEpoch;
        uint8 open;
        uint8 revealed;
        uint32 reserved;
    };

    // An operator: one person or organisation running one or more nodes.
    struct Operator
    {
        id key;                                     // the operator's own identity
        sint64 bond;
        uint64 alias;                               // up to 8 ASCII chars, display only
        uint32 nodes;
        uint32 openSessions;
        uint16 registeredEpoch;
        uint16 reserved;
        uint32 reserved2;
    };

    struct Node
    {
        Array<sint64, QGRAFT_MAX_MODELS> ask;       // QU per 1,000 output tokens; 0 = not hosting
        id owner;
        sint64 bond;
        sint64 checkBps;
        sint64 peerEarnings;
        uint64 served;
        uint64 passed;
        uint64 failed;
        uint64 peerChecks;
        uint32 status;
        uint32 exitTick;
        uint32 maxSessions;                         // concurrent sessions this node accepts
        uint32 openSessions;
        uint64 operatorIndex;                       // which operator runs this node
        uint32 openSamples;                         // unrevealed samples (v8 cap: 4)
        uint32 openChecks;                          // open checks against this node (v8 cap: 4)
    };

    struct Request
    {
        uint64 requestId;                           // 0 = empty slot
        id requester;
        id promptHash;
        id inputHash;                               // K12 of everything the answer depends on
        id outputCommit;                            // K12(outputHash, outputTokens), committed by the node
        id oracleReplyHash;
        sint64 escrow;                              // still held for this request
        sint64 maxPrice;                            // per 1,000 output tokens
        sint64 ask;                                 // assigned node's ask
        sint64 charged;                             // what the requester paid in the end
        sint64 oracleQueryId;
        uint64 modelId;
        uint64 lineageId;
        uint64 lineageSeedCount;
        uint64 maxTokens;
        uint64 outputTokens;
        uint64 nodeIndex;
        uint64 checkId;                             // QGRAFT_NONE unless sampled
        uint32 status;
        uint32 deadlineTick;
    };

    // A session: one host, one budget, many off-chain queries settled in batches.
    struct Session
    {
        uint64 sessionId;                           // 0 = empty slot
        id user;
        id receiptRoot;                             // root of the latest settled receipt state
        sint64 budget;
        sint64 paid;
        sint64 ask;                                 // host's ask, fixed when the session opened
        uint64 modelId;
        uint64 lineageId;
        uint64 lineageSeedCount;
        uint64 nodeIndex;
        uint64 receiptsSettled;
        uint64 tokensSettled;
        uint32 status;
        uint32 openTick;
        uint32 expiresTick;
        uint32 finalizeTick;
    };

    // A receipt picked for checking from a settled batch; the host must reveal it.
    struct Sample
    {
        uint64 sampleId;
        uint64 sessionId;
        uint64 receiptIndex;
        id receiptRoot;
        uint64 checkId;
        uint64 nodeIndex;                           // the host that must reveal it
        uint32 status;
        uint32 revealBy;
    };

    // One answer under check, from a single request or a session receipt.
    struct Check
    {
        uint64 checkId;
        id inputHash;
        id outputCommit;                            // what the server committed
        id peerCommit;                              // what the peer reported, if it disagreed
        id payer;                                   // refunded if the server was wrong
        sint64 charged;
        sint64 checkReward;                         // held for the peer
        uint64 modelId;
        uint64 serverIndex;
        uint64 checkerIndex;
        uint64 requestId;
        uint64 sessionId;
        uint64 receiptIndex;
        uint32 status;
        uint32 deadlineTick;
        uint32 peerTries;                           // peers picked so far (a silent peer gets one replacement)
    };

    struct Submission
    {
        Array<uint64, QGRAFT_MAX_SUBMIT_SEEDS> seeds;
        id miner;
        sint64 deposit;
        uint64 lineageId;
        uint64 baseSeedCount;
        uint64 seedCount;
        uint64 claimedPracticeScore;
        uint64 hiddenScore;
        uint32 status;
        uint16 epoch;
        uint8 guardOk;
        uint8 reserved;                             // 1 = verified but didn't beat the champion
    };

    struct Vote
    {
        id subject;
        Array<id, QGRAFT_VOTE_CANDIDATES> values;
        Array<uint64, QGRAFT_VOTE_CANDIDATES> payloads;
        Array<uint32, QGRAFT_VOTE_CANDIDATES> counts;
        Array<uint32, QGRAFT_VOTE_CANDIDATES> firstSeen;   // voters so far when this candidate appeared
        Array<uint64, 16> voted;                    // bitmap over 676 computor indices
        uint64 kind;
        uint64 subjectId;
        uint8 decided;
        uint8 winner;
        uint16 epoch;
        uint32 voters;                              // computors that have voted on this subject
    };

    struct VoteSubject { uint64 kind; uint64 subjectId; };
    struct OutputCommitData { id outputHash; uint64 outputTokens; };
    struct ReceiptState { uint64 sessionId; uint64 receiptCount; uint64 cumulativeTokens; id receiptRoot; };  // what the user signs
    struct ReceiptLeaf { uint64 sessionId; uint64 receiptIndex; id inputHash; id outputCommit; uint64 outputTokens; };
    struct MerklePair { id left; id right; };
    struct SampleEntropy { id digest; id salt; uint64 a; uint64 b; };

    struct InferenceInput
    {
        id promptHash;
        id modelSpecHash;
        id oracleReplyHash;
        uint64 modelId;
        uint64 lineageId;
        uint64 lineageSeedCount;
        uint64 maxTokens;
        uint64 requestId;
    };

    struct StateData
    {
        ProposalVotingT proposals;
        Array<Model, QGRAFT_MAX_MODELS> models;
        Array<Lineage, QGRAFT_MAX_LINEAGES> lineages;
        Array<Node, QGRAFT_MAX_NODES> nodes;
        Array<Request, QGRAFT_MAX_REQUESTS> requests;
        Array<Submission, QGRAFT_MAX_SUBMISSIONS> submissions;
        Array<Session, QGRAFT_MAX_SESSIONS> sessions;
        Array<Sample, QGRAFT_MAX_SAMPLES> samples;
        Array<Check, QGRAFT_MAX_CHECKS> checks;
        Array<Vote, QGRAFT_MAX_VOTES> votes;
        Array<uint32, 1024> attestCount;            // per computor index, this epoch
        HashMap<id, uint64, QGRAFT_MAX_VOTES> voteSlot;
        HashMap<sint64, uint64, QGRAFT_MAX_REQUESTS> httpQueryToRequest;
        HashMap<sint64, uint64, 1024> contentQueryToShard;               // model * 64 + shard
        HashMap<id, uint64, QGRAFT_MAX_NODES> nodeByOwner;                // node key -> index + 1
        Array<Operator, QGRAFT_MAX_OPERATORS> operators;
        HashMap<id, uint64, QGRAFT_MAX_OPERATORS> operatorByKey;          // operator key -> index + 1

        uint64 modelCount;
        uint64 activeModels;
        uint64 nodeCount;
        uint64 activeNodes;
        uint64 operatorCount;
        uint64 totalOpenSessions;
        uint64 nextRequestId;
        uint64 nextSessionId;
        uint64 nextSampleId;
        uint64 nextCheckId;
        uint64 submissionCount;
        uint64 nextVote;
        uint64 totalAttests;

        sint64 minAsk;
        sint64 minFee;
        sint64 minBond;
        sint64 submitDeposit;
        sint64 modelDeposit;
        sint64 nodeBps;
        sint64 verifierBps;
        sint64 royaltyBps;
        sint64 shareholderBps;
        sint64 baseCheckBps;
        sint64 newNodeCheckBps;
        sint64 slashMultiple;
        sint64 peerCheckFee;
        sint64 operatorBond;
        sint64 maxOperatorShareBps;
        sint64 proposalFee;
        sint64 keeperFee;
        bit contentReadEnabled;                     // off until the ContentRead oracle is live (vote 17)
        bit httpReadEnabled;                        // off until the HttpRead oracle is live (vote 18)
        // sampled shard reports this epoch (used while ContentRead is off): index = modelId * 32 + shard
        Array<uint16, 512> shardOk;
        Array<uint16, 512> shardMissing;
        Array<uint64, 16> shardReported;            // bitmap over 676 computors: reported this epoch
        uint64 checksSkipped;                       // sampled answers left unchecked because the check ring was full
        uint64 samplesSkipped;                      // receipts left unsampled because the sample ring was full

        sint64 verifierPool;
        sint64 dividendPool;
        sint64 heldEscrow;
        sint64 heldBonds;
        sint64 heldDeposits;
        sint64 totalBurned;
        sint64 totalSlashed;
    };

    // ------------------------------------------------------------------------ helpers

    struct IsComputor_input { uint32 computorIndex; id who; };
    struct IsComputor_output { bit ok; };
    PRIVATE_FUNCTION(IsComputor)
    {
        output.ok = input.computorIndex < QGRAFT_COMPUTORS && qpi.computor(input.computorIndex) == input.who;
    }

    // Record one computor's vote; report when a value reaches the quorum.
    struct CastVote_input { uint64 kind; uint64 subjectId; uint32 computorIndex; id value; uint64 payload; };
    struct CastVote_output { uint32 returnCode; bit decidedNow; id value; uint64 payload; };
    struct CastVote_locals
    {
        VoteSubject subject;
        id key;
        uint64 slot;
        Vote v;
        uint64 word;
        uint64 bitMask;
        uint32 i;
        sint32 found;
        sint32 empty;
        uint64 probe;
    };
    PRIVATE_PROCEDURE_WITH_LOCALS(CastVote)
    {
        locals.subject.kind = input.kind;
        locals.subject.subjectId = input.subjectId;
        locals.key = qpi.K12(locals.subject);
        if (!state.get().voteSlot.get(locals.key, locals.slot))
        {
            // take the next slot whose vote is decided or more than an epoch old; never evict a live vote
            for (locals.probe = 0; locals.probe < QGRAFT_RING_PROBE; locals.probe++)
            {
                locals.slot = mod<uint64>(state.get().nextVote, QGRAFT_MAX_VOTES);
                state.mut().nextVote++;
                locals.v = state.get().votes.get(locals.slot);
                if (locals.v.kind == 0 || locals.v.decided || locals.v.epoch + 1 < qpi.epoch())
                {
                    break;
                }
            }
            if (locals.probe == QGRAFT_RING_PROBE)
            {
                output.returnCode = QGRAFT_ERR_FULL;
                return;
            }
            if (locals.v.kind != 0)
            {
                state.mut().voteSlot.removeByKey(locals.v.subject);
            }
            setMemory(locals.v, 0);
            locals.v.subject = locals.key;
            locals.v.kind = input.kind;
            locals.v.subjectId = input.subjectId;
            locals.v.epoch = qpi.epoch();
            state.mut().voteSlot.set(locals.key, locals.slot);
        }
        else
        {
            locals.v = state.get().votes.get(locals.slot);
        }
        if (locals.v.decided)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.word = div<uint64>(input.computorIndex, 64ULL);
        locals.bitMask = 1ULL << mod<uint64>(input.computorIndex, 64ULL);
        if (locals.v.voted.get(locals.word) & locals.bitMask)
        {
            output.returnCode = QGRAFT_ERR_ALREADY_VOTED;
            return;
        }
        locals.v.voted.set(locals.word, locals.v.voted.get(locals.word) | locals.bitMask);

        locals.found = -1;
        locals.empty = -1;
        for (locals.i = 0; locals.i < QGRAFT_VOTE_CANDIDATES; locals.i++)
        {
            if (locals.v.counts.get(locals.i) > 0 && locals.v.values.get(locals.i) == input.value
                && locals.v.payloads.get(locals.i) == input.payload)
            {
                locals.found = locals.i;
            }
            if (locals.v.counts.get(locals.i) == 0 && locals.empty < 0)
            {
                locals.empty = locals.i;
            }
        }
        if (locals.found < 0)
        {
            if (locals.empty < 0)
            {
                // All candidate slots are taken. Replace the weakest one (fewest votes, oldest first),
                // so a few computors racing junk values in first can't lock honest votes out.
                locals.found = 0;
                for (locals.i = 1; locals.i < QGRAFT_VOTE_CANDIDATES; locals.i++)
                {
                    if (locals.v.counts.get(locals.i) < locals.v.counts.get(locals.found)
                        || (locals.v.counts.get(locals.i) == locals.v.counts.get(locals.found)
                            && locals.v.firstSeen.get(locals.i) < locals.v.firstSeen.get(locals.found)))
                    {
                        locals.found = locals.i;
                    }
                }
                locals.v.counts.set(locals.found, 0);
            }
            else
            {
                locals.found = locals.empty;
            }
            locals.v.values.set(locals.found, input.value);
            locals.v.payloads.set(locals.found, input.payload);
            locals.v.firstSeen.set(locals.found, locals.v.voters);
        }
        locals.v.voters++;
        locals.v.counts.set(locals.found, locals.v.counts.get(locals.found) + 1);
        if (locals.v.counts.get(locals.found) >= QGRAFT_QUORUM)
        {
            locals.v.decided = 1;
            locals.v.winner = (uint8)locals.found;
            output.decidedNow = true;
            output.value = input.value;
            output.payload = input.payload;
        }
        state.mut().votes.set(locals.slot, locals.v);
        state.mut().attestCount.set(input.computorIndex, state.get().attestCount.get(input.computorIndex) + 1);
        state.mut().totalAttests++;
        output.returnCode = QGRAFT_OK;
    }

    // Pick, from tick entropy, one active node hosting the model at or below maxPrice,
    // optionally excluding one node (the server, when picking a peer checker).
    // Pick, from tick entropy, one active node hosting the model at or below maxPrice.
    //   exclude          a node index to skip (the server, when picking a peer)
    //   excludeOperator  an operator to skip entirely (the server's operator, for peers)
    //   needCapacity     only nodes with a free session slot
    //   applyShareCap    skip operators already holding maxOperatorShareBps of open sessions
    struct PickNode_input { uint64 modelId; sint64 maxPrice; uint64 exclude; uint64 excludeOperator; uint64 salt; bit needCapacity; bit applyShareCap; };
    struct PickNode_output { bit ok; uint64 nodeIndex; };
    struct PickNode_locals
    {
        SampleEntropy e;
        id h;
        Node n;
        Operator op;
        uint64 eligible;
        uint64 target;
        uint64 seen;
        uint64 i;
        uint64 pass;
        bit ok;
    };
    PRIVATE_FUNCTION_WITH_LOCALS(PickNode)
    {
        // pass 0 counts eligible nodes, pass 1 walks to the randomly chosen one
        for (locals.pass = 0; locals.pass < 2; locals.pass++)
        {
            if (locals.pass == 1)
            {
                if (locals.eligible == 0)
                {
                    return;
                }
                // TODO(review): confirm the preferred QPI entropy source.
                locals.e.digest = qpi.getPrevSpectrumDigest();
                locals.e.a = input.salt;
                locals.e.b = input.modelId;
                locals.h = qpi.K12(locals.e);
                locals.target = mod<uint64>(locals.h.u64._0, locals.eligible);
            }
            for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
            {
                locals.n = state.get().nodes.get(locals.i);
                locals.ok = locals.i != input.exclude && locals.n.status == QGRAFT_NODE_ACTIVE
                    && locals.n.ask.get(input.modelId) > 0 && locals.n.ask.get(input.modelId) <= input.maxPrice
                    && locals.n.operatorIndex != input.excludeOperator
                    && (!input.needCapacity || (locals.n.openSessions < locals.n.maxSessions
                                                && locals.n.openSamples < QGRAFT_MAX_OPEN_SAMPLES_PER_NODE
                                                && locals.n.openChecks < QGRAFT_MAX_OPEN_CHECKS_PER_NODE));
                if (locals.ok && input.applyShareCap)
                {
                    locals.op = state.get().operators.get(locals.n.operatorIndex);
                    locals.ok = (sint64)locals.op.openSessions * 10000LL
                        < state.get().maxOperatorShareBps * ((sint64)state.get().totalOpenSessions + 1LL);
                }
                if (!locals.ok)
                {
                    continue;
                }
                if (locals.pass == 0)
                {
                    locals.eligible++;
                }
                else if (locals.seen == locals.target)
                {
                    output.ok = true;
                    output.nodeIndex = locals.i;
                    return;
                }
                else
                {
                    locals.seen++;
                }
            }
        }
    }

    // Slash a node's bond (capped at the bond); suspend it if it falls under the minimum.
    struct Slash_input { uint64 nodeIndex; sint64 amount; };
    struct Slash_output { sint64 slashed; };
    struct Slash_locals { Node n; };
    PRIVATE_PROCEDURE_WITH_LOCALS(Slash)
    {
        locals.n = state.get().nodes.get(input.nodeIndex);
        output.slashed = input.amount;
        if (output.slashed > locals.n.bond)
        {
            output.slashed = locals.n.bond;
        }
        locals.n.bond -= output.slashed;
        locals.n.failed++;
        locals.n.checkBps = state.get().newNodeCheckBps;
        state.mut().heldBonds -= output.slashed;
        state.mut().totalSlashed += output.slashed;
        // suspend only below half the minimum, so one small penalty doesn't take a node offline
        if (locals.n.status == QGRAFT_NODE_ACTIVE && locals.n.bond < div<sint64>(state.get().minBond, 2LL))
        {
            // suspended nodes keep their asks but are skipped by PickNode; GetModelMarket
            // counts only active hosts, so Model.hostCount is a hint, not a source of truth
            locals.n.status = QGRAFT_NODE_SUSPENDED;
            state.mut().activeNodes--;
        }
        state.mut().nodes.set(input.nodeIndex, locals.n);
    }

    // Fix the inference input and assign a host (after the optional oracle snapshot).
    // v8: a node's sample or check is resolved, so it frees one of its capped slots.
    struct ReleaseNode_input { uint64 nodeIndex; uint32 samples; uint32 checks; };
    struct ReleaseNode_output {};
    struct ReleaseNode_locals { Node n; };
    PRIVATE_PROCEDURE_WITH_LOCALS(ReleaseNode)
    {
        locals.n = state.get().nodes.get(input.nodeIndex);
        locals.n.openSamples = (locals.n.openSamples > input.samples) ? locals.n.openSamples - input.samples : 0;
        locals.n.openChecks = (locals.n.openChecks > input.checks) ? locals.n.openChecks - input.checks : 0;
        state.mut().nodes.set(input.nodeIndex, locals.n);
    }

    // v8: keeper calls pay keeperFee, burned to refill this contract's execution fee reserve.
    // Burning doesn't touch contract state, so a failed keeper call costs no state digest.
    struct TakeKeeperFee_input {};
    struct TakeKeeperFee_output { bit ok; };
    struct TakeKeeperFee_locals {};
    PRIVATE_PROCEDURE_WITH_LOCALS(TakeKeeperFee)
    {
        if (qpi.invocationReward() < state.get().keeperFee)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            output.ok = false;
            return;
        }
        if (qpi.invocationReward() > state.get().keeperFee)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - state.get().keeperFee);
        }
        if (state.get().keeperFee > 0)
        {
            qpi.burn(state.get().keeperFee);
        }
        output.ok = true;
    }

    struct Assign_input { uint64 slot; };
    struct Assign_output { bit ok; };
    struct Assign_locals
    {
        Request req;
        InferenceInput in;
        PickNode_input pickIn;
        PickNode_output pickOut;
    };
    PRIVATE_PROCEDURE_WITH_LOCALS(Assign)
    {
        locals.req = state.get().requests.get(input.slot);
        locals.pickIn.modelId = locals.req.modelId;
        locals.pickIn.maxPrice = locals.req.maxPrice;
        locals.pickIn.exclude = QGRAFT_NONE;
        locals.pickIn.salt = locals.req.requestId;
        locals.pickIn.excludeOperator = QGRAFT_NONE;
        locals.pickIn.needCapacity = false;
        locals.pickIn.applyShareCap = false;
        CALL(PickNode, locals.pickIn, locals.pickOut);
        if (!locals.pickOut.ok)
        {
            // no host at that price any more: refund in full
            locals.req.status = QGRAFT_REQ_REFUNDED;
            state.mut().heldEscrow -= locals.req.escrow;
            qpi.transfer(locals.req.requester, locals.req.escrow);
            locals.req.escrow = 0;
            state.mut().requests.set(input.slot, locals.req);
            return;
        }
        locals.in.promptHash = locals.req.promptHash;
        locals.in.modelSpecHash = state.get().models.get(locals.req.modelId).specHash;
        locals.in.oracleReplyHash = locals.req.oracleReplyHash;
        locals.in.modelId = locals.req.modelId;
        locals.in.lineageId = locals.req.lineageId;
        locals.in.lineageSeedCount = locals.req.lineageSeedCount;
        locals.in.maxTokens = locals.req.maxTokens;
        locals.in.requestId = locals.req.requestId;
        locals.req.inputHash = qpi.K12(locals.in);
        locals.req.nodeIndex = locals.pickOut.nodeIndex;
        locals.req.ask = state.get().nodes.get(locals.pickOut.nodeIndex).ask.get(locals.req.modelId);
        locals.req.status = QGRAFT_REQ_ASSIGNED;
        locals.req.deadlineTick = qpi.tick() + QGRAFT_ANSWER_DEADLINE_TICKS;
        state.mut().requests.set(input.slot, locals.req);
        output.ok = true;
    }

    // ------------------------------------------------------------------------ read-only

public:
    // read-only functions: their input and output types must be public for wallets, tools and core tests
    struct GetInfo_input {};
    struct GetInfo_output
    {
        uint64 modelCount;
        uint64 activeModels;
        uint64 activeNodes;
        uint64 nextRequestId;
        sint64 minAsk;
        sint64 minFee;
        sint64 minBond;
        sint64 nodeBps;
        sint64 verifierBps;
        sint64 royaltyBps;
        sint64 baseCheckBps;
        sint64 slashMultiple;
        sint64 totalBurned;
        sint64 totalSlashed;
        sint64 feeReserve;                          // this contract's execution fee reserve
        sint64 keeperFee;
    };
    PUBLIC_FUNCTION(GetInfo)
    {
        // qpi.queryFeeReserve and SELF_INDEX are available in functions: confirmed against core-lite's real QPI
        output.feeReserve = qpi.queryFeeReserve(SELF_INDEX);
        output.keeperFee = state.get().keeperFee;
        output.modelCount = state.get().modelCount;
        output.activeModels = state.get().activeModels;
        output.activeNodes = state.get().activeNodes;
        output.nextRequestId = state.get().nextRequestId;
        output.minAsk = state.get().minAsk;
        output.minFee = state.get().minFee;
        output.minBond = state.get().minBond;
        output.nodeBps = state.get().nodeBps;
        output.verifierBps = state.get().verifierBps;
        output.royaltyBps = state.get().royaltyBps;
        output.baseCheckBps = state.get().baseCheckBps;
        output.slashMultiple = state.get().slashMultiple;
        output.totalBurned = state.get().totalBurned;
        output.totalSlashed = state.get().totalSlashed;
    }

    struct GetModel_input { uint64 modelId; };
    struct GetModel_output { uint32 returnCode; Model model; };
    PUBLIC_FUNCTION(GetModel)
    {
        if (input.modelId >= state.get().modelCount)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        output.model = state.get().models.get(input.modelId);
    }

    // Price discovery for one model: how many active hosts, and their cheapest and dearest ask.
    struct GetModelMarket_input { uint64 modelId; };
    struct GetModelMarket_output { uint32 returnCode; uint32 status; uint64 hosts; sint64 minAsk; sint64 maxAsk; sint64 creatorBps; };
    struct GetModelMarket_locals { Node n; uint64 i; sint64 a; };
    PUBLIC_FUNCTION_WITH_LOCALS(GetModelMarket)
    {
        if (input.modelId >= state.get().modelCount)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        output.status = state.get().models.get(input.modelId).status;
        output.creatorBps = state.get().models.get(input.modelId).creatorBps;
        for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
        {
            locals.n = state.get().nodes.get(locals.i);
            locals.a = locals.n.ask.get(input.modelId);
            if (locals.n.status == QGRAFT_NODE_ACTIVE && locals.a > 0)
            {
                if (output.hosts == 0 || locals.a < output.minAsk)
                {
                    output.minAsk = locals.a;
                }
                if (locals.a > output.maxAsk)
                {
                    output.maxAsk = locals.a;
                }
                output.hosts++;
            }
        }
    }

    struct GetLineage_input { uint64 lineageId; };
    struct GetLineage_output { uint32 returnCode; Lineage lineage; };
    PUBLIC_FUNCTION(GetLineage)
    {
        if (input.lineageId >= QGRAFT_MAX_LINEAGES)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        output.lineage = state.get().lineages.get(input.lineageId);
    }

    struct GetRequest_input { uint64 requestId; };
    struct GetRequest_output { uint32 returnCode; Request request; };
    PUBLIC_FUNCTION(GetRequest)
    {
        output.request = state.get().requests.get(mod<uint64>(input.requestId, QGRAFT_MAX_REQUESTS));
        if (output.request.requestId != input.requestId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
        }
    }

    struct GetSession_input { uint64 sessionId; };
    struct GetSession_output { uint32 returnCode; Session session; };
    PUBLIC_FUNCTION(GetSession)
    {
        output.session = state.get().sessions.get(mod<uint64>(input.sessionId, QGRAFT_MAX_SESSIONS));
        if (output.session.sessionId != input.sessionId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
        }
    }

    // Hosts poll this for samples they must reveal; peers and computors for checks to run.
    struct GetSample_input { uint64 sampleId; };
    struct GetSample_output { uint32 returnCode; Sample sample; };
    PUBLIC_FUNCTION(GetSample)
    {
        output.sample = state.get().samples.get(mod<uint64>(input.sampleId, QGRAFT_MAX_SAMPLES));
        if (output.sample.sampleId != input.sampleId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
        }
    }

    struct GetCheck_input { uint64 checkId; };
    struct GetCheck_output { uint32 returnCode; Check check; };
    PUBLIC_FUNCTION(GetCheck)
    {
        output.check = state.get().checks.get(mod<uint64>(input.checkId, QGRAFT_MAX_CHECKS));
        if (output.check.checkId != input.checkId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
        }
    }

    struct GetOperator_input { id key; };
    struct GetOperator_output { uint32 returnCode; uint64 operatorIndex; Operator op; };
    struct GetOperator_locals { uint64 idx; };
    PUBLIC_FUNCTION_WITH_LOCALS(GetOperator)
    {
        if (!state.get().operatorByKey.get(input.key, locals.idx))
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        output.operatorIndex = locals.idx - 1;
        output.op = state.get().operators.get(locals.idx - 1);
    }

    struct GetNode_input { id owner; };
    struct GetNode_output { uint32 returnCode; uint64 nodeIndex; Node node; };
    struct GetNode_locals { uint64 idx; };
    PUBLIC_FUNCTION_WITH_LOCALS(GetNode)
    {
        if (!state.get().nodeByOwner.get(input.owner, locals.idx))
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        output.nodeIndex = locals.idx - 1;
        output.node = state.get().nodes.get(locals.idx - 1);
    }

    // ------------------------------------------------------------------------ model registry

    // Propose a model: shard hashes, its certified integer engine (specHash), licence and an
    // optional creator royalty. ContentRead confirms every shard is retrievable; a shareholder
    // vote then activates it. Any number of models can be active.
    struct ProposeModel_input
    {
        Array<id, QGRAFT_MAX_SHARDS> shardSha256;
        id specHash;
        id licenceTextHash;
        id creator;
        uint64 shortName;
        uint64 shardCount;
        sint64 creatorBps;
        uint8 licence;
    };
    struct ProposeModel_output { uint32 returnCode; uint64 modelId; };
    struct ProposeModel_locals
    {
        uint64 slot;
        Model m;
        OI::ContentRead::OracleQuery q;
        sint64 oracleFees;
        sint64 queryId;
        uint64 i;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(ProposeModel)
    {
        // reuse a freed slot (a withdrawn proposal) before taking a new one
        locals.slot = state.get().modelCount;
        for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
        {
            if (state.get().models.get(locals.i).status == 0)
            {
                locals.slot = locals.i;
                break;
            }
        }
        if (input.shardCount == 0 || input.shardCount > QGRAFT_MAX_SHARDS || locals.slot >= QGRAFT_MAX_MODELS
            || input.creatorBps < 0 || input.creatorBps > QGRAFT_MAX_CREATOR_BPS
            || input.licence < QGRAFT_LICENCE_MIT || input.licence > QGRAFT_LICENCE_OTHER_APPROVED)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else
        {
            // --- optional oracle: ContentRead (only when shareholders have switched it on) ---
            locals.oracleFees = 0;
            if (state.get().contentReadEnabled)
            {
                setMemory(locals.q, 0);
                locals.q.maxFileSize = QGRAFT_SHARD_MAX_SIZE;
                locals.q.mode = OI::ContentRead::Mode::size;
                locals.oracleFees = OI::ContentRead::getQueryFee(locals.q) * (sint64)input.shardCount;
            }
            if (qpi.invocationReward() < state.get().modelDeposit + locals.oracleFees)
            {
                output.returnCode = QGRAFT_ERR_PAYMENT;
            }
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }

        output.modelId = locals.slot;
        locals.m.shardSha256 = input.shardSha256;
        locals.m.specHash = input.specHash;
        locals.m.licenceTextHash = input.licenceTextHash;
        locals.m.creator = input.creator;
        locals.m.proposer = qpi.invocator();
        locals.m.deposit = state.get().modelDeposit;
        locals.m.shortName = input.shortName;
        locals.m.shardCount = input.shardCount;
        locals.m.creatorBps = input.creatorBps;
        locals.m.licence = input.licence;
        locals.m.status = QGRAFT_MODEL_VERIFYING;
        locals.m.proposedEpoch = qpi.epoch();
        state.mut().models.set(output.modelId, locals.m);
        if (locals.slot == state.get().modelCount)
        {
            state.mut().modelCount++;
        }
        state.mut().heldDeposits += locals.m.deposit;

        // Without ContentRead, the model waits in VERIFYING until computors' sampled shard reports confirm it.
        for (locals.i = 0; state.get().contentReadEnabled && locals.i < input.shardCount; locals.i++)
        {
            setMemory(locals.q, 0);
            copyMemory(locals.q.sha256, input.shardSha256.get(locals.i));
            locals.q.locatorKind = OI::ContentRead::LocatorKind::none;
            locals.q.maxFileSize = QGRAFT_SHARD_MAX_SIZE;
            locals.q.mode = OI::ContentRead::Mode::size;
            locals.queryId = QUERY_ORACLE(OI::ContentRead, locals.q, NotifyContentRead, QGRAFT_ORACLE_TIMEOUT_MS);
            if (locals.queryId >= 0)
            {
                state.mut().contentQueryToShard.set(locals.queryId, output.modelId * 64 + locals.i);
            }
        }
        if (qpi.invocationReward() > state.get().modelDeposit + locals.oracleFees)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - state.get().modelDeposit - locals.oracleFees);
        }
    }

    using NotifyContentRead_input = OracleNotificationInput<OI::ContentRead>;
    using NotifyContentRead_output = NoData;
    struct NotifyContentRead_locals { uint64 key; uint64 modelId; uint64 shard; Model m; uint64 allBits; };
    PRIVATE_PROCEDURE_WITH_LOCALS(NotifyContentRead)
    {
        if (!state.get().contentQueryToShard.get(input.queryId, locals.key))
        {
            return;
        }
        state.mut().contentQueryToShard.removeByKey(input.queryId);
        locals.modelId = div<uint64>(locals.key, 64ULL);
        locals.shard = mod<uint64>(locals.key, 64ULL);
        locals.m = state.get().models.get(locals.modelId);
        if (input.status == ORACLE_QUERY_STATUS_SUCCESS && OI::ContentRead::replyIsValid(input.reply))
        {
            locals.m.shardsVerified |= (1ULL << locals.shard);
            locals.m.failedChecks = 0;
            locals.allBits = (locals.m.shardCount >= 64) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << locals.m.shardCount) - 1);
            if (locals.m.status == QGRAFT_MODEL_VERIFYING && locals.m.shardsVerified == locals.allBits)
            {
                locals.m.status = QGRAFT_MODEL_CANDIDATE;
            }
        }
        else if (locals.m.status == QGRAFT_MODEL_ACTIVE && locals.m.failedChecks < 255)
        {
            locals.m.failedChecks++;   // NOT_FOUND = "not available now": count, never act on one miss
        }
        state.mut().models.set(locals.modelId, locals.m);
    }

    // ------------------------------------------------------------------------ nodes

    // Register as an operator (once), with the operator bond. Nodes are then added under it.
    struct RegisterOperator_input { uint64 alias; };
    struct RegisterOperator_output { uint32 returnCode; uint64 operatorIndex; };
    struct RegisterOperator_locals { Operator op; uint64 idx; };
    PUBLIC_PROCEDURE_WITH_LOCALS(RegisterOperator)
    {
        if (state.get().operatorByKey.get(qpi.invocator(), locals.idx))
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;        // already registered
        }
        else if (state.get().operatorCount >= QGRAFT_MAX_OPERATORS)
        {
            output.returnCode = QGRAFT_ERR_FULL;
        }
        else if (qpi.invocationReward() < state.get().operatorBond)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }
        locals.op.key = qpi.invocator();
        locals.op.bond = state.get().operatorBond;
        locals.op.alias = input.alias;
        locals.op.registeredEpoch = qpi.epoch();
        output.operatorIndex = state.get().operatorCount;
        state.mut().operators.set(output.operatorIndex, locals.op);
        state.mut().operatorByKey.set(qpi.invocator(), output.operatorIndex + 1);
        state.mut().operatorCount++;
        state.mut().heldBonds += locals.op.bond;
        if (qpi.invocationReward() > locals.op.bond)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - locals.op.bond);
        }
    }

    // An operator adds a node (identified by the node's own key, which signs its answers and
    // settlements) and pays its bond. Calling again for an existing node tops up its bond;
    // the node key itself may also top up.
    struct RegisterNode_input { id nodeKey; };
    struct RegisterNode_output { uint32 returnCode; uint64 nodeIndex; };
    struct RegisterNode_locals { Node n; Operator op; uint64 idx; uint64 opIdx; uint64 slot; uint64 i; };
    PUBLIC_PROCEDURE_WITH_LOCALS(RegisterNode)
    {
        if (state.get().nodeByOwner.get(input.nodeKey, locals.idx))
        {
            locals.n = state.get().nodes.get(locals.idx - 1);
            if (qpi.invocator() != input.nodeKey && qpi.invocator() != state.get().operators.get(locals.n.operatorIndex).key)
            {
                output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
                if (qpi.invocationReward() > 0)
                {
                    qpi.transfer(qpi.invocator(), qpi.invocationReward());
                }
                return;
            }
            locals.n.bond += qpi.invocationReward();            // top up an existing bond
            if (locals.n.status == QGRAFT_NODE_SUSPENDED && locals.n.bond >= state.get().minBond)
            {
                locals.n.status = QGRAFT_NODE_ACTIVE;
                locals.n.checkBps = state.get().newNodeCheckBps;
                state.mut().activeNodes++;
            }
            state.mut().nodes.set(locals.idx - 1, locals.n);
            state.mut().heldBonds += qpi.invocationReward();
            output.nodeIndex = locals.idx - 1;
            return;
        }
        if (!state.get().operatorByKey.get(qpi.invocator(), locals.opIdx))
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;             // register as an operator first
        }
        else if (qpi.invocationReward() < state.get().minBond)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
        }
        else
        {
            // reuse the slot of a node that has left (GONE) before taking a new one
            locals.slot = state.get().nodeCount;
            for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
            {
                if (state.get().nodes.get(locals.i).status == QGRAFT_NODE_GONE)
                {
                    locals.slot = locals.i;
                    break;
                }
            }
            if (locals.slot >= QGRAFT_MAX_NODES)
            {
                output.returnCode = QGRAFT_ERR_FULL;
            }
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }
        locals.n.owner = input.nodeKey;
        locals.n.operatorIndex = locals.opIdx - 1;
        locals.n.bond = qpi.invocationReward();
        locals.n.checkBps = state.get().newNodeCheckBps;
        locals.n.status = QGRAFT_NODE_ACTIVE;
        locals.n.maxSessions = QGRAFT_DEFAULT_MAX_SESSIONS_PER_NODE;
        output.nodeIndex = locals.slot;
        state.mut().nodes.set(output.nodeIndex, locals.n);
        state.mut().nodeByOwner.set(input.nodeKey, output.nodeIndex + 1);
        if (locals.slot == state.get().nodeCount)
        {
            state.mut().nodeCount++;
        }
        state.mut().activeNodes++;
        state.mut().heldBonds += locals.n.bond;
        locals.op = state.get().operators.get(locals.opIdx - 1);
        locals.op.nodes++;
        state.mut().operators.set(locals.opIdx - 1, locals.op);
    }

    // Choose a model to host and its ask per 1,000 output tokens. ask = 0 stops hosting it.
    struct SetHosting_input { uint64 modelId; sint64 askPerKiloToken; };
    struct SetHosting_output { uint32 returnCode; };
    struct SetHosting_locals { Node n; Model m; uint64 idx; sint64 before; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SetHosting)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        if (!state.get().nodeByOwner.get(qpi.invocator(), locals.idx))
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        if (input.modelId >= state.get().modelCount || input.askPerKiloToken < 0
            || (input.askPerKiloToken > 0 && input.askPerKiloToken < state.get().minAsk))
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
            return;
        }
        locals.m = state.get().models.get(input.modelId);
        if (input.askPerKiloToken > 0 && locals.m.status != QGRAFT_MODEL_ACTIVE)
        {
            output.returnCode = QGRAFT_ERR_NO_MODEL;
            return;
        }
        locals.n = state.get().nodes.get(locals.idx - 1);
        locals.before = locals.n.ask.get(input.modelId);
        locals.n.ask.set(input.modelId, input.askPerKiloToken);
        state.mut().nodes.set(locals.idx - 1, locals.n);
        if (locals.before == 0 && input.askPerKiloToken > 0)
        {
            locals.m.hostCount++;
        }
        else if (locals.before > 0 && input.askPerKiloToken == 0 && locals.m.hostCount > 0)
        {
            locals.m.hostCount--;
        }
        state.mut().models.set(input.modelId, locals.m);
    }

    // How many sessions this node serves at once, so it is never flooded and its Lite-node
    // duties stay safe. 0 = take no new sessions (existing ones continue).
    struct SetCapacity_input { uint32 maxSessions; };
    struct SetCapacity_output { uint32 returnCode; };
    struct SetCapacity_locals { Node n; uint64 idx; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SetCapacity)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        if (!state.get().nodeByOwner.get(qpi.invocator(), locals.idx))
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        locals.n = state.get().nodes.get(locals.idx - 1);
        locals.n.maxSessions = input.maxSessions;
        state.mut().nodes.set(locals.idx - 1, locals.n);
    }

    // Start leaving. The bond is released only after every answer could still be checked.
    // A suspended node may leave too. The bond always goes back to the OPERATOR that paid it,
    // never to the node key (a hot key on the machine), so a stolen node key can't take it.
    struct ExitNode_input {};
    struct ExitNode_output { uint32 returnCode; sint64 released; };
    struct ExitNode_locals { Node n; uint64 idx; uint64 m; Model model; Operator op; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ExitNode)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        if (!state.get().nodeByOwner.get(qpi.invocator(), locals.idx))
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        locals.n = state.get().nodes.get(locals.idx - 1);
        if (locals.n.status == QGRAFT_NODE_ACTIVE || locals.n.status == QGRAFT_NODE_SUSPENDED)
        {
            if (locals.n.status == QGRAFT_NODE_ACTIVE)
            {
                state.mut().activeNodes--;
            }
            locals.n.status = QGRAFT_NODE_EXITING;
            locals.n.exitTick = qpi.tick() + QGRAFT_ANSWER_DEADLINE_TICKS + QGRAFT_CHECK_WINDOW_TICKS;
        }
        else if (locals.n.status == QGRAFT_NODE_EXITING && qpi.tick() >= locals.n.exitTick && locals.n.bond > 0
                 && locals.n.openSessions == 0)
        {
            output.released = locals.n.bond;
            qpi.transfer(state.get().operators.get(locals.n.operatorIndex).key, locals.n.bond);
            state.mut().heldBonds -= locals.n.bond;
            locals.n.bond = 0;
            // the node is gone: free its slot and key, and stop counting it as a host
            for (locals.m = 0; locals.m < QGRAFT_MAX_MODELS; locals.m++)
            {
                if (locals.n.ask.get(locals.m) > 0)
                {
                    locals.model = state.get().models.get(locals.m);
                    if (locals.model.hostCount > 0)
                    {
                        locals.model.hostCount--;
                        state.mut().models.set(locals.m, locals.model);
                    }
                }
            }
            locals.op = state.get().operators.get(locals.n.operatorIndex);
            if (locals.op.nodes > 0)
            {
                locals.op.nodes--;
                state.mut().operators.set(locals.n.operatorIndex, locals.op);
            }
            state.mut().nodeByOwner.removeByKey(qpi.invocator());
            locals.n.status = QGRAFT_NODE_GONE;
        }
        else
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
        }
        state.mut().nodes.set(locals.idx - 1, locals.n);
    }

    // ------------------------------------------------------------------------ checks (shared)

    // Open a check on one answer: picks a peer (another host of the same model) if there is
    // one, otherwise goes straight to computors. Used by single requests and session receipts.
    struct OpenCheck_input
    {
        id inputHash;
        id outputCommit;
        id payer;                                   // refunded if the server turns out wrong
        sint64 charged;                             // what the payer paid for this answer
        sint64 heldReward;                          // verifier share held for the peer (0 = take peerCheckFee from pool)
        uint64 modelId;
        uint64 serverIndex;
        uint64 requestId;                           // 0 for session receipts
        uint64 sessionId;                           // 0 for single requests
        uint64 receiptIndex;
    };
    struct OpenCheck_output { uint64 checkId; bit opened; };
    struct OpenCheck_locals { Check c; uint64 slot; uint64 probe; PickNode_input pickIn; PickNode_output pickOut; Node server; };
    PRIVATE_PROCEDURE_WITH_LOCALS(OpenCheck)
    {
        // skip ids whose slot still holds an open check; never overwrite one
        for (locals.probe = 0; locals.probe < QGRAFT_RING_PROBE; locals.probe++)
        {
            locals.slot = mod<uint64>(state.get().nextCheckId, QGRAFT_MAX_CHECKS);
            locals.c = state.get().checks.get(locals.slot);
            if (locals.c.checkId == 0 || (locals.c.status != QGRAFT_CHECK_PEER && locals.c.status != QGRAFT_CHECK_COMPUTORS
                                          && locals.c.status != QGRAFT_CHECK_DISPUTED))
            {
                break;
            }
            state.mut().nextCheckId++;
        }
        if (locals.probe == QGRAFT_RING_PROBE)
        {
            state.mut().verifierPool += input.heldReward;     // can't check this one: its held share goes to the pool
            state.mut().checksSkipped++;
            return;
        }
        output.opened = true;
        setMemory(locals.c, 0);
        locals.c.checkId = state.get().nextCheckId;
        state.mut().nextCheckId++;
        locals.c.inputHash = input.inputHash;
        locals.c.outputCommit = input.outputCommit;
        locals.c.payer = input.payer;
        locals.c.charged = input.charged;
        locals.c.modelId = input.modelId;
        locals.c.serverIndex = input.serverIndex;
        locals.c.requestId = input.requestId;
        locals.c.sessionId = input.sessionId;
        locals.c.receiptIndex = input.receiptIndex;
        locals.c.checkerIndex = QGRAFT_NONE;

        locals.pickIn.modelId = input.modelId;
        locals.pickIn.maxPrice = 0x7FFFFFFFFFFFFFFFLL;    // any price: checking, not buying
        locals.pickIn.exclude = input.serverIndex;
        locals.pickIn.excludeOperator = state.get().nodes.get(input.serverIndex).operatorIndex;   // never the same operator
        locals.pickIn.salt = locals.c.checkId ^ 0x5EEDULL;
        locals.pickIn.needCapacity = false;
        locals.pickIn.applyShareCap = false;
        CALL(PickNode, locals.pickIn, locals.pickOut);
        if (locals.pickOut.ok)
        {
            locals.c.status = QGRAFT_CHECK_PEER;
            locals.c.checkerIndex = locals.pickOut.nodeIndex;
            locals.c.peerTries = 1;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_PEER_WINDOW_TICKS;
            if (input.heldReward > 0)
            {
                locals.c.checkReward = input.heldReward;
            }
            else
            {
                locals.c.checkReward = (state.get().verifierPool >= state.get().peerCheckFee) ? state.get().peerCheckFee : state.get().verifierPool;
                state.mut().verifierPool -= locals.c.checkReward;
            }
        }
        else
        {
            locals.c.status = QGRAFT_CHECK_COMPUTORS;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
            state.mut().verifierPool += input.heldReward;
        }
        state.mut().checks.set(locals.slot, locals.c);
        output.checkId = locals.c.checkId;
        locals.server = state.get().nodes.get(input.serverIndex);
        locals.server.openChecks++;
        state.mut().nodes.set(input.serverIndex, locals.server);
    }

    // ------------------------------------------------------------------------ single requests

    // One-off request (also the path for requests that need an HttpRead snapshot).
    // invocationReward = escrow: max(minFee, maxPrice * maxTokens / 1000), plus the HttpRead
    // fee if useOracle is set (destroyed by QUERY_ORACLE). Unused escrow is refunded.
    // For ongoing work, use sessions instead: one transaction to open, one per batch.
    struct RequestInference_input
    {
        id promptHash;
        uint64 modelId;
        uint64 lineageId;                           // QGRAFT_NO_LINEAGE = base model only
        uint64 maxTokens;
        sint64 maxPricePerKiloToken;
        bit useOracle;
        OI::HttpRead::OracleQuery oracleQuery;
    };
    struct RequestInference_output { uint32 returnCode; uint64 requestId; };
    struct RequestInference_locals
    {
        uint64 probe;
        uint64 newId;
        Request req;
        uint64 slot;
        sint64 escrow;
        sint64 oracleFee;
        Assign_input assignIn;
        Assign_output assignOut;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(RequestInference)
    {
        if (input.modelId >= state.get().modelCount || state.get().models.get(input.modelId).status != QGRAFT_MODEL_ACTIVE)
        {
            output.returnCode = QGRAFT_ERR_NO_MODEL;
        }
        else if (input.maxTokens == 0 || input.maxPricePerKiloToken < state.get().minAsk)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else if (input.lineageId != QGRAFT_NO_LINEAGE
                 && (input.lineageId >= QGRAFT_MAX_LINEAGES || !state.get().lineages.get(input.lineageId).open
                     || state.get().lineages.get(input.lineageId).modelId != input.modelId))
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else
        {
            locals.escrow = div<sint64>(input.maxPricePerKiloToken * (sint64)input.maxTokens + 999LL, 1000LL);
            if (locals.escrow < state.get().minFee)
            {
                locals.escrow = state.get().minFee;
            }
            // --- optional oracle: HttpRead. Without it, users put outside data in the prompt itself ---
            if (input.useOracle && !state.get().httpReadEnabled)
            {
                output.returnCode = QGRAFT_ERR_ORACLE_REFUSED;
            }
            locals.oracleFee = (input.useOracle && state.get().httpReadEnabled) ? OI::HttpRead::getQueryFee(input.oracleQuery) : 0;
            if (qpi.invocationReward() < locals.escrow + locals.oracleFee)
            {
                output.returnCode = QGRAFT_ERR_PAYMENT;
            }
            // skip ids whose slot holds a request still waiting or assigned; never overwrite one.
            // The counter is written only once the request is created (v8: no state change on failure).
            locals.newId = state.get().nextRequestId;
            for (locals.probe = 0; output.returnCode == QGRAFT_OK && locals.probe < QGRAFT_RING_PROBE; locals.probe++)
            {
                locals.slot = mod<uint64>(locals.newId, QGRAFT_MAX_REQUESTS);
                locals.req = state.get().requests.get(locals.slot);
                if (locals.req.requestId == 0
                    || (locals.req.status != QGRAFT_REQ_AWAITING_DATA && locals.req.status != QGRAFT_REQ_ASSIGNED))
                {
                    break;
                }
                locals.newId++;
            }
            if (output.returnCode == QGRAFT_OK && locals.probe == QGRAFT_RING_PROBE)
            {
                output.returnCode = QGRAFT_ERR_FULL;
            }
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }

        setMemory(locals.req, 0);
        locals.req.requestId = locals.newId;
        locals.req.requester = qpi.invocator();
        locals.req.promptHash = input.promptHash;
        locals.req.escrow = locals.escrow;
        locals.req.maxPrice = input.maxPricePerKiloToken;
        locals.req.modelId = input.modelId;
        locals.req.lineageId = input.lineageId;
        if (input.lineageId != QGRAFT_NO_LINEAGE)
        {
            locals.req.lineageSeedCount = state.get().lineages.get(input.lineageId).seedCount;
        }
        locals.req.maxTokens = input.maxTokens;
        locals.req.oracleQueryId = -1;
        locals.req.checkId = QGRAFT_NONE;
        output.requestId = locals.req.requestId;
        state.mut().nextRequestId = locals.newId + 1;
        state.mut().heldEscrow += locals.escrow;

        if (input.useOracle)
        {
            locals.req.oracleQueryId = QUERY_ORACLE(OI::HttpRead, input.oracleQuery, NotifyHttpRead, QGRAFT_ORACLE_TIMEOUT_MS);
            if (locals.req.oracleQueryId < 0)
            {
                state.mut().heldEscrow -= locals.escrow;
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
                output.returnCode = QGRAFT_ERR_ORACLE_REFUSED;
                return;
            }
            locals.req.status = QGRAFT_REQ_AWAITING_DATA;
            state.mut().requests.set(locals.slot, locals.req);
            state.mut().httpQueryToRequest.set(locals.req.oracleQueryId, locals.req.requestId);
        }
        else
        {
            state.mut().requests.set(locals.slot, locals.req);
            locals.assignIn.slot = locals.slot;
            CALL(Assign, locals.assignIn, locals.assignOut);
            if (!locals.assignOut.ok)
            {
                output.returnCode = QGRAFT_ERR_NO_HOSTS;   // Assign already refunded the escrow
            }
        }
        if (qpi.invocationReward() > locals.escrow + locals.oracleFee)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - locals.escrow - locals.oracleFee);
        }
    }

    using NotifyHttpRead_input = OracleNotificationInput<OI::HttpRead>;
    using NotifyHttpRead_output = NoData;
    struct NotifyHttpRead_locals { uint64 requestId; uint64 slot; Request req; Assign_input assignIn; Assign_output assignOut; };
    PRIVATE_PROCEDURE_WITH_LOCALS(NotifyHttpRead)
    {
        if (!state.get().httpQueryToRequest.get(input.queryId, locals.requestId))
        {
            return;
        }
        state.mut().httpQueryToRequest.removeByKey(input.queryId);
        locals.slot = mod<uint64>(locals.requestId, QGRAFT_MAX_REQUESTS);
        locals.req = state.get().requests.get(locals.slot);
        if (locals.req.requestId != locals.requestId || locals.req.status != QGRAFT_REQ_AWAITING_DATA)
        {
            return;
        }
        if (input.status == ORACLE_QUERY_STATUS_SUCCESS && OI::HttpRead::replyIsValid(input.reply))
        {
            locals.req.oracleReplyHash = qpi.K12(input.reply);      // lock the snapshot into the input
            state.mut().requests.set(locals.slot, locals.req);
            locals.assignIn.slot = locals.slot;
            CALL(Assign, locals.assignIn, locals.assignOut);
        }
        else
        {
            locals.req.status = QGRAFT_REQ_REFUNDED;
            state.mut().heldEscrow -= locals.req.escrow;
            qpi.transfer(locals.req.requester, locals.req.escrow);
            locals.req.escrow = 0;
            state.mut().requests.set(locals.slot, locals.req);
        }
    }

    // Split one charge: node, verifiers, lineage royalty, model creator, burn (part to
    // shareholders). Returns the verifier share so the caller can hold it for a peer check.
    struct SplitFee_input { sint64 charge; uint64 modelId; uint64 lineageId; uint64 nodeIndex; bit holdVerifierShare; };
    struct SplitFee_output { sint64 verifierShare; };
    struct SplitFee_locals { Model m; Lineage lin; sint64 toNode; sint64 toRoyalty; sint64 toCreator; sint64 toBurn; sint64 toShareholders; };
    PRIVATE_PROCEDURE_WITH_LOCALS(SplitFee)
    {
        locals.m = state.get().models.get(input.modelId);
        locals.toNode = div<sint64>(input.charge * state.get().nodeBps, 10000LL);
        output.verifierShare = div<sint64>(input.charge * state.get().verifierBps, 10000LL);
        locals.toRoyalty = (input.lineageId != QGRAFT_NO_LINEAGE) ? div<sint64>(input.charge * state.get().royaltyBps, 10000LL) : 0;
        locals.toCreator = div<sint64>(input.charge * locals.m.creatorBps, 10000LL);
        locals.toBurn = input.charge - locals.toNode - output.verifierShare - locals.toRoyalty - locals.toCreator;
        locals.toShareholders = div<sint64>(locals.toBurn * state.get().shareholderBps, 10000LL);
        locals.toBurn -= locals.toShareholders;

        qpi.transfer(state.get().nodes.get(input.nodeIndex).owner, locals.toNode);
        if (locals.toCreator > 0)
        {
            qpi.transfer(locals.m.creator, locals.toCreator);
        }
        if (locals.toRoyalty > 0)
        {
            locals.lin = state.get().lineages.get(input.lineageId);
            locals.lin.royaltyPool += locals.toRoyalty;
            locals.lin.requestsServed++;
            state.mut().lineages.set(input.lineageId, locals.lin);
        }
        if (!input.holdVerifierShare)
        {
            state.mut().verifierPool += output.verifierShare;
        }
        state.mut().dividendPool += locals.toShareholders;
        if (locals.toBurn > 0)
        {
            qpi.burn(locals.toBurn);
            state.mut().totalBurned += locals.toBurn;
        }
    }

    // The assigned node commits its answer hash and token count; the requester pays the
    // node's ask for the tokens produced and gets the rest of the escrow back.
    struct SubmitAnswer_input { uint64 requestId; id outputHash; uint64 outputTokens; };
    struct SubmitAnswer_output { uint32 returnCode; sint64 charged; bit sampled; };
    struct SubmitAnswer_locals
    {
        uint64 slot;
        Request req;
        Node n;
        OutputCommitData oc;
        sint64 charge;
        SplitFee_input feeIn;
        SplitFee_output feeOut;
        SampleEntropy e;
        id h;
        OpenCheck_input chkIn;
        OpenCheck_output chkOut;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(SubmitAnswer)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.requestId, QGRAFT_MAX_REQUESTS);
        locals.req = state.get().requests.get(locals.slot);
        if (locals.req.requestId != input.requestId || locals.req.status != QGRAFT_REQ_ASSIGNED)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.n = state.get().nodes.get(locals.req.nodeIndex);
        if (locals.n.owner != qpi.invocator())
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }
        if (qpi.tick() > locals.req.deadlineTick)
        {
            output.returnCode = QGRAFT_ERR_TOO_LATE;
            return;
        }
        if (input.outputTokens == 0 || input.outputTokens > locals.req.maxTokens)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
            return;
        }

        locals.oc.outputHash = input.outputHash;          // the commitment covers answer AND tokens billed
        locals.oc.outputTokens = input.outputTokens;
        locals.req.outputCommit = qpi.K12(locals.oc);
        locals.req.outputTokens = input.outputTokens;

        locals.charge = div<sint64>(locals.req.ask * (sint64)input.outputTokens + 999LL, 1000LL);
        if (locals.charge < state.get().minFee)
        {
            locals.charge = state.get().minFee;
        }
        if (locals.charge > locals.req.escrow)
        {
            locals.charge = locals.req.escrow;
        }
        if (locals.req.escrow > locals.charge)
        {
            qpi.transfer(locals.req.requester, locals.req.escrow - locals.charge);
        }
        state.mut().heldEscrow -= locals.req.escrow;
        locals.req.escrow = 0;
        locals.req.charged = locals.charge;
        output.charged = locals.charge;

        // sample first, so the verifier share can be held for a peer
        // TODO(review): draw the sample one tick after settlement, so a node can't time its submission.
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.salt = locals.req.outputCommit;
        locals.e.a = input.requestId;
        locals.h = qpi.K12(locals.e);
        output.sampled = (sint64)mod<uint64>(locals.h.u64._0, 10000ULL) < locals.n.checkBps;

        locals.feeIn.charge = locals.charge;
        locals.feeIn.modelId = locals.req.modelId;
        locals.feeIn.lineageId = locals.req.lineageId;
        locals.feeIn.nodeIndex = locals.req.nodeIndex;
        locals.feeIn.holdVerifierShare = output.sampled;
        CALL(SplitFee, locals.feeIn, locals.feeOut);

        locals.n.served++;
        state.mut().nodes.set(locals.req.nodeIndex, locals.n);
        locals.req.status = QGRAFT_REQ_SETTLED;
        if (output.sampled)
        {
            locals.chkIn.inputHash = locals.req.inputHash;
            locals.chkIn.outputCommit = locals.req.outputCommit;
            locals.chkIn.payer = locals.req.requester;
            locals.chkIn.charged = locals.charge;
            locals.chkIn.heldReward = locals.feeOut.verifierShare;
            locals.chkIn.modelId = locals.req.modelId;
            locals.chkIn.serverIndex = locals.req.nodeIndex;
            locals.chkIn.requestId = input.requestId;
            CALL(OpenCheck, locals.chkIn, locals.chkOut);
            locals.req.checkId = locals.chkOut.opened ? locals.chkOut.checkId : QGRAFT_NONE;
        }
        state.mut().requests.set(locals.slot, locals.req);
    }

    // Anyone may expire a single request the node didn't answer in time: full refund, small penalty.
    struct ExpireRequest_input { uint64 requestId; };
    struct ExpireRequest_output { uint32 returnCode; };
    struct ExpireRequest_locals { uint64 slot; Request req; Slash_input sIn; Slash_output sOut; TakeKeeperFee_input feeIn; TakeKeeperFee_output feeOk; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ExpireRequest)
    {
        CALL(TakeKeeperFee, locals.feeIn, locals.feeOk);    // v8: burned keeper fee
        if (!locals.feeOk.ok)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
            return;
        }
        locals.slot = mod<uint64>(input.requestId, QGRAFT_MAX_REQUESTS);
        locals.req = state.get().requests.get(locals.slot);
        if (locals.req.requestId != input.requestId || locals.req.status != QGRAFT_REQ_ASSIGNED || qpi.tick() <= locals.req.deadlineTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.req.status = QGRAFT_REQ_REFUNDED;
        state.mut().heldEscrow -= locals.req.escrow;
        qpi.transfer(locals.req.requester, locals.req.escrow);
        locals.sIn.nodeIndex = locals.req.nodeIndex;
        locals.sIn.amount = state.get().minFee;
        CALL(Slash, locals.sIn, locals.sOut);
        if (locals.sOut.slashed > 0)
        {
            qpi.burn(locals.sOut.slashed);
            state.mut().totalBurned += locals.sOut.slashed;
        }
        locals.req.escrow = 0;
        state.mut().requests.set(locals.slot, locals.req);
    }

    // ------------------------------------------------------------------------ sessions

    // Open a session: one transaction, one random host assignment, a locked budget.
    // After this, queries and answers go directly between user and host off-chain. After each
    // answer the user signs a RECEIPT STATE: receipt count, cumulative tokens and a Merkle root
    // over all receipts so far. The host settles the latest signed state in batches.
    // invocationReward = budget (>= minFee, which is the session opening fee).
    // excludeNode: a node to skip, e.g. the one the user just failed over from (QGRAFT_NONE = none).
    struct OpenSession_input { uint64 modelId; uint64 lineageId; sint64 maxPricePerKiloToken; uint32 durationTicks; uint64 excludeNode; };
    struct OpenSession_output { uint32 returnCode; uint64 sessionId; uint64 nodeIndex; sint64 ask; };
    struct OpenSession_locals
    {
        uint64 probe;
        uint64 newId;
        Session s;
        Node n;
        Operator op;
        uint64 slot;
        PickNode_input pickIn;
        PickNode_output pickOut;
        SplitFee_input feeIn;
        SplitFee_output feeOut;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(OpenSession)
    {
        if (input.modelId >= state.get().modelCount || state.get().models.get(input.modelId).status != QGRAFT_MODEL_ACTIVE)
        {
            output.returnCode = QGRAFT_ERR_NO_MODEL;
        }
        else if (input.maxPricePerKiloToken < state.get().minAsk || input.durationTicks == 0
                 || input.durationTicks > QGRAFT_MAX_SESSION_TICKS || qpi.invocationReward() <= state.get().minFee)
        {
            output.returnCode = (qpi.invocationReward() <= state.get().minFee) ? QGRAFT_ERR_PAYMENT : QGRAFT_ERR_BAD_INPUT;
        }
        else if (input.lineageId != QGRAFT_NO_LINEAGE
                 && (input.lineageId >= QGRAFT_MAX_LINEAGES || !state.get().lineages.get(input.lineageId).open
                     || state.get().lineages.get(input.lineageId).modelId != input.modelId))
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else
        {
            // skip ids whose slot holds a session that is still open or closing, so one
            // long-lived session can't block every new one when the counter comes round.
            // The counter is written only once the session opens (v8: no state change on failure).
            locals.newId = state.get().nextSessionId;
            for (locals.probe = 0; locals.probe < QGRAFT_RING_PROBE; locals.probe++)
            {
                locals.slot = mod<uint64>(locals.newId, QGRAFT_MAX_SESSIONS);
                if (state.get().sessions.get(locals.slot).sessionId == 0
                    || state.get().sessions.get(locals.slot).status == QGRAFT_SESSION_CLOSED)
                {
                    break;
                }
                locals.newId++;
            }
            if (locals.probe == QGRAFT_RING_PROBE)
            {
                output.returnCode = QGRAFT_ERR_FULL;
            }
        }
        if (output.returnCode == QGRAFT_OK)
        {
            // only hosts with a free session slot, at or below the user's price
            locals.pickIn.modelId = input.modelId;
            locals.pickIn.maxPrice = input.maxPricePerKiloToken;
            locals.pickIn.exclude = input.excludeNode;
            locals.pickIn.excludeOperator = QGRAFT_NONE;
            locals.pickIn.salt = locals.newId ^ 0x5E55ULL;
            locals.pickIn.needCapacity = true;
            locals.pickIn.applyShareCap = true;          // spread sessions across operators first
            CALL(PickNode, locals.pickIn, locals.pickOut);
            if (!locals.pickOut.ok)
            {
                locals.pickIn.applyShareCap = false;     // only big operators have room: allow them
                CALL(PickNode, locals.pickIn, locals.pickOut);
            }
            if (!locals.pickOut.ok)
            {
                output.returnCode = QGRAFT_ERR_NO_HOSTS;
            }
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }

        setMemory(locals.s, 0);
        locals.s.sessionId = locals.newId;
        locals.s.user = qpi.invocator();
        locals.s.modelId = input.modelId;
        locals.s.lineageId = input.lineageId;
        if (input.lineageId != QGRAFT_NO_LINEAGE)
        {
            locals.s.lineageSeedCount = state.get().lineages.get(input.lineageId).seedCount;
        }
        locals.s.nodeIndex = locals.pickOut.nodeIndex;
        locals.s.ask = state.get().nodes.get(locals.pickOut.nodeIndex).ask.get(input.modelId);
        locals.s.budget = qpi.invocationReward() - state.get().minFee;
        locals.s.status = QGRAFT_SESSION_OPEN;
        locals.s.openTick = qpi.tick();
        locals.s.expiresTick = qpi.tick() + input.durationTicks;
        state.mut().sessions.set(locals.slot, locals.s);
        state.mut().nextSessionId = locals.newId + 1;
        state.mut().heldEscrow += locals.s.budget;

        locals.n = state.get().nodes.get(locals.pickOut.nodeIndex);
        locals.n.openSessions++;
        state.mut().nodes.set(locals.pickOut.nodeIndex, locals.n);
        locals.op = state.get().operators.get(locals.n.operatorIndex);
        locals.op.openSessions++;
        state.mut().operators.set(locals.n.operatorIndex, locals.op);
        state.mut().totalOpenSessions++;

        // the opening fee is split like any other fee
        locals.feeIn.charge = state.get().minFee;
        locals.feeIn.modelId = input.modelId;
        locals.feeIn.lineageId = input.lineageId;
        locals.feeIn.nodeIndex = locals.pickOut.nodeIndex;
        locals.feeIn.holdVerifierShare = false;
        CALL(SplitFee, locals.feeIn, locals.feeOut);

        output.sessionId = locals.s.sessionId;
        output.nodeIndex = locals.s.nodeIndex;
        output.ask = locals.s.ask;
    }

    // The host settles the user's latest signed receipt state. Pays the new tokens at the
    // session's ask, then samples receipts from this batch for checking.
    struct SettleBatch_input
    {
        uint64 sessionId;
        uint64 receiptCount;                        // total receipts so far (cumulative)
        uint64 cumulativeTokens;                    // total output tokens so far
        id receiptRoot;                             // Merkle root over all receipt leaves so far
        Array<sint8, 64> userSignature;             // user's signature over the ReceiptState digest
    };
    struct SettleBatch_output { uint32 returnCode; sint64 paid; uint32 sampled; };
    struct SettleBatch_locals
    {
        uint64 slot;
        Session s;
        ReceiptState rs;
        id digest;
        sint64 owedTotal;
        sint64 owedNow;
        uint64 newReceipts;
        uint64 samples;
        uint64 k;
        SplitFee_input feeIn;
        SplitFee_output feeOut;
        SampleEntropy e;
        id h;
        Sample smp;
        Sample old;
        uint64 sampleSlot;
        uint64 probe;
        uint32 created;
        Node n;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(SettleBatch)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.sessionId, QGRAFT_MAX_SESSIONS);
        locals.s = state.get().sessions.get(locals.slot);
        if (locals.s.sessionId != input.sessionId || locals.s.status == QGRAFT_SESSION_CLOSED)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        if (state.get().nodes.get(locals.s.nodeIndex).owner != qpi.invocator())
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }
        if (input.receiptCount <= locals.s.receiptsSettled || input.cumulativeTokens < locals.s.tokensSettled)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
            return;
        }

        // the user signed exactly this state, so the host can't invent receipts or inflate tokens
        locals.rs.sessionId = input.sessionId;
        locals.rs.receiptCount = input.receiptCount;
        locals.rs.cumulativeTokens = input.cumulativeTokens;
        locals.rs.receiptRoot = input.receiptRoot;
        locals.digest = qpi.K12(locals.rs);
        // TODO(review): confirm the QPI signature-check call and its argument types.
        if (!qpi.signatureValidity(locals.s.user, locals.digest, input.userSignature))
        {
            output.returnCode = QGRAFT_ERR_BAD_SIGNATURE;
            return;
        }
        // v8: a node must reveal its samples and wait for its open checks before settling more,
        // so no node can flood the sample or check rings
        if (state.get().nodes.get(locals.s.nodeIndex).openSamples >= QGRAFT_MAX_OPEN_SAMPLES_PER_NODE
            || state.get().nodes.get(locals.s.nodeIndex).openChecks >= QGRAFT_MAX_OPEN_CHECKS_PER_NODE)
        {
            output.returnCode = QGRAFT_ERR_BUSY;
            return;
        }

        locals.owedTotal = div<sint64>(locals.s.ask * (sint64)input.cumulativeTokens + 999LL, 1000LL);
        if (locals.owedTotal > locals.s.budget)
        {
            locals.owedTotal = locals.s.budget;             // the budget caps what can be owed
        }
        locals.owedNow = locals.owedTotal - locals.s.paid;
        locals.newReceipts = input.receiptCount - locals.s.receiptsSettled;

        if (locals.owedNow > 0)
        {
            locals.feeIn.charge = locals.owedNow;
            locals.feeIn.modelId = locals.s.modelId;
            locals.feeIn.lineageId = locals.s.lineageId;
            locals.feeIn.nodeIndex = locals.s.nodeIndex;
            locals.feeIn.holdVerifierShare = false;          // peers on session checks are paid peerCheckFee
            CALL(SplitFee, locals.feeIn, locals.feeOut);
            locals.s.paid += locals.owedNow;
            state.mut().heldEscrow -= locals.owedNow;
            output.paid = locals.owedNow;
        }

        // sample receipts from this batch: about checkBps of them, at least one, at most four
        locals.samples = div<uint64>(locals.newReceipts * (uint64)state.get().nodes.get(locals.s.nodeIndex).checkBps + 9999ULL, 10000ULL);
        if (locals.samples > QGRAFT_MAX_SAMPLES_PER_BATCH)
        {
            locals.samples = QGRAFT_MAX_SAMPLES_PER_BATCH;
        }
        for (locals.k = 0; locals.k < locals.samples; locals.k++)
        {
            locals.e.digest = qpi.getPrevSpectrumDigest();
            locals.e.salt = input.receiptRoot;
            locals.e.a = input.sessionId;
            locals.e.b = locals.k;
            locals.h = qpi.K12(locals.e);
            setMemory(locals.smp, 0);
            locals.smp.sampleId = state.get().nextSampleId;
            locals.smp.sessionId = input.sessionId;
            locals.smp.receiptIndex = locals.s.receiptsSettled + mod<uint64>(locals.h.u64._0, locals.newReceipts);
            locals.smp.receiptRoot = input.receiptRoot;
            locals.smp.revealBy = qpi.tick() + QGRAFT_REVEAL_WINDOW_TICKS;
            locals.smp.nodeIndex = locals.s.nodeIndex;
            locals.smp.status = QGRAFT_SAMPLE_AWAITING;
            // skip ids whose slot still holds an unrevealed sample; never overwrite one
            for (locals.probe = 0; locals.probe < QGRAFT_RING_PROBE; locals.probe++)
            {
                locals.sampleSlot = mod<uint64>(state.get().nextSampleId, QGRAFT_MAX_SAMPLES);
                locals.old = state.get().samples.get(locals.sampleSlot);
                if (locals.old.sampleId == 0 || locals.old.status != QGRAFT_SAMPLE_AWAITING)
                {
                    break;
                }
                state.mut().nextSampleId++;
            }
            if (locals.probe == QGRAFT_RING_PROBE)
            {
                state.mut().samplesSkipped++;
                continue;
            }
            locals.smp.sampleId = state.get().nextSampleId;
            state.mut().samples.set(locals.sampleSlot, locals.smp);
            state.mut().nextSampleId++;
            locals.created++;
        }
        output.sampled = (uint32)locals.samples;
        if (locals.created > 0)
        {
            locals.n = state.get().nodes.get(locals.s.nodeIndex);
            locals.n.openSamples += locals.created;
            state.mut().nodes.set(locals.s.nodeIndex, locals.n);
        }

        locals.s.receiptsSettled = input.receiptCount;
        locals.s.tokensSettled = input.cumulativeTokens;
        locals.s.receiptRoot = input.receiptRoot;
        state.mut().sessions.set(locals.slot, locals.s);
    }

    // The host reveals a sampled receipt with its Merkle proof. If the proof matches the
    // settled root, the receipt goes to a peer check like any other answer.
    struct RevealReceipt_input
    {
        uint64 sampleId;
        id inputHash;
        id outputCommit;                            // K12(outputHash, outputTokens) for this receipt
        uint64 outputTokens;
        Array<id, QGRAFT_MERKLE_DEPTH> proof;
        uint32 proofLength;
    };
    struct RevealReceipt_output { uint32 returnCode; uint64 checkId; };
    struct RevealReceipt_locals
    {
        uint64 slot;
        Sample smp;
        Session s;
        ReceiptLeaf leaf;
        MerklePair pair;
        id h;
        uint64 index;
        uint32 level;
        OpenCheck_input chkIn;
        OpenCheck_output chkOut;
        ReleaseNode_input relIn;
        ReleaseNode_output relOut;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(RevealReceipt)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.sampleId, QGRAFT_MAX_SAMPLES);
        locals.smp = state.get().samples.get(locals.slot);
        if (locals.smp.sampleId != input.sampleId || locals.smp.status != QGRAFT_SAMPLE_AWAITING
            || qpi.tick() > locals.smp.revealBy || input.proofLength > QGRAFT_MERKLE_DEPTH)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.s = state.get().sessions.get(mod<uint64>(locals.smp.sessionId, QGRAFT_MAX_SESSIONS));
        if (state.get().nodes.get(locals.s.nodeIndex).owner != qpi.invocator())
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }

        // recompute the root from the leaf and the proof
        locals.leaf.sessionId = locals.smp.sessionId;
        locals.leaf.receiptIndex = locals.smp.receiptIndex;
        locals.leaf.inputHash = input.inputHash;
        locals.leaf.outputCommit = input.outputCommit;
        locals.leaf.outputTokens = input.outputTokens;
        locals.h = qpi.K12(locals.leaf);
        locals.index = locals.smp.receiptIndex;
        for (locals.level = 0; locals.level < input.proofLength; locals.level++)
        {
            if (mod<uint64>(locals.index, 2ULL) == 0)
            {
                locals.pair.left = locals.h;
                locals.pair.right = input.proof.get(locals.level);
            }
            else
            {
                locals.pair.left = input.proof.get(locals.level);
                locals.pair.right = locals.h;
            }
            locals.h = qpi.K12(locals.pair);
            locals.index = div<uint64>(locals.index, 2ULL);
        }
        if (locals.h != locals.smp.receiptRoot)
        {
            output.returnCode = QGRAFT_ERR_BAD_PROOF;
            return;
        }

        locals.smp.status = QGRAFT_SAMPLE_REVEALED;
        locals.relIn.nodeIndex = locals.smp.nodeIndex;
        locals.relIn.samples = 1;
        locals.relIn.checks = 0;
        CALL(ReleaseNode, locals.relIn, locals.relOut);
        locals.chkIn.inputHash = input.inputHash;
        locals.chkIn.outputCommit = input.outputCommit;
        locals.chkIn.payer = locals.s.user;
        locals.chkIn.charged = div<sint64>(locals.s.ask * (sint64)input.outputTokens + 999LL, 1000LL);
        locals.chkIn.heldReward = 0;
        locals.chkIn.modelId = locals.s.modelId;
        locals.chkIn.serverIndex = locals.s.nodeIndex;
        locals.chkIn.sessionId = locals.smp.sessionId;
        locals.chkIn.receiptIndex = locals.smp.receiptIndex;
        CALL(OpenCheck, locals.chkIn, locals.chkOut);
        locals.smp.checkId = locals.chkOut.opened ? locals.chkOut.checkId : QGRAFT_NONE;
        output.checkId = locals.smp.checkId;
        state.mut().samples.set(locals.slot, locals.smp);
    }

    // A host that doesn't reveal a sampled receipt in time can't prove the answer: slashed.
    struct ExpireSample_input { uint64 sampleId; };
    struct ExpireSample_output { uint32 returnCode; };
    struct ExpireSample_locals { uint64 slot; Sample smp; Session s; Slash_input sIn; Slash_output sOut; TakeKeeperFee_input feeIn; TakeKeeperFee_output feeOk; ReleaseNode_input relIn; ReleaseNode_output relOut; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ExpireSample)
    {
        CALL(TakeKeeperFee, locals.feeIn, locals.feeOk);    // v8: burned keeper fee
        if (!locals.feeOk.ok)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
            return;
        }
        locals.slot = mod<uint64>(input.sampleId, QGRAFT_MAX_SAMPLES);
        locals.smp = state.get().samples.get(locals.slot);
        if (locals.smp.sampleId != input.sampleId || locals.smp.status != QGRAFT_SAMPLE_AWAITING || qpi.tick() <= locals.smp.revealBy)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.smp.status = QGRAFT_SAMPLE_EXPIRED;
        locals.relIn.nodeIndex = locals.smp.nodeIndex;
        locals.relIn.samples = 1;
        locals.relIn.checks = 0;
        CALL(ReleaseNode, locals.relIn, locals.relOut);
        locals.sIn.nodeIndex = locals.smp.nodeIndex;
        locals.sIn.amount = state.get().minFee * state.get().slashMultiple;
        CALL(Slash, locals.sIn, locals.sOut);
        if (locals.sOut.slashed > 0)
        {
            qpi.burn(locals.sOut.slashed);
            state.mut().totalBurned += locals.sOut.slashed;
        }
        state.mut().samples.set(locals.slot, locals.smp);
    }

    // Close a session. The host may close at once. The user (or anyone, after expiry) starts a
    // grace period so the host can settle the latest receipts; FinalizeSession then refunds
    // the unused budget and frees the host's session slot.
    struct CloseSession_input { uint64 sessionId; };
    struct CloseSession_output { uint32 returnCode; };
    struct CloseSession_locals { uint64 slot; Session s; bit isHost; };
    PUBLIC_PROCEDURE_WITH_LOCALS(CloseSession)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.sessionId, QGRAFT_MAX_SESSIONS);
        locals.s = state.get().sessions.get(locals.slot);
        if (locals.s.sessionId != input.sessionId || locals.s.status != QGRAFT_SESSION_OPEN)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.isHost = state.get().nodes.get(locals.s.nodeIndex).owner == qpi.invocator();
        if (!locals.isHost && qpi.invocator() != locals.s.user && qpi.tick() <= locals.s.expiresTick)
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }
        locals.s.status = QGRAFT_SESSION_CLOSING;
        locals.s.finalizeTick = locals.isHost ? qpi.tick() : qpi.tick() + QGRAFT_SESSION_GRACE_TICKS;
        state.mut().sessions.set(locals.slot, locals.s);
    }

    // Pay out the end of a session: refund the unused budget, free the host's session slot.
    // Used by FinalizeSession and by END_EPOCH's safety valve.
    struct FinalizeSlot_input { uint64 slot; };
    struct FinalizeSlot_output { sint64 refunded; };
    struct FinalizeSlot_locals { Session s; Node n; Operator op; };
    PRIVATE_PROCEDURE_WITH_LOCALS(FinalizeSlot)
    {
        locals.s = state.get().sessions.get(input.slot);
        output.refunded = locals.s.budget - locals.s.paid;
        if (output.refunded > 0)
        {
            qpi.transfer(locals.s.user, output.refunded);
            state.mut().heldEscrow -= output.refunded;
        }
        locals.s.status = QGRAFT_SESSION_CLOSED;
        state.mut().sessions.set(input.slot, locals.s);
        locals.n = state.get().nodes.get(locals.s.nodeIndex);
        if (locals.n.openSessions > 0)
        {
            locals.n.openSessions--;
        }
        state.mut().nodes.set(locals.s.nodeIndex, locals.n);
        locals.op = state.get().operators.get(locals.n.operatorIndex);
        if (locals.op.openSessions > 0)
        {
            locals.op.openSessions--;
        }
        state.mut().operators.set(locals.n.operatorIndex, locals.op);
        if (state.get().totalOpenSessions > 0)
        {
            state.mut().totalOpenSessions--;
        }
    }

    struct FinalizeSession_input { uint64 sessionId; };
    struct FinalizeSession_output { uint32 returnCode; sint64 refunded; };
    struct FinalizeSession_locals { uint64 slot; Session s; TakeKeeperFee_input feeIn; TakeKeeperFee_output feeOk; FinalizeSlot_input finIn; FinalizeSlot_output finOut; };
    PUBLIC_PROCEDURE_WITH_LOCALS(FinalizeSession)
    {
        CALL(TakeKeeperFee, locals.feeIn, locals.feeOk);    // v8: burned keeper fee
        if (!locals.feeOk.ok)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
            return;
        }
        locals.slot = mod<uint64>(input.sessionId, QGRAFT_MAX_SESSIONS);
        locals.s = state.get().sessions.get(locals.slot);
        if (locals.s.sessionId != input.sessionId || locals.s.status != QGRAFT_SESSION_CLOSING || qpi.tick() < locals.s.finalizeTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.finIn.slot = locals.slot;
        CALL(FinalizeSlot, locals.finIn, locals.finOut);
        output.refunded = locals.finOut.refunded;
    }

    // ------------------------------------------------------------------------ checking

    // The randomly picked peer reports the output commitment it got by re-running the input.
    // The server must give the peer the prompt off-chain; a peer that can't get it reports a
    // zero commitment, which counts as a disagreement and goes to computors.
    struct PeerCheck_input { uint64 checkId; id outputCommit; };
    struct PeerCheck_output { uint32 returnCode; bit agreed; };
    struct PeerCheck_locals { uint64 slot; Check c; Node server; Node peer; };
    PUBLIC_PROCEDURE_WITH_LOCALS(PeerCheck)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.checkId, QGRAFT_MAX_CHECKS);
        locals.c = state.get().checks.get(locals.slot);
        if (locals.c.checkId != input.checkId || locals.c.status != QGRAFT_CHECK_PEER || qpi.tick() > locals.c.deadlineTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.peer = state.get().nodes.get(locals.c.checkerIndex);
        if (locals.peer.owner != qpi.invocator())
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }
        locals.peer.peerChecks++;
        if (input.outputCommit == locals.c.outputCommit)
        {
            output.agreed = true;
            locals.c.status = QGRAFT_CHECK_VERIFIED;
            qpi.transfer(locals.peer.owner, locals.c.checkReward);
            locals.peer.peerEarnings += locals.c.checkReward;
            locals.c.checkReward = 0;
            locals.server = state.get().nodes.get(locals.c.serverIndex);
            locals.server.passed++;
            if (locals.server.openChecks > 0)
            {
                locals.server.openChecks--;
            }
            locals.server.checkBps = div<sint64>(locals.server.checkBps * 3LL, 4LL);
            if (locals.server.checkBps < state.get().baseCheckBps)
            {
                locals.server.checkBps = state.get().baseCheckBps;
            }
            state.mut().nodes.set(locals.c.serverIndex, locals.server);
        }
        else
        {
            locals.c.status = QGRAFT_CHECK_DISPUTED;
            locals.c.peerCommit = input.outputCommit;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
        }
        state.mut().nodes.set(locals.c.checkerIndex, locals.peer);
        state.mut().checks.set(locals.slot, locals.c);
    }

    // Computors attest the commitment they got by re-running. Accepted for checks with no
    // peer, disputed checks, and peer checks whose peer went silent. 451 decide.
    struct AttestCheck_input { uint64 checkId; uint32 computorIndex; id outputCommit; };
    struct AttestCheck_output { uint32 returnCode; bit decided; bit serverWasRight; };
    struct AttestCheck_locals
    {
        ReleaseNode_input relIn;
        ReleaseNode_output relOut;
        IsComputor_input isIn;
        IsComputor_output isOut;
        CastVote_input voteIn;
        CastVote_output voteOut;
        Slash_input sIn;
        Slash_output sOut;
        uint64 slot;
        Check c;
        Node n;
        sint64 rest;
        sint64 bounty;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(AttestCheck)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.isIn.computorIndex = input.computorIndex;
        locals.isIn.who = qpi.invocator();
        CALL(IsComputor, locals.isIn, locals.isOut);
        if (!locals.isOut.ok)
        {
            output.returnCode = QGRAFT_ERR_NOT_COMPUTOR;
            return;
        }
        locals.slot = mod<uint64>(input.checkId, QGRAFT_MAX_CHECKS);
        locals.c = state.get().checks.get(locals.slot);
        if (locals.c.checkId != input.checkId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        if (locals.c.status == QGRAFT_CHECK_PEER && qpi.tick() > locals.c.deadlineTick)
        {
            // the peer went silent: it pays minFee, computors take over, its held reward goes to the pool
            // (keepers should call ReassignPeer first, which tries one more peer before computors)
            locals.sIn.nodeIndex = locals.c.checkerIndex;
            locals.sIn.amount = state.get().minFee;
            CALL(Slash, locals.sIn, locals.sOut);
            if (locals.sOut.slashed > 0)
            {
                qpi.burn(locals.sOut.slashed);
                state.mut().totalBurned += locals.sOut.slashed;
            }
            state.mut().verifierPool += locals.c.checkReward;
            locals.c.checkReward = 0;
            locals.c.status = QGRAFT_CHECK_COMPUTORS;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
            state.mut().checks.set(locals.slot, locals.c);
        }
        if ((locals.c.status != QGRAFT_CHECK_COMPUTORS && locals.c.status != QGRAFT_CHECK_DISPUTED)
            || qpi.tick() > locals.c.deadlineTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }

        locals.voteIn.kind = QGRAFT_VOTE_CHECK;
        locals.voteIn.subjectId = input.checkId;
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.outputCommit;
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (!locals.voteOut.decidedNow)
        {
            return;
        }
        output.decided = true;

        if (locals.voteOut.value == locals.c.outputCommit)
        {
            // the server was right; a disputing peer lied and is slashed
            output.serverWasRight = true;
            locals.c.status = QGRAFT_CHECK_VERIFIED;
            locals.n = state.get().nodes.get(locals.c.serverIndex);
            locals.n.passed++;
            state.mut().nodes.set(locals.c.serverIndex, locals.n);
            if (locals.c.checkerIndex != QGRAFT_NONE && locals.c.peerCommit != NULL_ID)
            {
                locals.sIn.nodeIndex = locals.c.checkerIndex;
                locals.sIn.amount = locals.c.charged * state.get().slashMultiple;
                if (locals.sIn.amount < state.get().minFee * state.get().slashMultiple)
                {
                    locals.sIn.amount = state.get().minFee * state.get().slashMultiple;   // same floor as a wrong server
                }
                CALL(Slash, locals.sIn, locals.sOut);
                if (locals.sOut.slashed > 0)
                {
                    qpi.burn(locals.sOut.slashed);
                    state.mut().totalBurned += locals.sOut.slashed;
                }
            }
        }
        else
        {
            // the server was wrong: slash it, refund the payer, reward an honest peer
            locals.c.status = QGRAFT_CHECK_SLASHED;
            locals.sIn.nodeIndex = locals.c.serverIndex;
            locals.sIn.amount = locals.c.charged * state.get().slashMultiple;
            if (locals.sIn.amount < state.get().minFee * state.get().slashMultiple)
            {
                locals.sIn.amount = state.get().minFee * state.get().slashMultiple;
            }
            CALL(Slash, locals.sIn, locals.sOut);
            locals.rest = locals.sOut.slashed;
            if (locals.rest >= locals.c.charged)
            {
                qpi.transfer(locals.c.payer, locals.c.charged);
                locals.rest -= locals.c.charged;
            }
            if (locals.c.checkerIndex != QGRAFT_NONE && locals.voteOut.value == locals.c.peerCommit)
            {
                locals.bounty = div<sint64>(locals.rest, 2LL);  // the peer that caught it earns half
                qpi.transfer(state.get().nodes.get(locals.c.checkerIndex).owner, locals.bounty + locals.c.checkReward);
                locals.rest -= locals.bounty;
                locals.c.checkReward = 0;
            }
            if (locals.rest > 0)
            {
                qpi.burn(locals.rest);
                state.mut().totalBurned += locals.rest;
            }
        }
        if (locals.c.checkReward > 0)
        {
            state.mut().verifierPool += locals.c.checkReward;
            locals.c.checkReward = 0;
        }
        state.mut().checks.set(locals.slot, locals.c);
        // decided: the server no longer has this check open (v8 cap)
        locals.relIn.nodeIndex = locals.c.serverIndex;
        locals.relIn.samples = 0;
        locals.relIn.checks = 1;
        CALL(ReleaseNode, locals.relIn, locals.relOut);
    }

    // ------------------------------------------------------------------------ evolution

    struct CommitHiddenTests_input { uint64 lineageId; uint32 computorIndex; id commitHash; };
    struct CommitHiddenTests_output { uint32 returnCode; bit decided; };
    struct CommitHiddenTests_locals { IsComputor_input isIn; IsComputor_output isOut; CastVote_input voteIn; CastVote_output voteOut; Lineage lin; };
    PUBLIC_PROCEDURE_WITH_LOCALS(CommitHiddenTests)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.isIn.computorIndex = input.computorIndex;
        locals.isIn.who = qpi.invocator();
        CALL(IsComputor, locals.isIn, locals.isOut);
        if (!locals.isOut.ok || input.lineageId >= QGRAFT_MAX_LINEAGES)
        {
            output.returnCode = locals.isOut.ok ? QGRAFT_ERR_BAD_INPUT : QGRAFT_ERR_NOT_COMPUTOR;
            return;
        }
        locals.voteIn.kind = QGRAFT_VOTE_TEST_COMMIT;
        locals.voteIn.subjectId = input.lineageId * 65536 + qpi.epoch();
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.commitHash;
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (locals.voteOut.decidedNow)
        {
            locals.lin = state.get().lineages.get(input.lineageId);
            locals.lin.testCommit = locals.voteOut.value;
            locals.lin.revealed = 0;
            state.mut().lineages.set(input.lineageId, locals.lin);
            output.decided = true;
        }
    }

    struct SubmitLineage_input
    {
        Array<uint64, QGRAFT_MAX_SUBMIT_SEEDS> seeds;
        uint64 lineageId;
        uint64 seedCount;
        uint64 claimedPracticeScore;
    };
    struct SubmitLineage_output { uint32 returnCode; uint64 submissionId; };
    struct SubmitLineage_locals { Submission s; Lineage lin; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SubmitLineage)
    {
        if (input.lineageId >= QGRAFT_MAX_LINEAGES || input.seedCount == 0 || input.seedCount > QGRAFT_MAX_SUBMIT_SEEDS)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else
        {
            locals.lin = state.get().lineages.get(input.lineageId);
            if (!locals.lin.open || locals.lin.revealed || locals.lin.seedCount + input.seedCount > QGRAFT_MAX_SEEDS)
            {
                output.returnCode = QGRAFT_ERR_WRONG_STATE;
            }
            else if (state.get().submissionCount >= QGRAFT_MAX_SUBMISSIONS)
            {
                output.returnCode = QGRAFT_ERR_FULL;
            }
            else if (qpi.invocationReward() < state.get().submitDeposit)
            {
                output.returnCode = QGRAFT_ERR_PAYMENT;
            }
        }
        if (output.returnCode != QGRAFT_OK)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }
        locals.s.seeds = input.seeds;
        locals.s.miner = qpi.invocator();
        locals.s.deposit = state.get().submitDeposit;
        locals.s.lineageId = input.lineageId;
        locals.s.baseSeedCount = locals.lin.seedCount;
        locals.s.seedCount = input.seedCount;
        locals.s.claimedPracticeScore = input.claimedPracticeScore;
        locals.s.status = QGRAFT_SUB_OPEN;
        locals.s.epoch = qpi.epoch();
        output.submissionId = state.get().submissionCount;
        state.mut().submissions.set(output.submissionId, locals.s);
        state.mut().submissionCount++;
        state.mut().heldDeposits += locals.s.deposit;
        if (qpi.invocationReward() > locals.s.deposit)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - locals.s.deposit);
        }
    }

    struct RevealHiddenTests_input { uint64 lineageId; id secret; };
    struct RevealHiddenTests_output { uint32 returnCode; };
    struct RevealHiddenTests_locals { Lineage lin; };
    PUBLIC_PROCEDURE_WITH_LOCALS(RevealHiddenTests)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        if (input.lineageId >= QGRAFT_MAX_LINEAGES)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
            return;
        }
        locals.lin = state.get().lineages.get(input.lineageId);
        if (locals.lin.testCommit == NULL_ID || qpi.K12(input.secret) != locals.lin.testCommit)
        {
            output.returnCode = QGRAFT_ERR_BAD_REVEAL;
            return;
        }
        locals.lin.revealed = 1;
        state.mut().lineages.set(input.lineageId, locals.lin);
    }

    // Computors attest the CHAMPION's score on this epoch's hidden tests, so challengers are
    // compared with the champion on the same tests.
    struct AttestChampion_input { uint64 lineageId; uint32 computorIndex; uint64 hiddenScore; id outputsHash; };
    struct AttestChampion_output { uint32 returnCode; bit decided; };
    struct AttestChampion_locals { IsComputor_input isIn; IsComputor_output isOut; CastVote_input voteIn; CastVote_output voteOut; Lineage lin; };
    PUBLIC_PROCEDURE_WITH_LOCALS(AttestChampion)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.isIn.computorIndex = input.computorIndex;
        locals.isIn.who = qpi.invocator();
        CALL(IsComputor, locals.isIn, locals.isOut);
        if (!locals.isOut.ok || input.lineageId >= QGRAFT_MAX_LINEAGES)
        {
            output.returnCode = locals.isOut.ok ? QGRAFT_ERR_BAD_INPUT : QGRAFT_ERR_NOT_COMPUTOR;
            return;
        }
        locals.lin = state.get().lineages.get(input.lineageId);
        if (!locals.lin.revealed)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.voteIn.kind = QGRAFT_VOTE_CHAMPION;
        locals.voteIn.subjectId = input.lineageId * 65536 + qpi.epoch();
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.outputsHash;
        locals.voteIn.payload = input.hiddenScore;
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (locals.voteOut.decidedNow)
        {
            locals.lin.championScore = locals.voteOut.payload;
            locals.lin.championScoreEpoch = qpi.epoch();
            state.mut().lineages.set(input.lineageId, locals.lin);
            output.decided = true;
        }
    }

    struct AttestEvolution_input { uint64 submissionId; uint32 computorIndex; uint64 hiddenScore; bit guardOk; bit claimOk; id outputsHash; };
    struct AttestEvolution_output { uint32 returnCode; bit decided; };
    struct AttestEvolution_locals { IsComputor_input isIn; IsComputor_output isOut; CastVote_input voteIn; CastVote_output voteOut; Submission s; };
    PUBLIC_PROCEDURE_WITH_LOCALS(AttestEvolution)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.isIn.computorIndex = input.computorIndex;
        locals.isIn.who = qpi.invocator();
        CALL(IsComputor, locals.isIn, locals.isOut);
        if (!locals.isOut.ok || input.submissionId >= state.get().submissionCount)
        {
            output.returnCode = locals.isOut.ok ? QGRAFT_ERR_NOT_FOUND : QGRAFT_ERR_NOT_COMPUTOR;
            return;
        }
        locals.s = state.get().submissions.get(input.submissionId);
        if (locals.s.status != QGRAFT_SUB_OPEN || !state.get().lineages.get(locals.s.lineageId).revealed)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.voteIn.kind = QGRAFT_VOTE_EVOLUTION;
        // submission ids restart at 0 every epoch, so the vote key must include the epoch
        locals.voteIn.subjectId = (uint64)qpi.epoch() * 65536ULL + input.submissionId;
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.outputsHash;
        locals.voteIn.payload = input.hiddenScore * 4 + (input.guardOk ? 2 : 0) + (input.claimOk ? 1 : 0);
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (!locals.voteOut.decidedNow)
        {
            return;
        }
        output.decided = true;
        if (mod<uint64>(locals.voteOut.payload, 2ULL) == 0)
        {
            locals.s.status = QGRAFT_SUB_REJECTED;     // claim didn't reproduce: deposit burned
            state.mut().heldDeposits -= locals.s.deposit;
            qpi.burn(locals.s.deposit);
            state.mut().totalBurned += locals.s.deposit;
            locals.s.deposit = 0;
        }
        else
        {
            locals.s.status = QGRAFT_SUB_VERIFIED;
            locals.s.hiddenScore = div<uint64>(locals.voteOut.payload, 4ULL);
            locals.s.guardOk = (mod<uint64>(div<uint64>(locals.voteOut.payload, 2ULL), 2ULL) == 1) ? 1 : 0;
        }
        state.mut().submissions.set(input.submissionId, locals.s);
    }

    // ------------------------------------------------------------------------ model availability without ContentRead

    // Sampled shard checks. Each epoch every computor is assigned ONE shard of one model that is
    // VERIFYING or ACTIVE: the shards of those models are numbered in model order, and computor c
    // gets shard (c + offset) mod total, with an offset that changes every epoch. So each computor
    // downloads at most 64 MiB per epoch, every shard is covered by about 676 / total computors,
    // and over time each computor checks different shards. END_EPOCH tallies the reports.
    struct ShardAssignment_input { uint32 computorIndex; };
    struct ShardAssignment_output { bit ok; uint64 modelId; uint64 shard; id sha256; uint64 total; };
    struct ShardAssignment_locals { SampleEntropy e; id h; uint64 i; uint64 target; Model m; };
    PRIVATE_FUNCTION_WITH_LOCALS(ShardAssignment)
    {
        for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
        {
            locals.m = state.get().models.get(locals.i);
            if (locals.m.status == QGRAFT_MODEL_VERIFYING || locals.m.status == QGRAFT_MODEL_ACTIVE)
            {
                output.total += locals.m.shardCount;
            }
        }
        if (output.total == 0 || input.computorIndex >= QGRAFT_COMPUTORS)
        {
            return;
        }
        setMemory(locals.e, 0);
        locals.e.a = qpi.epoch();
        locals.e.b = 0x5A4D5A4DULL;
        locals.h = qpi.K12(locals.e);
        locals.target = mod<uint64>(locals.h.u64._0 + input.computorIndex, output.total);
        for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
        {
            locals.m = state.get().models.get(locals.i);
            if (locals.m.status != QGRAFT_MODEL_VERIFYING && locals.m.status != QGRAFT_MODEL_ACTIVE)
            {
                continue;
            }
            if (locals.target < locals.m.shardCount)
            {
                output.ok = true;
                output.modelId = locals.i;
                output.shard = locals.target;
                output.sha256 = locals.m.shardSha256.get(locals.target);
                return;
            }
            locals.target -= locals.m.shardCount;
        }
    }

    // What a computor's checker tool asks first: which shard is mine this epoch?
    using GetShardAssignment_input = ShardAssignment_input;
    using GetShardAssignment_output = ShardAssignment_output;
    struct GetShardAssignment_locals { ShardAssignment_input aIn; };
    PUBLIC_FUNCTION_WITH_LOCALS(GetShardAssignment)
    {
        locals.aIn.computorIndex = input.computorIndex;
        CALL(ShardAssignment, locals.aIn, output);
    }

    // A computor reports whether its assigned shard downloaded and matched its SHA-256 (and is
    // <= 64 MiB). One report per computor per epoch. Counts as an attestation for verifier pay.
    struct ReportShard_input { uint32 computorIndex; bit available; };
    struct ReportShard_output { uint32 returnCode; uint64 modelId; uint64 shard; };
    struct ReportShard_locals { IsComputor_input isIn; IsComputor_output isOut; ShardAssignment_input aIn;
                                ShardAssignment_output aOut; uint64 word; uint64 bitMask; uint64 k; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ReportShard)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.isIn.computorIndex = input.computorIndex;
        locals.isIn.who = qpi.invocator();
        CALL(IsComputor, locals.isIn, locals.isOut);
        if (!locals.isOut.ok)
        {
            output.returnCode = QGRAFT_ERR_NOT_COMPUTOR;
            return;
        }
        if (state.get().contentReadEnabled)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.word = div<uint64>(input.computorIndex, 64ULL);
        locals.bitMask = 1ULL << mod<uint64>(input.computorIndex, 64ULL);
        if (state.get().shardReported.get(locals.word) & locals.bitMask)
        {
            output.returnCode = QGRAFT_ERR_ALREADY_VOTED;
            return;
        }
        locals.aIn.computorIndex = input.computorIndex;
        CALL(ShardAssignment, locals.aIn, locals.aOut);
        if (!locals.aOut.ok)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.k = locals.aOut.modelId * 32 + locals.aOut.shard;
        if (input.available)
        {
            state.mut().shardOk.set(locals.k, state.get().shardOk.get(locals.k) + 1);
        }
        else
        {
            state.mut().shardMissing.set(locals.k, state.get().shardMissing.get(locals.k) + 1);
        }
        state.mut().shardReported.set(locals.word, state.get().shardReported.get(locals.word) | locals.bitMask);
        state.mut().attestCount.set(input.computorIndex, state.get().attestCount.get(input.computorIndex) + 1);
        state.mut().totalAttests++;
        output.modelId = locals.aOut.modelId;
        output.shard = locals.aOut.shard;
    }

    // ------------------------------------------------------------------------ recovery paths

    // Anyone may call this once a peer has missed its window. The silent peer pays minFee and,
    // the first time, another peer is picked (never the server's operator, never the silent
    // node). Only if there is none, or the second peer is also silent, do computors decide.
    struct ReassignPeer_input { uint64 checkId; };
    struct ReassignPeer_output { uint32 returnCode; bit reassigned; };
    struct ReassignPeer_locals { uint64 slot; Check c; Slash_input sIn; Slash_output sOut; PickNode_input pickIn; PickNode_output pickOut; TakeKeeperFee_input feeIn; TakeKeeperFee_output feeOk; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ReassignPeer)
    {
        CALL(TakeKeeperFee, locals.feeIn, locals.feeOk);    // v8: burned keeper fee
        if (!locals.feeOk.ok)
        {
            output.returnCode = QGRAFT_ERR_PAYMENT;
            return;
        }
        locals.slot = mod<uint64>(input.checkId, QGRAFT_MAX_CHECKS);
        locals.c = state.get().checks.get(locals.slot);
        if (locals.c.checkId != input.checkId || locals.c.status != QGRAFT_CHECK_PEER || qpi.tick() <= locals.c.deadlineTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.sIn.nodeIndex = locals.c.checkerIndex;
        locals.sIn.amount = state.get().minFee;
        CALL(Slash, locals.sIn, locals.sOut);
        if (locals.sOut.slashed > 0)
        {
            qpi.burn(locals.sOut.slashed);
            state.mut().totalBurned += locals.sOut.slashed;
        }
        locals.pickOut.ok = false;
        if (locals.c.peerTries < 2)
        {
            locals.pickIn.modelId = locals.c.modelId;
            locals.pickIn.maxPrice = 0x7FFFFFFFFFFFFFFFLL;
            locals.pickIn.exclude = locals.c.checkerIndex;
            locals.pickIn.excludeOperator = state.get().nodes.get(locals.c.serverIndex).operatorIndex;
            locals.pickIn.salt = locals.c.checkId ^ 0x5EED2ULL;
            locals.pickIn.needCapacity = false;
            locals.pickIn.applyShareCap = false;
            CALL(PickNode, locals.pickIn, locals.pickOut);
        }
        if (locals.pickOut.ok)
        {
            locals.c.checkerIndex = locals.pickOut.nodeIndex;
            locals.c.peerTries++;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_PEER_WINDOW_TICKS;
            output.reassigned = true;
        }
        else
        {
            state.mut().verifierPool += locals.c.checkReward;
            locals.c.checkReward = 0;
            locals.c.status = QGRAFT_CHECK_COMPUTORS;
            locals.c.deadlineTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
        }
        state.mut().checks.set(locals.slot, locals.c);
    }

    // A proposer recovers the deposit of a model that never went live (shards never confirmed,
    // or never voted in) two epochs after proposing, minus 10% that is burned. The slot is freed;
    // oracle fees already destroyed are not refunded.
    struct WithdrawProposal_input { uint64 modelId; };
    struct WithdrawProposal_output { uint32 returnCode; sint64 refunded; };
    struct WithdrawProposal_locals { Model m; sint64 burned; };
    PUBLIC_PROCEDURE_WITH_LOCALS(WithdrawProposal)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        if (input.modelId >= state.get().modelCount)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        locals.m = state.get().models.get(input.modelId);
        if (locals.m.proposer != qpi.invocator()
            || (locals.m.status != QGRAFT_MODEL_VERIFYING && locals.m.status != QGRAFT_MODEL_CANDIDATE)
            || qpi.epoch() < locals.m.proposedEpoch + 2 || locals.m.deposit == 0)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        // 10% is burned, so proposing and withdrawing to tie up the 16 model slots costs real QU;
        // the slot is freed for the next proposal
        locals.burned = div<sint64>(locals.m.deposit * QGRAFT_WITHDRAW_BURN_BPS, 10000LL);
        output.refunded = locals.m.deposit - locals.burned;
        state.mut().heldDeposits -= locals.m.deposit;
        qpi.transfer(locals.m.proposer, output.refunded);
        qpi.burn(locals.burned);
        state.mut().totalBurned += locals.burned;
        setMemory(locals.m, 0);
        state.mut().models.set(input.modelId, locals.m);
    }

    // ------------------------------------------------------------------------ shareholder proposals

    using SetShareholderProposal_input = ProposalDataYesNo;
    using SetShareholderProposal_output = uint16;
    struct SetShareholderProposal_locals { bit valid; uint64 variable; sint64 value; uint64 modelId; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SetShareholderProposal)
    {
        locals.valid = qpi.invocationReward() >= state.get().proposalFee;
        if (locals.valid && input.epoch != 0)
        {
            locals.variable = input.data.variableOptions.variable;
            locals.value = input.data.variableOptions.value;
            locals.valid = input.type == ProposalTypes::VariableYesNo
                && locals.variable >= QGRAFT_VAR_ACTIVATE_MODEL && locals.variable <= QGRAFT_VAR_KEEPER_FEE
                && locals.value >= 0;
            if (locals.valid && locals.variable == QGRAFT_VAR_ACTIVATE_MODEL)
            {
                locals.valid = (uint64)locals.value < state.get().modelCount
                    && state.get().models.get(locals.value).status == QGRAFT_MODEL_CANDIDATE;
            }
            else if (locals.valid && locals.variable == QGRAFT_VAR_RETIRE_MODEL)
            {
                locals.valid = (uint64)locals.value < state.get().modelCount
                    && state.get().models.get(locals.value).status == QGRAFT_MODEL_ACTIVE;
            }
            else if (locals.valid && locals.variable == QGRAFT_VAR_OPEN_LINEAGE)
            {
                locals.modelId = div<uint64>((uint64)locals.value, 256ULL);
                locals.valid = mod<uint64>((uint64)locals.value, 256ULL) < QGRAFT_MAX_LINEAGES
                    && locals.modelId < state.get().modelCount
                    && state.get().models.get(locals.modelId).status == QGRAFT_MODEL_ACTIVE;
            }
            else if (locals.valid && locals.variable == QGRAFT_VAR_CLOSE_LINEAGE)
            {
                locals.valid = (uint64)locals.value < QGRAFT_MAX_LINEAGES;
            }
            else if (locals.valid && (locals.variable == QGRAFT_VAR_NODE_BPS || locals.variable == QGRAFT_VAR_VERIFIER_BPS
                     || locals.variable == QGRAFT_VAR_ROYALTY_BPS || locals.variable == QGRAFT_VAR_SHAREHOLDER_BPS
                     || locals.variable == QGRAFT_VAR_BASE_CHECK_BPS || locals.variable == QGRAFT_VAR_MAX_OPERATOR_SHARE_BPS))
            {
                locals.valid = locals.value <= 10000;
            }
        }
        if (!locals.valid)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            output = INVALID_PROPOSAL_INDEX;
            return;
        }
        output = qpi(state.mut().proposals).setProposal(qpi.invocator(), input);
        if (output == INVALID_PROPOSAL_INDEX)
        {
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }
        if (state.get().proposalFee > 0)
        {
            qpi.burn(state.get().proposalFee);
        }
        if (qpi.invocationReward() > state.get().proposalFee)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - state.get().proposalFee);
        }
    }

    IMPLEMENT_GetShareholderProposal()
    IMPLEMENT_GetShareholderProposalIndices()
    IMPLEMENT_GetShareholderProposalFees(state.get().proposalFee)
    IMPLEMENT_SetShareholderVotes()
    IMPLEMENT_GetShareholderVotes()
    IMPLEMENT_GetShareholderVotingResults()
    IMPLEMENT_SET_SHAREHOLDER_PROPOSAL()
    IMPLEMENT_SET_SHAREHOLDER_VOTES()

    // ------------------------------------------------------------------------ system procedures

    INITIALIZE()
    {
        state.mut().minAsk = QGRAFT_DEFAULT_MIN_ASK;
        state.mut().minFee = QGRAFT_DEFAULT_MIN_FEE;
        state.mut().minBond = QGRAFT_DEFAULT_MIN_BOND;
        state.mut().submitDeposit = QGRAFT_DEFAULT_SUBMIT_DEPOSIT;
        state.mut().modelDeposit = QGRAFT_DEFAULT_MODEL_DEPOSIT;
        state.mut().nodeBps = QGRAFT_DEFAULT_NODE_BPS;
        state.mut().verifierBps = QGRAFT_DEFAULT_VERIFIER_BPS;
        state.mut().royaltyBps = QGRAFT_DEFAULT_ROYALTY_BPS;
        state.mut().shareholderBps = QGRAFT_DEFAULT_SHAREHOLDER_BPS;
        state.mut().baseCheckBps = QGRAFT_DEFAULT_BASE_CHECK_BPS;
        state.mut().newNodeCheckBps = QGRAFT_DEFAULT_NEW_NODE_CHECK_BPS;
        state.mut().slashMultiple = QGRAFT_DEFAULT_SLASH_MULTIPLE;
        state.mut().peerCheckFee = QGRAFT_DEFAULT_PEER_CHECK_FEE;
        state.mut().operatorBond = QGRAFT_DEFAULT_OPERATOR_BOND;
        state.mut().maxOperatorShareBps = QGRAFT_DEFAULT_MAX_OPERATOR_SHARE_BPS;
        state.mut().proposalFee = 1000000;
        state.mut().keeperFee = QGRAFT_DEFAULT_KEEPER_FEE;
        state.mut().nextRequestId = 1;
        state.mut().nextSessionId = 1;
        state.mut().nextSampleId = 1;
        state.mut().nextCheckId = 1;
    }

    // Each epoch, re-check that one random shard of one random active model is retrievable.
    struct BEGIN_EPOCH_locals
    {
        Model m;
        OI::ContentRead::OracleQuery q;
        SampleEntropy e;
        id h;
        uint64 target;
        uint64 seen;
        uint64 modelId;
        uint64 shard;
        uint64 i;
        sint64 queryId;
        sint64 fee;
        sint64 fromDividends;
    };
    BEGIN_EPOCH_WITH_LOCALS()
    {
        // without ContentRead, availability is re-checked by computors' sampled shard reports instead
        if (state.get().activeModels == 0 || !state.get().contentReadEnabled)
        {
            return;
        }
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.a = qpi.epoch();
        locals.h = qpi.K12(locals.e);
        locals.target = mod<uint64>(locals.h.u64._0, state.get().activeModels);
        locals.modelId = QGRAFT_NONE;
        for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
        {
            if (state.get().models.get(locals.i).status == QGRAFT_MODEL_ACTIVE)
            {
                if (locals.seen == locals.target)
                {
                    locals.modelId = locals.i;
                }
                locals.seen++;
            }
        }
        if (locals.modelId == QGRAFT_NONE)
        {
            return;
        }
        locals.m = state.get().models.get(locals.modelId);
        locals.shard = mod<uint64>(locals.h.u64._1, locals.m.shardCount);
        setMemory(locals.q, 0);
        copyMemory(locals.q.sha256, locals.m.shardSha256.get(locals.shard));
        locals.q.maxFileSize = QGRAFT_SHARD_MAX_SIZE;
        locals.q.mode = OI::ContentRead::Mode::size;
        // The fee comes out of the dividend pool, then the verifier pool, never out of escrow or
        // bonds. If the pools can't cover it, this epoch's re-check is skipped.
        locals.fee = OI::ContentRead::getQueryFee(locals.q);
        if (state.get().dividendPool + state.get().verifierPool < locals.fee)
        {
            return;
        }
        locals.fromDividends = (state.get().dividendPool >= locals.fee) ? locals.fee : state.get().dividendPool;
        state.mut().dividendPool -= locals.fromDividends;
        state.mut().verifierPool -= locals.fee - locals.fromDividends;
        locals.queryId = QUERY_ORACLE(OI::ContentRead, locals.q, NotifyContentRead, QGRAFT_ORACLE_TIMEOUT_MS);
        if (locals.queryId >= 0)
        {
            state.mut().contentQueryToShard.set(locals.queryId, locals.modelId * 64 + locals.shard);
        }
    }

    struct END_EPOCH_locals
    {
        uint64 vi;
        Session vs;
        Request vr;
        FinalizeSlot_input finIn;
        FinalizeSlot_output finOut;
        sint32 proposalIndex;
        ProposalDataT proposal;
        ProposalSummarizedVotingDataV1 results;
        uint64 variable;
        sint64 value;
        uint64 modelId;
        uint64 lineageId;
        Model m;
        Lineage lin;
        Submission s;
        Submission best;
        sint64 bestIndex;
        uint64 l;
        uint64 i;
        uint64 j;
        sint64 perSeed;
        sint64 perAttest;
        sint64 perShare;
        uint32 c;
        uint64 shardTotal;
        uint64 need;
        uint64 k;
        uint32 okCount;
        uint32 missCount;
        bit allOk;
        bit anyMissing;
        sint64 noGainBurn;
    };
    END_EPOCH_WITH_LOCALS()
    {
        // v8 safety valve. Qubic runs END_EPOCH even when the execution fee reserve is empty, when
        // user procedures can't run. If the reserve is low, return escrow here so it can't be stranded:
        // finalize closing sessions past their grace period and open sessions past expiry, and refund
        // requests past their deadline (no penalty for the node: the contract couldn't take answers).
        // TODO(review): calibrate QGRAFT_LOW_RESERVE (queryFeeReserve and SELF_INDEX confirmed against the real QPI).
        if (qpi.queryFeeReserve(SELF_INDEX) < QGRAFT_LOW_RESERVE)
        {
            for (locals.vi = 0; locals.vi < QGRAFT_MAX_SESSIONS; locals.vi++)
            {
                locals.vs = state.get().sessions.get(locals.vi);
                if (locals.vs.sessionId != 0
                    && ((locals.vs.status == QGRAFT_SESSION_CLOSING && qpi.tick() >= locals.vs.finalizeTick)
                        || (locals.vs.status == QGRAFT_SESSION_OPEN && qpi.tick() > locals.vs.expiresTick)))
                {
                    locals.finIn.slot = locals.vi;
                    CALL(FinalizeSlot, locals.finIn, locals.finOut);
                }
            }
            for (locals.vi = 0; locals.vi < QGRAFT_MAX_REQUESTS; locals.vi++)
            {
                locals.vr = state.get().requests.get(locals.vi);
                if (locals.vr.requestId != 0 && locals.vr.status == QGRAFT_REQ_ASSIGNED && qpi.tick() > locals.vr.deadlineTick
                    && locals.vr.escrow > 0)
                {
                    qpi.transfer(locals.vr.requester, locals.vr.escrow);
                    state.mut().heldEscrow -= locals.vr.escrow;
                    locals.vr.escrow = 0;
                    locals.vr.status = QGRAFT_REQ_REFUNDED;
                    state.mut().requests.set(locals.vi, locals.vr);
                }
            }
        }

        // 0. tally this epoch's sampled shard reports (only while ContentRead is off). A shard counts
        //    as missing when more of its computors report it missing than available (at least 2); a
        //    shard counts as confirmed when at least `need` computors found it (3, or fewer if there
        //    are so many shards that each gets fewer checkers).
        if (!state.get().contentReadEnabled)
        {
            locals.shardTotal = 0;
            for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
            {
                locals.m = state.get().models.get(locals.i);
                if (locals.m.status == QGRAFT_MODEL_VERIFYING || locals.m.status == QGRAFT_MODEL_ACTIVE)
                {
                    locals.shardTotal += locals.m.shardCount;
                }
            }
            locals.need = 3;
            if (locals.shardTotal > 0 && div<uint64>(QGRAFT_COMPUTORS, locals.shardTotal) < locals.need)
            {
                locals.need = div<uint64>(QGRAFT_COMPUTORS, locals.shardTotal);
            }
            if (locals.need == 0)
            {
                locals.need = 1;
            }
            for (locals.i = 0; locals.i < state.get().modelCount; locals.i++)
            {
                locals.m = state.get().models.get(locals.i);
                if (locals.m.status != QGRAFT_MODEL_VERIFYING && locals.m.status != QGRAFT_MODEL_ACTIVE)
                {
                    continue;
                }
                locals.allOk = true;
                locals.anyMissing = false;
                for (locals.j = 0; locals.j < locals.m.shardCount; locals.j++)
                {
                    locals.okCount = state.get().shardOk.get(locals.i * 32 + locals.j);
                    locals.missCount = state.get().shardMissing.get(locals.i * 32 + locals.j);
                    if (locals.missCount > locals.okCount && locals.missCount >= 2)
                    {
                        locals.anyMissing = true;
                    }
                    if (locals.okCount < locals.need)
                    {
                        locals.allOk = false;
                    }
                }
                if (locals.m.status == QGRAFT_MODEL_VERIFYING && locals.allOk && !locals.anyMissing)
                {
                    locals.m.status = QGRAFT_MODEL_CANDIDATE;
                    locals.m.shardsVerified = (locals.m.shardCount >= 64) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << locals.m.shardCount) - 1);
                }
                else if (locals.m.status == QGRAFT_MODEL_ACTIVE && locals.anyMissing && locals.m.failedChecks < 255)
                {
                    locals.m.failedChecks++;
                }
                else if (locals.m.status == QGRAFT_MODEL_ACTIVE && locals.allOk && !locals.anyMissing)
                {
                    locals.m.failedChecks = 0;
                }
                state.mut().models.set(locals.i, locals.m);
            }
            for (locals.k = 0; locals.k < 512; locals.k++)
            {
                state.mut().shardOk.set(locals.k, 0);
                state.mut().shardMissing.set(locals.k, 0);
            }
            for (locals.k = 0; locals.k < 16; locals.k++)
            {
                state.mut().shardReported.set(locals.k, 0);
            }
        }

        // 1. accepted shareholder proposals
        locals.proposalIndex = -1;
        while ((locals.proposalIndex = qpi(state.get().proposals).nextProposalIndex(locals.proposalIndex, qpi.epoch())) >= 0)
        {
            if (!qpi(state.get().proposals).getProposal(locals.proposalIndex, locals.proposal)
                || locals.proposal.type != ProposalTypes::VariableYesNo
                || !qpi(state.get().proposals).getVotingSummary(locals.proposalIndex, locals.results)
                || locals.results.getAcceptedOption() != 1)
            {
                continue;
            }
            locals.variable = locals.proposal.data.variableOptions.variable;
            locals.value = locals.proposal.data.variableOptions.value;
            if (locals.variable == QGRAFT_VAR_ACTIVATE_MODEL && locals.value >= 0 && (uint64)locals.value < state.get().modelCount)
            {
                locals.m = state.get().models.get(locals.value);
                if (locals.m.status != QGRAFT_MODEL_CANDIDATE)
                {
                    continue;
                }
                locals.m.status = QGRAFT_MODEL_ACTIVE;
                if (locals.m.deposit > 0)
                {
                    state.mut().heldDeposits -= locals.m.deposit;
                    qpi.transfer(locals.m.proposer, locals.m.deposit);
                    locals.m.deposit = 0;
                }
                state.mut().models.set(locals.value, locals.m);
                state.mut().activeModels++;
            }
            else if (locals.variable == QGRAFT_VAR_RETIRE_MODEL && locals.value >= 0 && (uint64)locals.value < state.get().modelCount)
            {
                locals.m = state.get().models.get(locals.value);
                if (locals.m.status != QGRAFT_MODEL_ACTIVE)
                {
                    continue;
                }
                locals.m.status = QGRAFT_MODEL_RETIRED;
                state.mut().models.set(locals.value, locals.m);
                state.mut().activeModels--;
                for (locals.l = 0; locals.l < QGRAFT_MAX_LINEAGES; locals.l++)
                {
                    locals.lin = state.get().lineages.get(locals.l);
                    if (locals.lin.modelId == (uint64)locals.value)
                    {
                        locals.lin.open = 0;
                        state.mut().lineages.set(locals.l, locals.lin);
                    }
                }
            }
            else if (locals.variable == QGRAFT_VAR_OPEN_LINEAGE && locals.value >= 0)
            {
                locals.lineageId = mod<uint64>((uint64)locals.value, 256ULL);
                locals.modelId = div<uint64>((uint64)locals.value, 256ULL);
                if (locals.lineageId >= QGRAFT_MAX_LINEAGES || locals.modelId >= state.get().modelCount
                    || state.get().models.get(locals.modelId).status != QGRAFT_MODEL_ACTIVE)
                {
                    continue;
                }
                locals.lin = state.get().lineages.get(locals.lineageId);
                if (locals.lin.modelId != locals.modelId)
                {
                    // seeds only apply to the base they were mined on: re-binding resets the lineage
                    locals.lin.seedCount = 0;
                    locals.lin.championScore = 0;
                    locals.lin.modelId = locals.modelId;
                }
                locals.lin.open = 1;
                state.mut().lineages.set(locals.lineageId, locals.lin);
            }
            else if (locals.variable == QGRAFT_VAR_CLOSE_LINEAGE && locals.value >= 0 && (uint64)locals.value < QGRAFT_MAX_LINEAGES)
            {
                locals.lin = state.get().lineages.get(locals.value);
                locals.lin.open = 0;
                state.mut().lineages.set(locals.value, locals.lin);
            }
            else if (locals.variable == QGRAFT_VAR_MIN_ASK && locals.value > 0)
            {
                state.mut().minAsk = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_MIN_FEE && locals.value > 0)
            {
                state.mut().minFee = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_MIN_BOND && locals.value > 0)
            {
                state.mut().minBond = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_BASE_CHECK_BPS && locals.value > 0 && locals.value <= 10000)
            {
                state.mut().baseCheckBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_SLASH_MULTIPLE && locals.value > 0)
            {
                state.mut().slashMultiple = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_PEER_CHECK_FEE && locals.value >= 0)
            {
                state.mut().peerCheckFee = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_MAX_OPERATOR_SHARE_BPS && locals.value > 0 && locals.value <= 10000)
            {
                state.mut().maxOperatorShareBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_CONTENTREAD && locals.value <= 1)
            {
                state.mut().contentReadEnabled = (locals.value == 1);
            }
            else if (locals.variable == QGRAFT_VAR_HTTPREAD && locals.value <= 1)
            {
                state.mut().httpReadEnabled = (locals.value == 1);
            }
            else if (locals.variable == QGRAFT_VAR_KEEPER_FEE && locals.value <= 1000000)
            {
                state.mut().keeperFee = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_OPERATOR_BOND && locals.value > 0)
            {
                state.mut().operatorBond = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_SHAREHOLDER_BPS && locals.value >= 0 && locals.value <= 10000)
            {
                state.mut().shareholderBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_NODE_BPS && locals.value >= 0
                     && locals.value + state.get().verifierBps + state.get().royaltyBps + QGRAFT_MAX_CREATOR_BPS <= 10000)
            {
                // splits must leave room for the largest creator royalty
                // (a comment between "}" and "else" hangs contract-verify's parser, so keep comments inside branches)
                state.mut().nodeBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_VERIFIER_BPS && locals.value >= 0
                     && state.get().nodeBps + locals.value + state.get().royaltyBps + QGRAFT_MAX_CREATOR_BPS <= 10000)
            {
                state.mut().verifierBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_ROYALTY_BPS && locals.value >= 0
                     && state.get().nodeBps + state.get().verifierBps + locals.value + QGRAFT_MAX_CREATOR_BPS <= 10000)
            {
                state.mut().royaltyBps = locals.value;
            }
        }

        // 2. evolution: graft the best verified submission that beats the champion on THIS
        //    epoch's hidden tests (champion score attested via AttestChampion this epoch)
        for (locals.l = 0; locals.l < QGRAFT_MAX_LINEAGES; locals.l++)
        {
            locals.lin = state.get().lineages.get(locals.l);
            locals.bestIndex = -1;
            if (locals.lin.championScoreEpoch == qpi.epoch())
            {
                for (locals.i = 0; locals.i < state.get().submissionCount; locals.i++)
                {
                    locals.s = state.get().submissions.get(locals.i);
                    // flag verified submissions that didn't beat the champion: they keep 75% of the deposit
                    if (locals.s.lineageId == locals.l && locals.s.status == QGRAFT_SUB_VERIFIED
                        && locals.s.hiddenScore <= locals.lin.championScore)
                    {
                        locals.s.reserved = 1;
                        state.mut().submissions.set(locals.i, locals.s);
                    }
                    if (locals.s.lineageId != locals.l || locals.s.status != QGRAFT_SUB_VERIFIED || !locals.s.guardOk
                        || locals.s.baseSeedCount != locals.lin.seedCount || locals.s.hiddenScore <= locals.lin.championScore)
                    {
                        continue;
                    }
                    if (locals.bestIndex < 0 || locals.s.hiddenScore > locals.best.hiddenScore)
                    {
                        locals.best = locals.s;
                        locals.bestIndex = (sint64)locals.i;
                    }
                }
            }
            if (locals.bestIndex >= 0)
            {
                for (locals.j = 0; locals.j < locals.best.seedCount; locals.j++)
                {
                    locals.lin.seeds.set(locals.lin.seedCount, locals.best.seeds.get(locals.j));
                    locals.lin.seedAuthor.set(locals.lin.seedCount, locals.best.miner);
                    locals.lin.seedCount++;
                }
                locals.lin.championScore = locals.best.hiddenScore;
                locals.best.status = QGRAFT_SUB_GRAFTED;
                state.mut().submissions.set(locals.bestIndex, locals.best);
            }

            // 3. royalties: this epoch's pool, split equally per live seed
            if (locals.lin.seedCount > 0 && locals.lin.royaltyPool > 0)
            {
                locals.perSeed = div<sint64>(locals.lin.royaltyPool, (sint64)locals.lin.seedCount);
                if (locals.perSeed > 0)
                {
                    // TODO(review): aggregate per author before transferring to save transfers
                    for (locals.j = 0; locals.j < locals.lin.seedCount; locals.j++)
                    {
                        qpi.transfer(locals.lin.seedAuthor.get(locals.j), locals.perSeed);
                    }
                    locals.lin.royaltyPool -= locals.perSeed * (sint64)locals.lin.seedCount;
                }
            }
            locals.lin.testCommit = NULL_ID;
            locals.lin.revealed = 0;
            state.mut().lineages.set(locals.l, locals.lin);
        }

        // 4. return deposits of honest or unjudged submissions, then reset the round
        for (locals.i = 0; locals.i < state.get().submissionCount; locals.i++)
        {
            locals.s = state.get().submissions.get(locals.i);
            if (locals.s.status != QGRAFT_SUB_REJECTED && locals.s.deposit > 0)
            {
                // no gain over the champion: 25% burned, so filling the 256 submission slots
                // with honest but useless entries costs real QU every epoch
                locals.noGainBurn = (locals.s.reserved == 1) ? div<sint64>(locals.s.deposit * QGRAFT_NO_GAIN_BURN_BPS, 10000LL) : 0;
                qpi.transfer(locals.s.miner, locals.s.deposit - locals.noGainBurn);
                qpi.burn(locals.noGainBurn);
                state.mut().totalBurned += locals.noGainBurn;
                state.mut().heldDeposits -= locals.s.deposit;
            }
        }
        state.mut().submissionCount = 0;

        // 5. verifier pool to computors, in proportion to attestations this epoch
        if (state.get().totalAttests > 0 && state.get().verifierPool > 0)
        {
            locals.perAttest = div<sint64>(state.get().verifierPool, (sint64)state.get().totalAttests);
            if (locals.perAttest > 0)
            {
                for (locals.c = 0; locals.c < QGRAFT_COMPUTORS; locals.c++)
                {
                    if (state.get().attestCount.get(locals.c) > 0)
                    {
                        qpi.transfer(qpi.computor(locals.c), locals.perAttest * (sint64)state.get().attestCount.get(locals.c));
                        state.mut().verifierPool -= locals.perAttest * (sint64)state.get().attestCount.get(locals.c);
                    }
                }
            }
        }
        for (locals.c = 0; locals.c < QGRAFT_COMPUTORS; locals.c++)
        {
            state.mut().attestCount.set(locals.c, 0);
        }
        state.mut().totalAttests = 0;

        // 6. shareholder dividends (only if shareholderBps > 0 by vote)
        locals.perShare = div<sint64>(state.get().dividendPool, (sint64)NUMBER_OF_COMPUTORS);
        if (locals.perShare > 0 && qpi.distributeDividends(locals.perShare))
        {
            state.mut().dividendPool -= locals.perShare * NUMBER_OF_COMPUTORS;
        }
    }

    REGISTER_USER_FUNCTIONS_AND_PROCEDURES()
    {
        REGISTER_USER_FUNCTION(GetInfo, 1);
        REGISTER_USER_FUNCTION(GetModel, 2);
        REGISTER_USER_FUNCTION(GetModelMarket, 3);
        REGISTER_USER_FUNCTION(GetLineage, 4);
        REGISTER_USER_FUNCTION(GetRequest, 5);
        REGISTER_USER_FUNCTION(GetNode, 6);
        REGISTER_USER_FUNCTION(GetSession, 7);
        REGISTER_USER_FUNCTION(GetSample, 8);
        REGISTER_USER_FUNCTION(GetCheck, 9);
        REGISTER_USER_FUNCTION(GetOperator, 10);
        REGISTER_USER_FUNCTION(GetShardAssignment, 11);

        REGISTER_USER_PROCEDURE(ProposeModel, 1);
        REGISTER_USER_PROCEDURE(RegisterNode, 2);
        REGISTER_USER_PROCEDURE(SetHosting, 3);
        REGISTER_USER_PROCEDURE(SetCapacity, 4);
        REGISTER_USER_PROCEDURE(ExitNode, 5);
        REGISTER_USER_PROCEDURE(RequestInference, 6);
        REGISTER_USER_PROCEDURE(SubmitAnswer, 7);
        REGISTER_USER_PROCEDURE(ExpireRequest, 8);
        REGISTER_USER_PROCEDURE(OpenSession, 9);
        REGISTER_USER_PROCEDURE(SettleBatch, 10);
        REGISTER_USER_PROCEDURE(RevealReceipt, 11);
        REGISTER_USER_PROCEDURE(ExpireSample, 12);
        REGISTER_USER_PROCEDURE(CloseSession, 13);
        REGISTER_USER_PROCEDURE(FinalizeSession, 14);
        REGISTER_USER_PROCEDURE(PeerCheck, 15);
        REGISTER_USER_PROCEDURE(AttestCheck, 16);
        REGISTER_USER_PROCEDURE(CommitHiddenTests, 17);
        REGISTER_USER_PROCEDURE(SubmitLineage, 18);
        REGISTER_USER_PROCEDURE(RevealHiddenTests, 19);
        REGISTER_USER_PROCEDURE(AttestChampion, 20);
        REGISTER_USER_PROCEDURE(AttestEvolution, 21);
        REGISTER_USER_PROCEDURE(RegisterOperator, 22);
        REGISTER_USER_PROCEDURE(ReassignPeer, 23);
        REGISTER_USER_PROCEDURE(WithdrawProposal, 24);
        REGISTER_USER_PROCEDURE(ReportShard, 25);

        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyContentRead);
        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyHttpRead);
    }
};
