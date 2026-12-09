using namespace QPI;

// ============================================================================================
// QGraft: verifiable AI inference market (contract sketch)
// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 0racl-lab
//
// STATUS: design sketch. Not compiled against qubic/core, not reviewed, not deployed.
// It follows the conventions of qubic/core contracts and of FeedRegistry.h in
// 0racl-lab/qubic-oracle-designs, and assumes these oracle interfaces are live:
//   - OI::ContentRead  (read a file by SHA-256: size / byte range / JSON field, max 64 MiB)
//   - OI::HttpRead     (one value from an approved web API, pinned to a timestamp)
//
// WHAT LIVES HERE (on-chain)            WHAT DOES NOT (off-chain)
//   model identity (shard hashes)         model weights (fetched by hash, ContentRead-checked)
//   evolved lineages (seed lists)         prompts and answers (only their hashes are stored)
//   escrow, fee split, bonds, slashing    the inference itself (bonded nodes, CPU only)
//   computor attestations (quorum 451)    evolution search (miners)
//
// FLOWS
//   Model:     ProposeModel(shard hashes) -> ContentRead size check per shard -> CANDIDATE
//              -> shareholder vote "activate model N" -> ACTIVE (one active model at a time).
//              BEGIN_EPOCH re-checks one random shard of the active model each epoch.
//   Inference: RequestInference(promptHash, lineage, fee [, HttpRead query])
//              -> [optional HttpRead snapshot, hash locked into the input]
//              -> node picked by tick entropy -> SubmitAnswer(outputHash) -> fee split
//              -> random sample opened for computor re-runs -> AttestCheck (quorum)
//              -> mismatch: node bond slashed, requester refunded.
//   Evolution: computors CommitHiddenTests(hash) (quorum) -> miners SubmitLineage(seeds)
//              -> RevealHiddenTests(secret) -> computors AttestEvolution(score) (quorum)
//              -> END_EPOCH: best verified submission that beats the champion is grafted on.
//              Seed authors earn royalties every time their lineage answers a request.
//
// FEES (illustrative, all changeable by shareholder vote)
//   request fee: 60% serving node, 10% verifier pool (paid to attesting computors),
//                10% royalty pool of the lineage, 20% burn (part may go to shareholders).
//   Oracle query fees are paid by the requester ON TOP and are destroyed by QUERY_ORACLE
//   (Qubic burns oracle fees; oracle-machine operators earn through computor revenue).
//   IPO proceeds are burned too, so development and model training are funded elsewhere.
// ============================================================================================

constexpr uint64 QGRAFT_CONTRACT_ASSET_NAME = 92660720355153;   // "QGRAFT"
constexpr uint32 QGRAFT_PROPOSAL_SLOTS = 16;
constexpr uint32 QGRAFT_QUORUM = 451;
constexpr uint32 QGRAFT_COMPUTORS = 676;

constexpr uint64 QGRAFT_MAX_MODELS = 16;
constexpr uint64 QGRAFT_MAX_SHARDS = 32;           // 32 x 64 MiB = 2 GiB per model
constexpr uint64 QGRAFT_SHARD_MAX_SIZE = 67108864; // ContentRead MAX_FILE_SIZE
constexpr uint64 QGRAFT_MAX_LINEAGES = 8;          // e.g. maths, code, contracts, chat, ...
constexpr uint64 QGRAFT_MAX_SEEDS = 512;           // per lineage
constexpr uint64 QGRAFT_MAX_SUBMIT_SEEDS = 32;     // per submission
constexpr uint64 QGRAFT_MAX_SUBMISSIONS = 256;     // per epoch
constexpr uint64 QGRAFT_MAX_NODES = 1024;
constexpr uint64 QGRAFT_MAX_REQUESTS = 4096;       // ring
constexpr uint64 QGRAFT_MAX_VOTES = 2048;          // ring of open quorum votes
constexpr uint64 QGRAFT_VOTE_CANDIDATES = 4;       // distinct values tracked per vote

constexpr uint32 QGRAFT_ORACLE_TIMEOUT_MS = 60000;
constexpr uint32 QGRAFT_ANSWER_DEADLINE_TICKS = 30;
constexpr uint32 QGRAFT_CHECK_WINDOW_TICKS = 600;

// defaults (shareholder-adjustable)
constexpr sint64 QGRAFT_DEFAULT_FEE_PER_TOKEN = 10;
constexpr sint64 QGRAFT_DEFAULT_MIN_FEE = 1000;
constexpr sint64 QGRAFT_DEFAULT_MIN_BOND = 100000000;     // node bond
constexpr sint64 QGRAFT_DEFAULT_SUBMIT_DEPOSIT = 1000000; // evolution submission (anti-spam)
constexpr sint64 QGRAFT_DEFAULT_MODEL_DEPOSIT = 1000000000;
constexpr sint64 QGRAFT_DEFAULT_NODE_BPS = 6000;
constexpr sint64 QGRAFT_DEFAULT_VERIFIER_BPS = 1000;
constexpr sint64 QGRAFT_DEFAULT_ROYALTY_BPS = 1000;      // burn = the rest
constexpr sint64 QGRAFT_DEFAULT_SHAREHOLDER_BPS = 0;     // share of the burn part paid as dividends
constexpr sint64 QGRAFT_DEFAULT_BASE_CHECK_BPS = 500;    // 5% of answers re-run
constexpr sint64 QGRAFT_DEFAULT_NEW_NODE_CHECK_BPS = 5000;
constexpr sint64 QGRAFT_DEFAULT_SLASH_MULTIPLE = 50;     // slash = 50 x fee (must exceed 1 / check rate)

