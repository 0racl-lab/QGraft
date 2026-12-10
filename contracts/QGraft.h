using namespace QPI;

// ============================================================================================
// QGraft: verifiable AI inference marketplace (contract sketch, v2: multi-model)
// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 0racl-lab
//
// STATUS: design sketch. Not compiled against qubic/core, not reviewed, not deployed.
// It follows the conventions of qubic/core contracts and of FeedRegistry.h in
// 0racl-lab/qubic-oracle-designs, and assumes these oracle interfaces are live:
//   - OI::ContentRead  (read a file by SHA-256: size / byte range / JSON field, max 64 MiB)
//   - OI::HttpRead     (one value from an approved web API, pinned to a timestamp)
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
// CHECKING
//   - A random sample of answers is re-run. First by a PEER: another node hosting the same
//     model, picked at random. Agreement settles it and pays the peer. A mismatch (or a silent
//     peer) goes to a computor quorum of 451, which slashes whoever was wrong. A peer that
//     catches a cheat earns half of the slash.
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
constexpr uint64 QGRAFT_MAX_SHARDS = 32;           // 32 x 64 MiB = 2 GiB per model
constexpr uint64 QGRAFT_SHARD_MAX_SIZE = 67108864; // ContentRead MAX_FILE_SIZE
constexpr uint64 QGRAFT_MAX_LINEAGES = 16;
constexpr uint64 QGRAFT_NO_LINEAGE = 255;          // "base model only"
constexpr uint64 QGRAFT_MAX_SEEDS = 512;           // per lineage
constexpr uint64 QGRAFT_MAX_SUBMIT_SEEDS = 32;     // per submission
constexpr uint64 QGRAFT_MAX_SUBMISSIONS = 256;     // per epoch
constexpr uint64 QGRAFT_MAX_NODES = 1024;
constexpr uint64 QGRAFT_MAX_REQUESTS = 4096;       // ring
constexpr uint64 QGRAFT_MAX_VOTES = 2048;          // ring of open quorum votes
constexpr uint64 QGRAFT_VOTE_CANDIDATES = 4;
constexpr uint64 QGRAFT_NONE = 0xFFFFFFFFFFFFFFFFULL;

constexpr uint32 QGRAFT_ORACLE_TIMEOUT_MS = 60000;
constexpr uint32 QGRAFT_ANSWER_DEADLINE_TICKS = 30;
constexpr uint32 QGRAFT_PEER_WINDOW_TICKS = 60;
constexpr uint32 QGRAFT_CHECK_WINDOW_TICKS = 600;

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

constexpr uint32 QGRAFT_REQ_AWAITING_DATA = 1;
constexpr uint32 QGRAFT_REQ_ASSIGNED = 2;
constexpr uint32 QGRAFT_REQ_SETTLED = 3;
constexpr uint32 QGRAFT_REQ_PEER_CHECK = 4;
constexpr uint32 QGRAFT_REQ_CHECKING = 5;        // computor check, no peer available
constexpr uint32 QGRAFT_REQ_DISPUTED = 6;        // peer disagreed; computors decide
constexpr uint32 QGRAFT_REQ_VERIFIED = 7;
constexpr uint32 QGRAFT_REQ_SLASHED = 8;
constexpr uint32 QGRAFT_REQ_REFUNDED = 9;

constexpr uint32 QGRAFT_SUB_OPEN = 1;
constexpr uint32 QGRAFT_SUB_VERIFIED = 2;
constexpr uint32 QGRAFT_SUB_REJECTED = 3;
constexpr uint32 QGRAFT_SUB_GRAFTED = 4;