// proposal variables
constexpr uint64 QGRAFT_VAR_ACTIVATE_MODEL = 1;
constexpr uint64 QGRAFT_VAR_FEE_PER_TOKEN = 2;
constexpr uint64 QGRAFT_VAR_MIN_BOND = 3;
constexpr uint64 QGRAFT_VAR_NODE_BPS = 4;
constexpr uint64 QGRAFT_VAR_VERIFIER_BPS = 5;
constexpr uint64 QGRAFT_VAR_ROYALTY_BPS = 6;
constexpr uint64 QGRAFT_VAR_SHAREHOLDER_BPS = 7;
constexpr uint64 QGRAFT_VAR_BASE_CHECK_BPS = 8;
constexpr uint64 QGRAFT_VAR_SLASH_MULTIPLE = 9;
constexpr uint64 QGRAFT_VAR_OPEN_LINEAGE = 10;

// statuses
constexpr uint32 QGRAFT_MODEL_VERIFYING = 1;
constexpr uint32 QGRAFT_MODEL_CANDIDATE = 2;
constexpr uint32 QGRAFT_MODEL_ACTIVE = 3;
constexpr uint32 QGRAFT_MODEL_RETIRED = 4;
constexpr uint32 QGRAFT_MODEL_FAILED = 5;

constexpr uint32 QGRAFT_NODE_ACTIVE = 1;
constexpr uint32 QGRAFT_NODE_EXITING = 2;
constexpr uint32 QGRAFT_NODE_SUSPENDED = 3;

constexpr uint32 QGRAFT_REQ_AWAITING_DATA = 1;
constexpr uint32 QGRAFT_REQ_ASSIGNED = 2;
constexpr uint32 QGRAFT_REQ_SETTLED = 3;
constexpr uint32 QGRAFT_REQ_CHECKING = 4;
constexpr uint32 QGRAFT_REQ_VERIFIED = 5;
constexpr uint32 QGRAFT_REQ_SLASHED = 6;
constexpr uint32 QGRAFT_REQ_REFUNDED = 7;

constexpr uint32 QGRAFT_SUB_OPEN = 1;
constexpr uint32 QGRAFT_SUB_VERIFIED = 2;
constexpr uint32 QGRAFT_SUB_REJECTED = 3;
constexpr uint32 QGRAFT_SUB_GRAFTED = 4;

constexpr uint64 QGRAFT_VOTE_CHECK = 1;
constexpr uint64 QGRAFT_VOTE_TEST_COMMIT = 2;
constexpr uint64 QGRAFT_VOTE_EVOLUTION = 3;