constexpr uint64 QGRAFT_VOTE_CHECK = 1;
constexpr uint64 QGRAFT_VOTE_TEST_COMMIT = 2;
constexpr uint64 QGRAFT_VOTE_EVOLUTION = 3;
constexpr uint64 QGRAFT_VOTE_CHAMPION = 4;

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
    };

    struct Request
    {
        uint64 requestId;                           // 0 = empty slot
        id requester;
        id promptHash;
        id inputHash;                               // K12 of everything the answer depends on
        id outputCommit;                            // K12(outputHash, outputTokens), committed by the node
        id peerCommit;                              // what the peer reported, if it disagreed
        id oracleReplyHash;
        sint64 escrow;                              // still held for this request
        sint64 maxPrice;                            // per 1,000 output tokens
        sint64 ask;                                 // assigned node's ask
        sint64 charged;                             // what the requester paid in the end
        sint64 checkReward;                         // verifier share held for the peer checker
        sint64 oracleQueryId;
        uint64 modelId;
        uint64 lineageId;
        uint64 lineageSeedCount;
        uint64 maxTokens;
        uint64 outputTokens;
        uint64 nodeIndex;
        uint64 checkerIndex;
        uint32 status;
        uint32 deadlineTick;
        uint32 checkUntilTick;
        uint32 reserved;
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
        uint8 reserved;
    };

    struct Vote
    {
        id subject;
        Array<id, QGRAFT_VOTE_CANDIDATES> values;
        Array<uint64, QGRAFT_VOTE_CANDIDATES> payloads;
        Array<uint32, QGRAFT_VOTE_CANDIDATES> counts;
        Array<uint64, 16> voted;                    // bitmap over 676 computor indices
        uint64 kind;
        uint64 subjectId;
        uint8 decided;
        uint8 winner;
        uint16 epoch;
        uint32 reserved;
    };

    struct VoteSubject { uint64 kind; uint64 subjectId; };
    struct OutputCommitData { id outputHash; uint64 outputTokens; };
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
        Array<Vote, QGRAFT_MAX_VOTES> votes;
        Array<uint32, 1024> attestCount;            // per computor index, this epoch
        HashMap<id, uint64, QGRAFT_MAX_VOTES> voteSlot;
        HashMap<sint64, uint64, QGRAFT_MAX_REQUESTS> httpQueryToRequest;
        HashMap<sint64, uint64, 1024> contentQueryToShard;               // model * 64 + shard
        HashMap<id, uint64, QGRAFT_MAX_NODES> nodeByOwner;                // owner -> index + 1

        uint64 modelCount;
        uint64 activeModels;
        uint64 nodeCount;
        uint64 activeNodes;
        uint64 nextRequestId;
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
        sint64 proposalFee;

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
    };
    PRIVATE_PROCEDURE_WITH_LOCALS(CastVote)
    {
        locals.subject.kind = input.kind;
        locals.subject.subjectId = input.subjectId;
        locals.key = qpi.K12(locals.subject);
        if (!state.get().voteSlot.get(locals.key, locals.slot))
        {
            locals.slot = mod<uint64>(state.get().nextVote, QGRAFT_MAX_VOTES);
            state.mut().nextVote++;
            locals.v = state.get().votes.get(locals.slot);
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
                state.mut().votes.set(locals.slot, locals.v);   // recorded, but can't win
                output.returnCode = QGRAFT_OK;
                return;
            }
            locals.found = locals.empty;
            locals.v.values.set(locals.found, input.value);
            locals.v.payloads.set(locals.found, input.payload);
        }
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
    struct PickNode_input { uint64 modelId; sint64 maxPrice; uint64 exclude; uint64 salt; };
    struct PickNode_output { bit ok; uint64 nodeIndex; };
    struct PickNode_locals
    {
        SampleEntropy e;
        id h;
        Node n;
        uint64 eligible;
        uint64 target;
        uint64 seen;
        uint64 i;
    };
    PRIVATE_FUNCTION_WITH_LOCALS(PickNode)
    {
        for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
        {
            locals.n = state.get().nodes.get(locals.i);
            if (locals.i != input.exclude && locals.n.status == QGRAFT_NODE_ACTIVE
                && locals.n.ask.get(input.modelId) > 0 && locals.n.ask.get(input.modelId) <= input.maxPrice)
            {
                locals.eligible++;
            }
        }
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
        for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
        {
            locals.n = state.get().nodes.get(locals.i);
            if (locals.i != input.exclude && locals.n.status == QGRAFT_NODE_ACTIVE
                && locals.n.ask.get(input.modelId) > 0 && locals.n.ask.get(input.modelId) <= input.maxPrice)
            {
                if (locals.seen == locals.target)
                {
                    output.ok = true;
                    output.nodeIndex = locals.i;
                    return;
                }
                locals.seen++;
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
        if (locals.n.status == QGRAFT_NODE_ACTIVE && locals.n.bond < state.get().minBond)
        {
            // suspended nodes keep their asks but are skipped by PickNode; GetModelMarket
            // counts only active hosts, so Model.hostCount is a hint, not a source of truth
            locals.n.status = QGRAFT_NODE_SUSPENDED;
            state.mut().activeNodes--;
        }
        state.mut().nodes.set(input.nodeIndex, locals.n);
    }

    // Fix the inference input and assign a host (after the optional oracle snapshot).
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
    };
    PUBLIC_FUNCTION(GetInfo)
    {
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
        Model m;
        OI::ContentRead::OracleQuery q;
        sint64 oracleFees;
        sint64 queryId;
        uint64 i;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(ProposeModel)
    {
        if (input.shardCount == 0 || input.shardCount > QGRAFT_MAX_SHARDS || state.get().modelCount >= QGRAFT_MAX_MODELS
            || input.creatorBps < 0 || input.creatorBps > QGRAFT_MAX_CREATOR_BPS
            || input.licence < QGRAFT_LICENCE_MIT || input.licence > QGRAFT_LICENCE_OTHER_APPROVED)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else
        {
            setMemory(locals.q, 0);
            locals.q.maxFileSize = QGRAFT_SHARD_MAX_SIZE;
            locals.q.mode = OI::ContentRead::Mode::size;
            locals.oracleFees = OI::ContentRead::getQueryFee(locals.q) * (sint64)input.shardCount;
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

        output.modelId = state.get().modelCount;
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
        state.mut().modelCount++;
        state.mut().heldDeposits += locals.m.deposit;

        for (locals.i = 0; locals.i < input.shardCount; locals.i++)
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

    typedef OracleNotificationInput<OI::ContentRead> NotifyContentRead_input;
    typedef NoData NotifyContentRead_output;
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

    struct RegisterNode_input {};
    struct RegisterNode_output { uint32 returnCode; uint64 nodeIndex; };
    struct RegisterNode_locals { Node n; uint64 idx; };
    PUBLIC_PROCEDURE_WITH_LOCALS(RegisterNode)
    {
        if (state.get().nodeByOwner.get(qpi.invocator(), locals.idx))
        {
            locals.n = state.get().nodes.get(locals.idx - 1);       // top up an existing bond
            locals.n.bond += qpi.invocationReward();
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
        if (qpi.invocationReward() < state.get().minBond || state.get().nodeCount >= QGRAFT_MAX_NODES)
        {
            output.returnCode = (qpi.invocationReward() < state.get().minBond) ? QGRAFT_ERR_PAYMENT : QGRAFT_ERR_FULL;
            if (qpi.invocationReward() > 0)
            {
                qpi.transfer(qpi.invocator(), qpi.invocationReward());
            }
            return;
        }
        locals.n.owner = qpi.invocator();
        locals.n.bond = qpi.invocationReward();
        locals.n.checkBps = state.get().newNodeCheckBps;
        locals.n.status = QGRAFT_NODE_ACTIVE;
        output.nodeIndex = state.get().nodeCount;
        state.mut().nodes.set(output.nodeIndex, locals.n);
        state.mut().nodeByOwner.set(qpi.invocator(), output.nodeIndex + 1);
        state.mut().nodeCount++;
        state.mut().activeNodes++;
        state.mut().heldBonds += locals.n.bond;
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

    // Start leaving. The bond is released only after every answer could still be checked.
    struct ExitNode_input {};
    struct ExitNode_output { uint32 returnCode; sint64 released; };
    struct ExitNode_locals { Node n; uint64 idx; };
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
        if (locals.n.status == QGRAFT_NODE_ACTIVE)
        {
            locals.n.status = QGRAFT_NODE_EXITING;
            locals.n.exitTick = qpi.tick() + QGRAFT_ANSWER_DEADLINE_TICKS + QGRAFT_CHECK_WINDOW_TICKS;
            state.mut().activeNodes--;
        }
        else if (locals.n.status == QGRAFT_NODE_EXITING && qpi.tick() >= locals.n.exitTick && locals.n.bond > 0)
        {
            output.released = locals.n.bond;
            qpi.transfer(locals.n.owner, locals.n.bond);
            state.mut().heldBonds -= locals.n.bond;
            locals.n.bond = 0;
        }
        else
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
        }
        state.mut().nodes.set(locals.idx - 1, locals.n);
    }

    // ------------------------------------------------------------------------ inference

    // Ask for an answer from a chosen model (and optionally one of its lineages).
    // invocationReward = escrow: max(minFee, maxPrice * maxTokens / 1000), plus the HttpRead
    // fee if useOracle is set (destroyed by QUERY_ORACLE). Unused escrow is refunded.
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
        Request req;
        Lineage lin;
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
            locals.oracleFee = input.useOracle ? OI::HttpRead::getQueryFee(input.oracleQuery) : 0;
            if (qpi.invocationReward() < locals.escrow + locals.oracleFee)
            {
                output.returnCode = QGRAFT_ERR_PAYMENT;
            }
            locals.slot = mod<uint64>(state.get().nextRequestId, QGRAFT_MAX_REQUESTS);
            locals.req = state.get().requests.get(locals.slot);
            if (output.returnCode == QGRAFT_OK && locals.req.requestId != 0
                && (locals.req.status == QGRAFT_REQ_AWAITING_DATA || locals.req.status == QGRAFT_REQ_ASSIGNED
                    || locals.req.status == QGRAFT_REQ_PEER_CHECK || locals.req.status == QGRAFT_REQ_CHECKING
                    || locals.req.status == QGRAFT_REQ_DISPUTED))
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
        locals.req.requestId = state.get().nextRequestId;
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
        locals.req.checkerIndex = QGRAFT_NONE;
        output.requestId = locals.req.requestId;
        state.mut().nextRequestId++;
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

    typedef OracleNotificationInput<OI::HttpRead> NotifyHttpRead_input;
    typedef NoData NotifyHttpRead_output;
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

    // The assigned node commits its answer hash and token count. The requester pays the
    // node's ask for the tokens produced; the fee is split and the rest of the escrow refunded.
    // A random sample is opened for a peer re-run.
    struct SubmitAnswer_input { uint64 requestId; id outputHash; uint64 outputTokens; };
    struct SubmitAnswer_output { uint32 returnCode; sint64 charged; bit sampled; };
    struct SubmitAnswer_locals
    {
        uint64 slot;
        Request req;
        Node n;
        Model m;
        Lineage lin;
        OutputCommitData oc;
        sint64 charge;
        sint64 toNode;
        sint64 toVerifiers;
        sint64 toRoyalty;
        sint64 toCreator;
        sint64 toBurn;
        sint64 toShareholders;
        SampleEntropy e;
        id h;
        PickNode_input pickIn;
        PickNode_output pickOut;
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

        // the commitment covers the answer AND the token count billed
        locals.oc.outputHash = input.outputHash;
        locals.oc.outputTokens = input.outputTokens;
        locals.req.outputCommit = qpi.K12(locals.oc);
        locals.req.outputTokens = input.outputTokens;

        // bill the tokens actually produced at the node's ask; refund the rest of the escrow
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

        // fee split: node, verifiers, lineage royalty, model creator, burn (part to shareholders)
        locals.m = state.get().models.get(locals.req.modelId);
        locals.toNode = div<sint64>(locals.charge * state.get().nodeBps, 10000LL);
        locals.toVerifiers = div<sint64>(locals.charge * state.get().verifierBps, 10000LL);
        locals.toRoyalty = (locals.req.lineageId != QGRAFT_NO_LINEAGE) ? div<sint64>(locals.charge * state.get().royaltyBps, 10000LL) : 0;
        locals.toCreator = div<sint64>(locals.charge * locals.m.creatorBps, 10000LL);
        locals.toBurn = locals.charge - locals.toNode - locals.toVerifiers - locals.toRoyalty - locals.toCreator;
        locals.toShareholders = div<sint64>(locals.toBurn * state.get().shareholderBps, 10000LL);
        locals.toBurn -= locals.toShareholders;

        qpi.transfer(locals.n.owner, locals.toNode);
        if (locals.toCreator > 0)
        {
            qpi.transfer(locals.m.creator, locals.toCreator);
        }
        if (locals.toRoyalty > 0)
        {
            locals.lin = state.get().lineages.get(locals.req.lineageId);
            locals.lin.royaltyPool += locals.toRoyalty;
            locals.lin.requestsServed++;
            state.mut().lineages.set(locals.req.lineageId, locals.lin);
        }
        state.mut().dividendPool += locals.toShareholders;
        if (locals.toBurn > 0)
        {
            qpi.burn(locals.toBurn);
            state.mut().totalBurned += locals.toBurn;
        }
        locals.n.served++;
        state.mut().nodes.set(locals.req.nodeIndex, locals.n);

        // sampling. TODO(review): draw the sample one tick after settlement, so a node can't
        // choose its submission tick to dodge checks.
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.salt = locals.req.outputCommit;
        locals.e.a = input.requestId;
        locals.h = qpi.K12(locals.e);
        if ((sint64)mod<uint64>(locals.h.u64._0, 10000ULL) < locals.n.checkBps)
        {
            output.sampled = true;
            locals.pickIn.modelId = locals.req.modelId;
            locals.pickIn.maxPrice = 0x7FFFFFFFFFFFFFFFLL;     // any price: checking, not buying
            locals.pickIn.exclude = locals.req.nodeIndex;
            locals.pickIn.salt = input.requestId ^ 0x5EEDULL;
            CALL(PickNode, locals.pickIn, locals.pickOut);
            if (locals.pickOut.ok)
            {
                // peer check first: the verifier share is held for the peer
                locals.req.status = QGRAFT_REQ_PEER_CHECK;
                locals.req.checkerIndex = locals.pickOut.nodeIndex;
                locals.req.checkReward = locals.toVerifiers;
                locals.req.checkUntilTick = qpi.tick() + QGRAFT_PEER_WINDOW_TICKS;
            }
            else
            {
                // no other host of this model: computors check directly
                locals.req.status = QGRAFT_REQ_CHECKING;
                locals.req.checkUntilTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
                state.mut().verifierPool += locals.toVerifiers;
            }
        }
        else
        {
            locals.req.status = QGRAFT_REQ_SETTLED;
            state.mut().verifierPool += locals.toVerifiers;
        }
        state.mut().requests.set(locals.slot, locals.req);
    }

    // The randomly picked peer reports the output commitment it got by re-running the request.
    struct PeerCheck_input { uint64 requestId; id outputCommit; };
    struct PeerCheck_output { uint32 returnCode; bit agreed; };
    struct PeerCheck_locals { uint64 slot; Request req; Node server; Node peer; };
    PUBLIC_PROCEDURE_WITH_LOCALS(PeerCheck)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
        }
        locals.slot = mod<uint64>(input.requestId, QGRAFT_MAX_REQUESTS);
        locals.req = state.get().requests.get(locals.slot);
        if (locals.req.requestId != input.requestId || locals.req.status != QGRAFT_REQ_PEER_CHECK
            || qpi.tick() > locals.req.checkUntilTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }
        locals.peer = state.get().nodes.get(locals.req.checkerIndex);
        if (locals.peer.owner != qpi.invocator())
        {
            output.returnCode = QGRAFT_ERR_NOT_ALLOWED;
            return;
        }
        locals.peer.peerChecks++;
        if (input.outputCommit == locals.req.outputCommit)
        {
            // agreement: verified, the peer is paid, the server's check rate decays
            output.agreed = true;
            locals.req.status = QGRAFT_REQ_VERIFIED;
            qpi.transfer(locals.peer.owner, locals.req.checkReward);
            locals.peer.peerEarnings += locals.req.checkReward;
            locals.req.checkReward = 0;
            locals.server = state.get().nodes.get(locals.req.nodeIndex);
            locals.server.passed++;
            locals.server.checkBps = div<sint64>(locals.server.checkBps * 3LL, 4LL);
            if (locals.server.checkBps < state.get().baseCheckBps)
            {
                locals.server.checkBps = state.get().baseCheckBps;
            }
            state.mut().nodes.set(locals.req.nodeIndex, locals.server);
        }
        else
        {
            // disagreement: computors decide; whoever is wrong is slashed
            locals.req.status = QGRAFT_REQ_DISPUTED;
            locals.req.peerCommit = input.outputCommit;
            locals.req.checkUntilTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
        }
        state.mut().nodes.set(locals.req.checkerIndex, locals.peer);
        state.mut().requests.set(locals.slot, locals.req);
    }

    // Anyone may expire a request the node didn't answer in time: full refund, small penalty.
    struct ExpireRequest_input { uint64 requestId; };
    struct ExpireRequest_output { uint32 returnCode; };
    struct ExpireRequest_locals { uint64 slot; Request req; Slash_input sIn; Slash_output sOut; };
    PUBLIC_PROCEDURE_WITH_LOCALS(ExpireRequest)
    {
        if (qpi.invocationReward() > 0)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward());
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
        locals.sIn.amount = state.get().minFee;                  // liveness penalty
        CALL(Slash, locals.sIn, locals.sOut);
        if (locals.sOut.slashed > 0)
        {
            qpi.burn(locals.sOut.slashed);
            state.mut().totalBurned += locals.sOut.slashed;
        }
        locals.req.escrow = 0;
        state.mut().requests.set(locals.slot, locals.req);
    }

    // Computors attest the output commitment they got by re-running a request. Accepted for
    // requests with no peer (CHECKING), disputed ones, and peer checks whose peer went silent.
    struct AttestCheck_input { uint64 requestId; uint32 computorIndex; id outputCommit; };
    struct AttestCheck_output { uint32 returnCode; bit decided; bit serverWasRight; };
    struct AttestCheck_locals
    {
        IsComputor_input isIn;
        IsComputor_output isOut;
        CastVote_input voteIn;
        CastVote_output voteOut;
        Slash_input sIn;
        Slash_output sOut;
        uint64 slot;
        Request req;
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
        locals.slot = mod<uint64>(input.requestId, QGRAFT_MAX_REQUESTS);
        locals.req = state.get().requests.get(locals.slot);
        if (locals.req.requestId != input.requestId)
        {
            output.returnCode = QGRAFT_ERR_NOT_FOUND;
            return;
        }
        if (locals.req.status == QGRAFT_REQ_PEER_CHECK && qpi.tick() > locals.req.checkUntilTick)
        {
            // the peer went silent: computors take over; its held reward goes to the pool
            // TODO(review): penalise silent peers lightly so peer duty isn't ignored
            state.mut().verifierPool += locals.req.checkReward;
            locals.req.checkReward = 0;
            locals.req.status = QGRAFT_REQ_CHECKING;
            locals.req.checkUntilTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
            state.mut().requests.set(locals.slot, locals.req);
        }
        if ((locals.req.status != QGRAFT_REQ_CHECKING && locals.req.status != QGRAFT_REQ_DISPUTED)
            || qpi.tick() > locals.req.checkUntilTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }

        locals.voteIn.kind = QGRAFT_VOTE_CHECK;
        locals.voteIn.subjectId = input.requestId;
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.outputCommit;
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (!locals.voteOut.decidedNow)
        {
            return;
        }
        output.decided = true;

        if (locals.voteOut.value == locals.req.outputCommit)
        {
            // the server was right; a disputing peer lied and is slashed
            output.serverWasRight = true;
            locals.req.status = QGRAFT_REQ_VERIFIED;
            locals.n = state.get().nodes.get(locals.req.nodeIndex);
            locals.n.passed++;
            state.mut().nodes.set(locals.req.nodeIndex, locals.n);
            if (locals.req.checkerIndex != QGRAFT_NONE && locals.req.peerCommit != NULL_ID)
            {
                locals.sIn.nodeIndex = locals.req.checkerIndex;
                locals.sIn.amount = locals.req.charged * state.get().slashMultiple;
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
            // the server was wrong: slash it, refund the requester, reward an honest peer
            locals.req.status = QGRAFT_REQ_SLASHED;
            locals.sIn.nodeIndex = locals.req.nodeIndex;
            locals.sIn.amount = locals.req.charged * state.get().slashMultiple;
            CALL(Slash, locals.sIn, locals.sOut);
            locals.rest = locals.sOut.slashed;
            if (locals.rest >= locals.req.charged)
            {
                qpi.transfer(locals.req.requester, locals.req.charged);
                locals.rest -= locals.req.charged;
            }
            if (locals.req.checkerIndex != QGRAFT_NONE && locals.voteOut.value == locals.req.peerCommit)
            {
                locals.bounty = div<sint64>(locals.rest, 2LL);  // the peer that caught it earns half
                qpi.transfer(state.get().nodes.get(locals.req.checkerIndex).owner, locals.bounty + locals.req.checkReward);
                locals.rest -= locals.bounty;
                locals.req.checkReward = 0;
            }
            if (locals.rest > 0)
            {
                qpi.burn(locals.rest);
                state.mut().totalBurned += locals.rest;
            }
        }
        if (locals.req.checkReward > 0)
        {
            state.mut().verifierPool += locals.req.checkReward;
            locals.req.checkReward = 0;
        }
        state.mut().requests.set(locals.slot, locals.req);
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
        locals.voteIn.subjectId = input.submissionId;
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

    // ------------------------------------------------------------------------ shareholder proposals

    typedef ProposalDataYesNo SetShareholderProposal_input;
    typedef uint16 SetShareholderProposal_output;
    struct SetShareholderProposal_locals { bit valid; uint64 variable; sint64 value; uint64 modelId; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SetShareholderProposal)
    {
        locals.valid = qpi.invocationReward() >= state.get().proposalFee;
        if (locals.valid && input.epoch != 0)
        {
            locals.variable = input.data.variableOptions.variable;
            locals.value = input.data.variableOptions.value;
            locals.valid = input.type == ProposalTypes::VariableYesNo
                && locals.variable >= QGRAFT_VAR_ACTIVATE_MODEL && locals.variable <= QGRAFT_VAR_SLASH_MULTIPLE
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
                     || locals.variable == QGRAFT_VAR_BASE_CHECK_BPS))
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
        state.mut().proposalFee = 1000000;
        state.mut().nextRequestId = 1;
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
    };
    BEGIN_EPOCH_WITH_LOCALS()
    {
        if (state.get().activeModels == 0)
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
        // fee paid from the contract's balance (topped up from the dividend share by vote)
        locals.queryId = QUERY_ORACLE(OI::ContentRead, locals.q, NotifyContentRead, QGRAFT_ORACLE_TIMEOUT_MS);
        if (locals.queryId >= 0)
        {
            state.mut().contentQueryToShard.set(locals.queryId, locals.modelId * 64 + locals.shard);
        }
    }

    struct END_EPOCH_locals
    {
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
    };
    END_EPOCH_WITH_LOCALS()
    {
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
            else if (locals.variable == QGRAFT_VAR_SHAREHOLDER_BPS && locals.value >= 0 && locals.value <= 10000)
            {
                state.mut().shareholderBps = locals.value;
            }
            // splits must leave room for the largest creator royalty
            else if (locals.variable == QGRAFT_VAR_NODE_BPS && locals.value >= 0
                     && locals.value + state.get().verifierBps + state.get().royaltyBps + QGRAFT_MAX_CREATOR_BPS <= 10000)
            {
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
                qpi.transfer(locals.s.miner, locals.s.deposit);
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

        REGISTER_USER_PROCEDURE(ProposeModel, 1);
        REGISTER_USER_PROCEDURE(RegisterNode, 2);
        REGISTER_USER_PROCEDURE(SetHosting, 3);
        REGISTER_USER_PROCEDURE(ExitNode, 4);
        REGISTER_USER_PROCEDURE(RequestInference, 5);
        REGISTER_USER_PROCEDURE(SubmitAnswer, 6);
        REGISTER_USER_PROCEDURE(PeerCheck, 7);
        REGISTER_USER_PROCEDURE(ExpireRequest, 8);
        REGISTER_USER_PROCEDURE(AttestCheck, 9);
        REGISTER_USER_PROCEDURE(CommitHiddenTests, 10);
        REGISTER_USER_PROCEDURE(SubmitLineage, 11);
        REGISTER_USER_PROCEDURE(RevealHiddenTests, 12);
        REGISTER_USER_PROCEDURE(AttestChampion, 13);
        REGISTER_USER_PROCEDURE(AttestEvolution, 14);

        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyContentRead);
        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyHttpRead);
    }
};