// return codes
constexpr uint32 QGRAFT_OK = 0;
constexpr uint32 QGRAFT_ERR_PAYMENT = 1;
constexpr uint32 QGRAFT_ERR_BAD_INPUT = 2;
constexpr uint32 QGRAFT_ERR_NOT_FOUND = 3;
constexpr uint32 QGRAFT_ERR_NOT_ALLOWED = 4;
constexpr uint32 QGRAFT_ERR_FULL = 5;
constexpr uint32 QGRAFT_ERR_NO_MODEL = 6;
constexpr uint32 QGRAFT_ERR_NO_NODES = 7;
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

    // A base model: the weights are split into shards of at most 64 MiB so each one can be
    // checked by ContentRead. Inference nodes download the shards by hash from IPFS, Arweave
    // or mirrors and accept only bytes that match.
    struct Model
    {
        Array<id, QGRAFT_MAX_SHARDS> shardSha256;   // SHA-256 of each shard, in order
        id specHash;                                // K12 of the inference spec (tokenizer, kernels, decoding)
        id proposer;
        sint64 deposit;
        uint64 shardCount;
        uint64 shardsVerified;                      // bit i = shard i confirmed available
        uint32 status;
        uint16 proposedEpoch;
        uint16 failedChecks;                        // consecutive epochs a random shard was NOT_FOUND
    };

    // A specialist lineage: the active base model plus an ordered list of seeds. Each seed
    // expands deterministically into a few trit flips (see evolve.py in this repo).
    struct Lineage
    {
        Array<uint64, QGRAFT_MAX_SEEDS> seeds;
        Array<id, QGRAFT_MAX_SEEDS> seedAuthor;     // who mined each seed (royalties)
        uint64 seedCount;
        uint64 championScore;                       // last verified hidden-test score (parts per million)
        id testCommit;                              // this epoch's hidden-test commitment (quorum-agreed)
        sint64 royaltyPool;                         // accrued this epoch, paid at END_EPOCH
        uint64 requestsServed;
        uint8 open;                                 // accepting requests and submissions
        uint8 revealed;                             // hidden tests revealed this epoch
    };

    struct Node
    {
        id owner;
        sint64 bond;
        sint64 checkBps;                            // this node's current sampling rate
        uint64 served;
        uint64 passed;
        uint64 failed;
        uint32 status;
        uint32 exitTick;                            // bond released after the check window
    };

    struct Request
    {
        uint64 requestId;                           // 0 = empty slot
        id requester;
        id promptHash;                              // prompt itself is sent off-chain to the node
        id inputHash;                               // K12 of everything the answer depends on
        id outputHash;                              // committed by the node at settlement
        id oracleReplyHash;                         // K12 of the HttpRead reply, or zero
        sint64 fee;
        sint64 oracleQueryId;
        uint64 lineageId;
        uint64 lineageSeedCount;                    // lineage snapshot: seeds 0..count-1 apply
        uint64 modelId;
        uint64 maxTokens;
        uint64 nodeIndex;
        uint32 status;
        uint32 deadlineTick;
        uint32 checkUntilTick;
        uint32 reserved;
    };

    struct Submission
    {
        Array<uint64, QGRAFT_MAX_SUBMIT_SEEDS> seeds;  // appended to the champion lineage
        id miner;
        sint64 deposit;
        uint64 lineageId;
        uint64 baseSeedCount;                       // champion length it was mined on
        uint64 seedCount;
        uint64 claimedPracticeScore;
        uint64 hiddenScore;                         // quorum-agreed, parts per million
        uint32 status;
        uint16 epoch;
        uint8 guardOk;                              // passed guard + safety tests
        uint8 reserved;
    };

    // A quorum vote among computors. Up to 4 distinct values are tracked; the first to reach
    // 451 agreeing computors decides. Each value carries a small payload (e.g. a score).
    struct Vote
    {
        id subject;                                 // K12 of (kind, subjectId)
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

    struct VoteSubject
    {
        uint64 kind;
        uint64 subjectId;
    };

    // everything an answer depends on; its K12 is the request's inputHash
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

    struct SampleEntropy
    {
        id digest;
        id outputHash;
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
        Array<uint32, 1024> attestCount;            // per computor index, this epoch (verifier pay)
        HashMap<id, uint64, QGRAFT_MAX_VOTES> voteSlot;                  // subject -> slot
        HashMap<sint64, uint64, QGRAFT_MAX_REQUESTS> httpQueryToRequest;  // HttpRead query -> requestId
        HashMap<sint64, uint64, 1024> contentQueryToShard;               // ContentRead query -> model*64+shard
        HashMap<id, uint64, QGRAFT_MAX_NODES> nodeByOwner;                // owner -> index + 1

        uint64 modelCount;
        uint64 activeModel;                         // model index + 1, 0 = none
        uint64 nodeCount;
        uint64 activeNodes;
        uint64 nextRequestId;
        uint64 submissionCount;                     // this epoch
        uint64 nextVote;
        uint64 totalAttests;                        // this epoch

        sint64 feePerToken;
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

        sint64 verifierPool;                        // paid to attesting computors at END_EPOCH
        sint64 dividendPool;                        // paid to shareholders at END_EPOCH
        sint64 heldEscrow;                          // fees of requests not yet settled
        sint64 heldBonds;
        sint64 heldDeposits;
        sint64 totalBurned;
        sint64 totalSlashed;
    };

    // ------------------------------------------------------------------------ helpers

    // Is the invocator the computor at this index? (computor index passed in, checked here)
    struct IsComputor_input { uint32 computorIndex; id who; };
    struct IsComputor_output { bit ok; };
    PRIVATE_FUNCTION(IsComputor)
    {
        output.ok = input.computorIndex < QGRAFT_COMPUTORS && qpi.computor(input.computorIndex) == input.who;
    }

    // Record one computor's vote; report when a value reaches the quorum.
    struct CastVote_input
    {
        uint64 kind;
        uint64 subjectId;
        uint32 computorIndex;
        id value;
        uint64 payload;
    };
    struct CastVote_output
    {
        uint32 returnCode;
        bit decidedNow;                             // this vote completed the quorum
        id value;
        uint64 payload;
    };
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
            // open a new vote in the ring (an old, finished vote in that slot is dropped)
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
                // too many different answers: this computor's vote is recorded but can't win
                state.mut().votes.set(locals.slot, locals.v);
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

        // verifier pay is proportional to attestations made
        state.mut().attestCount.set(input.computorIndex, state.get().attestCount.get(input.computorIndex) + 1);
        state.mut().totalAttests++;
        output.returnCode = QGRAFT_OK;
    }

    // Pick an active node from tick entropy. Nobody chooses which requests they serve.
    struct PickNode_input { uint64 requestId; };
    struct PickNode_output { bit ok; uint64 nodeIndex; };
    struct PickNode_locals
    {
        SampleEntropy e;
        id h;
        uint64 target;
        uint64 seen;
        uint64 i;
    };
    PRIVATE_FUNCTION_WITH_LOCALS(PickNode)
    {
        if (state.get().activeNodes == 0)
        {
            return;
        }
        // TODO(review): confirm the preferred QPI entropy source; previous-tick digests are
        // known to everyone once the tick is final, but not before the request is committed.
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.requestId = input.requestId;
        locals.h = qpi.K12(locals.e);
        locals.target = mod<uint64>(locals.h.u64._0, state.get().activeNodes);
        for (locals.i = 0; locals.i < state.get().nodeCount; locals.i++)
        {
            if (state.get().nodes.get(locals.i).status == QGRAFT_NODE_ACTIVE)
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

    // Fix the inference input and assign a node (after the optional oracle snapshot).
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
        locals.pickIn.requestId = locals.req.requestId;
        CALL(PickNode, locals.pickIn, locals.pickOut);
        if (!locals.pickOut.ok)
        {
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
        locals.req.status = QGRAFT_REQ_ASSIGNED;
        locals.req.deadlineTick = qpi.tick() + QGRAFT_ANSWER_DEADLINE_TICKS;
        state.mut().requests.set(input.slot, locals.req);
        output.ok = true;
    }

    // ------------------------------------------------------------------------ read-only

    struct GetInfo_input {};
    struct GetInfo_output
    {
        uint64 activeModel;
        uint64 activeNodes;
        uint64 nextRequestId;
        sint64 feePerToken;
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
        output.activeModel = state.get().activeModel;
        output.activeNodes = state.get().activeNodes;
        output.nextRequestId = state.get().nextRequestId;
        output.feePerToken = state.get().feePerToken;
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

    // Nodes and checkers call this to rebuild a lineage: base model + seeds 0..seedCount-1.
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

    // Propose a base model by its shard hashes. Each shard's availability is checked through
    // ContentRead (mode size). Activation then needs a shareholder vote.
    struct ProposeModel_input
    {
        Array<id, QGRAFT_MAX_SHARDS> shardSha256;
        id specHash;
        uint64 shardCount;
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
        if (input.shardCount == 0 || input.shardCount > QGRAFT_MAX_SHARDS || state.get().modelCount >= QGRAFT_MAX_MODELS)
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
        locals.m.shardCount = input.shardCount;
        locals.m.proposer = qpi.invocator();
        locals.m.deposit = state.get().modelDeposit;
        locals.m.status = QGRAFT_MODEL_VERIFYING;
        locals.m.proposedEpoch = qpi.epoch();
        state.mut().models.set(output.modelId, locals.m);
        state.mut().modelCount++;
        state.mut().heldDeposits += locals.m.deposit;

        // one ContentRead size check per shard; locator 0 = oracle machines' known mirrors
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
    struct NotifyContentRead_locals
    {
        uint64 key;
        uint64 modelId;
        uint64 shard;
        Model m;
        uint64 allBits;
    };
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
                locals.m.status = QGRAFT_MODEL_CANDIDATE;   // ready for an activation vote
            }
        }
        else if (locals.m.status == QGRAFT_MODEL_ACTIVE)
        {
            // NOT_FOUND means "not available right now": count it, never act on one miss
            locals.m.failedChecks++;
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
            // top up an existing bond
            locals.n = state.get().nodes.get(locals.idx - 1);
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
        locals.n.checkBps = state.get().newNodeCheckBps;   // new nodes are checked often
        locals.n.status = QGRAFT_NODE_ACTIVE;
        output.nodeIndex = state.get().nodeCount;
        state.mut().nodes.set(output.nodeIndex, locals.n);
        state.mut().nodeByOwner.set(qpi.invocator(), output.nodeIndex + 1);
        state.mut().nodeCount++;
        state.mut().activeNodes++;
        state.mut().heldBonds += locals.n.bond;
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

    // Ask for an answer. invocationReward = fee (>= minFee, >= feePerToken * maxTokens)
    // plus the HttpRead fee if useOracle is set (that part is destroyed by QUERY_ORACLE).
    struct RequestInference_input
    {
        id promptHash;
        uint64 lineageId;
        uint64 maxTokens;
        bit useOracle;
        OI::HttpRead::OracleQuery oracleQuery;     // e.g. source frankfurter, a pinned timestamp
    };
    struct RequestInference_output { uint32 returnCode; uint64 requestId; };
    struct RequestInference_locals
    {
        Request req;
        uint64 slot;
        sint64 fee;
        sint64 oracleFee;
        Assign_input assignIn;
        Assign_output assignOut;
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(RequestInference)
    {
        if (state.get().activeModel == 0)
        {
            output.returnCode = QGRAFT_ERR_NO_MODEL;
        }
        else if (input.lineageId >= QGRAFT_MAX_LINEAGES || !state.get().lineages.get(input.lineageId).open || input.maxTokens == 0)
        {
            output.returnCode = QGRAFT_ERR_BAD_INPUT;
        }
        else if (state.get().activeNodes == 0)
        {
            output.returnCode = QGRAFT_ERR_NO_NODES;
        }
        else
        {
            locals.fee = state.get().feePerToken * (sint64)input.maxTokens;
            if (locals.fee < state.get().minFee)
            {
                locals.fee = state.get().minFee;
            }
            locals.oracleFee = input.useOracle ? OI::HttpRead::getQueryFee(input.oracleQuery) : 0;
            if (qpi.invocationReward() < locals.fee + locals.oracleFee)
            {
                output.returnCode = QGRAFT_ERR_PAYMENT;
            }
            locals.slot = mod<uint64>(state.get().nextRequestId, QGRAFT_MAX_REQUESTS);
            locals.req = state.get().requests.get(locals.slot);
            if (output.returnCode == QGRAFT_OK && locals.req.requestId != 0
                && (locals.req.status == QGRAFT_REQ_AWAITING_DATA || locals.req.status == QGRAFT_REQ_ASSIGNED
                    || locals.req.status == QGRAFT_REQ_CHECKING))
            {
                output.returnCode = QGRAFT_ERR_FULL;   // ring slot still in use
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
        locals.req.fee = locals.fee;
        locals.req.lineageId = input.lineageId;
        locals.req.lineageSeedCount = state.get().lineages.get(input.lineageId).seedCount;
        locals.req.modelId = state.get().activeModel - 1;
        locals.req.maxTokens = input.maxTokens;
        locals.req.oracleQueryId = -1;
        output.requestId = locals.req.requestId;
        state.mut().nextRequestId++;
        state.mut().heldEscrow += locals.fee;

        if (input.useOracle)
        {
            // outside data first; its reply hash becomes part of the inference input
            locals.req.oracleQueryId = QUERY_ORACLE(OI::HttpRead, input.oracleQuery, NotifyHttpRead, QGRAFT_ORACLE_TIMEOUT_MS);
            if (locals.req.oracleQueryId < 0)
            {
                state.mut().heldEscrow -= locals.fee;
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
        }

        if (qpi.invocationReward() > locals.fee + locals.oracleFee)
        {
            qpi.transfer(qpi.invocator(), qpi.invocationReward() - locals.fee - locals.oracleFee);
        }
    }

    typedef OracleNotificationInput<OI::HttpRead> NotifyHttpRead_input;
    typedef NoData NotifyHttpRead_output;
    struct NotifyHttpRead_locals
    {
        uint64 requestId;
        uint64 slot;
        Request req;
        Assign_input assignIn;
        Assign_output assignOut;
    };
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
            // lock the snapshot: nodes and checkers fetch the reply by query id and must match this hash
            locals.req.oracleReplyHash = qpi.K12(input.reply);
            state.mut().requests.set(locals.slot, locals.req);
            locals.assignIn.slot = locals.slot;
            CALL(Assign, locals.assignIn, locals.assignOut);
        }
        else
        {
            // no data, no answer: refund the request fee (the oracle fee is already destroyed)
            locals.req.status = QGRAFT_REQ_REFUNDED;
            state.mut().heldEscrow -= locals.req.fee;
            qpi.transfer(locals.req.requester, locals.req.fee);
            state.mut().requests.set(locals.slot, locals.req);
        }
    }

    // The assigned node commits the hash of its answer (the answer goes to the requester
    // off-chain). Settlement pays out at once; a random sample is opened for re-runs.
    struct SubmitAnswer_input { uint64 requestId; id outputHash; };
    struct SubmitAnswer_output { uint32 returnCode; bit sampled; };
    struct SubmitAnswer_locals
    {
        uint64 slot;
        Request req;
        Node n;
        Lineage lin;
        sint64 toNode;
        sint64 toVerifiers;
        sint64 toRoyalty;
        sint64 toBurn;
        sint64 toShareholders;
        SampleEntropy e;
        id h;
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

        locals.req.outputHash = input.outputHash;

        // fee split
        locals.toNode = div<sint64>(locals.req.fee * state.get().nodeBps, 10000LL);
        locals.toVerifiers = div<sint64>(locals.req.fee * state.get().verifierBps, 10000LL);
        locals.toRoyalty = div<sint64>(locals.req.fee * state.get().royaltyBps, 10000LL);
        locals.toBurn = locals.req.fee - locals.toNode - locals.toVerifiers - locals.toRoyalty;
        locals.toShareholders = div<sint64>(locals.toBurn * state.get().shareholderBps, 10000LL);
        locals.toBurn -= locals.toShareholders;

        qpi.transfer(locals.n.owner, locals.toNode);
        state.mut().verifierPool += locals.toVerifiers;
        state.mut().dividendPool += locals.toShareholders;
        locals.lin = state.get().lineages.get(locals.req.lineageId);
        locals.lin.royaltyPool += locals.toRoyalty;
        locals.lin.requestsServed++;
        state.mut().lineages.set(locals.req.lineageId, locals.lin);
        if (locals.toBurn > 0)
        {
            qpi.burn(locals.toBurn);
            state.mut().totalBurned += locals.toBurn;
        }
        state.mut().heldEscrow -= locals.req.fee;
        locals.n.served++;

        // sampling: entropy the node could not know when the request was committed
        // TODO(review): a node can choose which tick to submit in; deciding the sample one tick
        // later (e.g. in END_TICK over newly settled requests) closes that gap.
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.outputHash = input.outputHash;
        locals.e.requestId = input.requestId;
        locals.h = qpi.K12(locals.e);
        if ((sint64)mod<uint64>(locals.h.u64._0, 10000ULL) < locals.n.checkBps)
        {
            locals.req.status = QGRAFT_REQ_CHECKING;
            locals.req.checkUntilTick = qpi.tick() + QGRAFT_CHECK_WINDOW_TICKS;
            output.sampled = true;
        }
        else
        {
            locals.req.status = QGRAFT_REQ_SETTLED;
        }
        state.mut().nodes.set(locals.req.nodeIndex, locals.n);
        state.mut().requests.set(locals.slot, locals.req);
    }

    // Anyone may expire a request the node didn't answer in time: full refund, small penalty.
    struct ExpireRequest_input { uint64 requestId; };
    struct ExpireRequest_output { uint32 returnCode; };
    struct ExpireRequest_locals { uint64 slot; Request req; Node n; sint64 penalty; };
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
        state.mut().heldEscrow -= locals.req.fee;
        qpi.transfer(locals.req.requester, locals.req.fee);

        locals.n = state.get().nodes.get(locals.req.nodeIndex);
        locals.penalty = locals.req.fee;                     // liveness penalty: one fee
        if (locals.penalty > locals.n.bond)
        {
            locals.penalty = locals.n.bond;
        }
        locals.n.bond -= locals.penalty;
        state.mut().heldBonds -= locals.penalty;
        if (locals.penalty > 0)
        {
            qpi.burn(locals.penalty);
            state.mut().totalBurned += locals.penalty;
        }
        if (locals.n.status == QGRAFT_NODE_ACTIVE && locals.n.bond < state.get().minBond)
        {
            locals.n.status = QGRAFT_NODE_SUSPENDED;
            state.mut().activeNodes--;
        }
        state.mut().nodes.set(locals.req.nodeIndex, locals.n);
        state.mut().requests.set(locals.slot, locals.req);
    }

    // A computor re-ran a sampled request (input from GetRequest, prompt from the requester's
    // published payload or the node) and attests the output hash it got.
    struct AttestCheck_input { uint64 requestId; uint32 computorIndex; id outputHash; };
    struct AttestCheck_output { uint32 returnCode; bit decided; bit nodeWasRight; };
    struct AttestCheck_locals
    {
        IsComputor_input isIn;
        IsComputor_output isOut;
        CastVote_input voteIn;
        CastVote_output voteOut;
        uint64 slot;
        Request req;
        Node n;
        sint64 slash;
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
        if (locals.req.requestId != input.requestId || locals.req.status != QGRAFT_REQ_CHECKING || qpi.tick() > locals.req.checkUntilTick)
        {
            output.returnCode = QGRAFT_ERR_WRONG_STATE;
            return;
        }

        locals.voteIn.kind = QGRAFT_VOTE_CHECK;
        locals.voteIn.subjectId = input.requestId;
        locals.voteIn.computorIndex = input.computorIndex;
        locals.voteIn.value = input.outputHash;
        CALL(CastVote, locals.voteIn, locals.voteOut);
        output.returnCode = locals.voteOut.returnCode;
        if (!locals.voteOut.decidedNow)
        {
            return;
        }

        output.decided = true;
        locals.n = state.get().nodes.get(locals.req.nodeIndex);
        if (locals.voteOut.value == locals.req.outputHash)
        {
            // honest: the node's sampling rate decays towards the base rate
            output.nodeWasRight = true;
            locals.req.status = QGRAFT_REQ_VERIFIED;
            locals.n.passed++;
            locals.n.checkBps = div<sint64>(locals.n.checkBps * 3LL, 4LL);
            if (locals.n.checkBps < state.get().baseCheckBps)
            {
                locals.n.checkBps = state.get().baseCheckBps;
            }
        }
        else
        {
            // cheated or broken: slash, refund the requester, reset the sampling rate
            locals.req.status = QGRAFT_REQ_SLASHED;
            locals.n.failed++;
            locals.n.checkBps = state.get().newNodeCheckBps;
            locals.slash = locals.req.fee * state.get().slashMultiple;
            if (locals.slash > locals.n.bond)
            {
                locals.slash = locals.n.bond;
            }
            locals.n.bond -= locals.slash;
            state.mut().heldBonds -= locals.slash;
            state.mut().totalSlashed += locals.slash;
            if (locals.slash >= locals.req.fee)
            {
                qpi.transfer(locals.req.requester, locals.req.fee);
                locals.slash -= locals.req.fee;
            }
            if (locals.slash > 0)
            {
                qpi.burn(locals.slash);
                state.mut().totalBurned += locals.slash;
            }
            if (locals.n.status == QGRAFT_NODE_ACTIVE && locals.n.bond < state.get().minBond)
            {
                locals.n.status = QGRAFT_NODE_SUSPENDED;
                state.mut().activeNodes--;
            }
        }
        state.mut().nodes.set(locals.req.nodeIndex, locals.n);
        state.mut().requests.set(locals.slot, locals.req);
    }

    // ------------------------------------------------------------------------ evolution

    // Computors agree on a commitment to this epoch's hidden tests for a lineage, before any
    // submission is judged. The secret is generated off-chain by the test providers.
    struct CommitHiddenTests_input { uint64 lineageId; uint32 computorIndex; id commitHash; };
    struct CommitHiddenTests_output { uint32 returnCode; bit decided; };
    struct CommitHiddenTests_locals
    {
        IsComputor_input isIn;
        IsComputor_output isOut;
        CastVote_input voteIn;
        CastVote_output voteOut;
        Lineage lin;
    };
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

    // A miner submits seeds that extend the current champion lineage, with a deposit.
    // Submissions close when the hidden tests are revealed.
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

    // Anyone may reveal the secret once it matches the quorum-agreed commitment. After this,
    // computors re-score every submission off-chain and attest the results.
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

    // A computor attests its own re-score of a submission on the hidden tests:
    // hiddenScore (parts per million), guardOk (didn't forget the guard skill, passed safety
    // tests) and the hash of its outputs. Practice-score claims that don't reproduce are
    // reported with claimOk = 0 and the submission is rejected.
    struct AttestEvolution_input
    {
        uint64 submissionId;
        uint32 computorIndex;
        uint64 hiddenScore;
        bit guardOk;
        bit claimOk;
        id outputsHash;
    };
    struct AttestEvolution_output { uint32 returnCode; bit decided; };
    struct AttestEvolution_locals
    {
        IsComputor_input isIn;
        IsComputor_output isOut;
        CastVote_input voteIn;
        CastVote_output voteOut;
        Submission s;
    };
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
        // payload packs score, guard and claim flags so all three must agree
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
            // practice-score claim didn't reproduce: deposit burned
            locals.s.status = QGRAFT_SUB_REJECTED;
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

    // Proposals are VariableYesNo: set one parameter, open a lineage, or activate a model.
    typedef ProposalDataYesNo SetShareholderProposal_input;
    typedef uint16 SetShareholderProposal_output;
    struct SetShareholderProposal_locals { bit valid; uint64 variable; sint64 value; };
    PUBLIC_PROCEDURE_WITH_LOCALS(SetShareholderProposal)
    {
        locals.valid = qpi.invocationReward() >= state.get().proposalFee;
        if (locals.valid && input.epoch != 0)
        {
            locals.variable = input.data.variableOptions.variable;
            locals.value = input.data.variableOptions.value;
            locals.valid = input.type == ProposalTypes::VariableYesNo
                && locals.variable >= QGRAFT_VAR_ACTIVATE_MODEL && locals.variable <= QGRAFT_VAR_OPEN_LINEAGE
                && locals.value >= 0;
            if (locals.valid && locals.variable == QGRAFT_VAR_ACTIVATE_MODEL)
            {
                locals.valid = (uint64)locals.value < state.get().modelCount
                    && state.get().models.get(locals.value).status == QGRAFT_MODEL_CANDIDATE;
            }
            else if (locals.valid && locals.variable == QGRAFT_VAR_OPEN_LINEAGE)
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
        state.mut().feePerToken = QGRAFT_DEFAULT_FEE_PER_TOKEN;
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

    // Each epoch, re-check that one random shard of the active model is still retrievable.
    struct BEGIN_EPOCH_locals
    {
        Model m;
        OI::ContentRead::OracleQuery q;
        SampleEntropy e;
        id h;
        uint64 shard;
        sint64 queryId;
    };
    BEGIN_EPOCH_WITH_LOCALS()
    {
        if (state.get().activeModel == 0)
        {
            return;
        }
        locals.m = state.get().models.get(state.get().activeModel - 1);
        locals.e.digest = qpi.getPrevSpectrumDigest();
        locals.e.requestId = qpi.epoch();
        locals.h = qpi.K12(locals.e);
        locals.shard = mod<uint64>(locals.h.u64._0, locals.m.shardCount);
        setMemory(locals.q, 0);
        copyMemory(locals.q.sha256, locals.m.shardSha256.get(locals.shard));
        locals.q.maxFileSize = QGRAFT_SHARD_MAX_SIZE;
        locals.q.mode = OI::ContentRead::Mode::size;
        // fee paid from the contract's balance (topped up from the dividend share by vote)
        locals.queryId = QUERY_ORACLE(OI::ContentRead, locals.q, NotifyContentRead, QGRAFT_ORACLE_TIMEOUT_MS);
        if (locals.queryId >= 0)
        {
            state.mut().contentQueryToShard.set(locals.queryId, (state.get().activeModel - 1) * 64 + locals.shard);
        }
    }

    struct END_EPOCH_locals
    {
        sint32 proposalIndex;
        ProposalDataT proposal;
        ProposalSummarizedVotingDataV1 results;
        uint64 variable;
        sint64 value;
        Model m;
        Model old;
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
            if (locals.variable == QGRAFT_VAR_ACTIVATE_MODEL)
            {
                // a new base resets every lineage: seeds only apply to the base they were mined on
                if (locals.value < 0 || (uint64)locals.value >= state.get().modelCount)
                {
                    continue;
                }
                locals.m = state.get().models.get(locals.value);
                if (locals.m.status != QGRAFT_MODEL_CANDIDATE)
                {
                    continue;
                }
                if (state.get().activeModel != 0)
                {
                    locals.old = state.get().models.get(state.get().activeModel - 1);
                    locals.old.status = QGRAFT_MODEL_RETIRED;
                    state.mut().models.set(state.get().activeModel - 1, locals.old);
                }
                locals.m.status = QGRAFT_MODEL_ACTIVE;
                locals.m.failedChecks = 0;
                if (locals.m.deposit > 0)
                {
                    state.mut().heldDeposits -= locals.m.deposit;
                    qpi.transfer(locals.m.proposer, locals.m.deposit);
                    locals.m.deposit = 0;
                }
                state.mut().models.set(locals.value, locals.m);
                state.mut().activeModel = (uint64)locals.value + 1;
                for (locals.l = 0; locals.l < QGRAFT_MAX_LINEAGES; locals.l++)
                {
                    locals.lin = state.get().lineages.get(locals.l);
                    locals.lin.seedCount = 0;
                    locals.lin.championScore = 0;
                    state.mut().lineages.set(locals.l, locals.lin);
                }
            }
            else if (locals.variable == QGRAFT_VAR_OPEN_LINEAGE && locals.value >= 0 && (uint64)locals.value < QGRAFT_MAX_LINEAGES)
            {
                locals.lin = state.get().lineages.get(locals.value);
                locals.lin.open = 1;
                state.mut().lineages.set(locals.value, locals.lin);
            }
            else if (locals.variable == QGRAFT_VAR_FEE_PER_TOKEN && locals.value > 0)
            {
                state.mut().feePerToken = locals.value;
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
            else if (locals.variable == QGRAFT_VAR_NODE_BPS && locals.value >= 0
                     && locals.value + state.get().verifierBps + state.get().royaltyBps <= 10000)
            {
                state.mut().nodeBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_VERIFIER_BPS && locals.value >= 0
                     && state.get().nodeBps + locals.value + state.get().royaltyBps <= 10000)
            {
                state.mut().verifierBps = locals.value;
            }
            else if (locals.variable == QGRAFT_VAR_ROYALTY_BPS && locals.value >= 0
                     && state.get().nodeBps + state.get().verifierBps + locals.value <= 10000)
            {
                state.mut().royaltyBps = locals.value;
            }
        }

        // 2. evolution: per lineage, graft the best verified submission that beats the champion
        for (locals.l = 0; locals.l < QGRAFT_MAX_LINEAGES; locals.l++)
        {
            locals.lin = state.get().lineages.get(locals.l);
            locals.bestIndex = -1;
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

        // 4. return deposits of honest submissions (verified or grafted), then reset the round
        for (locals.i = 0; locals.i < state.get().submissionCount; locals.i++)
        {
            locals.s = state.get().submissions.get(locals.i);
            if ((locals.s.status == QGRAFT_SUB_VERIFIED || locals.s.status == QGRAFT_SUB_GRAFTED) && locals.s.deposit > 0)
            {
                qpi.transfer(locals.s.miner, locals.s.deposit);
                state.mut().heldDeposits -= locals.s.deposit;
            }
            else if (locals.s.status == QGRAFT_SUB_OPEN && locals.s.deposit > 0)
            {
                // never judged (no reveal or no quorum): give it back
                qpi.transfer(locals.s.miner, locals.s.deposit);
                state.mut().heldDeposits -= locals.s.deposit;
            }
        }
        state.mut().submissionCount = 0;

        // 5. verifier pool to computors, in proportion to attestations made this epoch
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
        REGISTER_USER_FUNCTION(GetLineage, 3);
        REGISTER_USER_FUNCTION(GetRequest, 4);
        REGISTER_USER_FUNCTION(GetNode, 5);

        REGISTER_USER_PROCEDURE(ProposeModel, 1);
        REGISTER_USER_PROCEDURE(RegisterNode, 2);
        REGISTER_USER_PROCEDURE(ExitNode, 3);
        REGISTER_USER_PROCEDURE(RequestInference, 4);
        REGISTER_USER_PROCEDURE(SubmitAnswer, 5);
        REGISTER_USER_PROCEDURE(ExpireRequest, 6);
        REGISTER_USER_PROCEDURE(AttestCheck, 7);
        REGISTER_USER_PROCEDURE(CommitHiddenTests, 8);
        REGISTER_USER_PROCEDURE(SubmitLineage, 9);
        REGISTER_USER_PROCEDURE(RevealHiddenTests, 10);
        REGISTER_USER_PROCEDURE(AttestEvolution, 11);

        // oracle callbacks: notifications only, never callable by users
        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyContentRead);
        REGISTER_USER_PROCEDURE_NOTIFICATION(NotifyHttpRead);
    }
};
