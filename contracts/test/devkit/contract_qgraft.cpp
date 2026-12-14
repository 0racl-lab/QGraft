// QGraft.h unit tests in core's own contract-testing framework (GoogleTest, real QPI). Run them with
// the QRig DevKit template's "unit" stage, which adds this file to core-lite's qubic_core_tests:
//   see contracts/test/devkit/qgraft-unit.job.json and github.com/0racl-lab/qrig/templates/devkit
#define NO_UEFI
#include "contract_testing.h"

namespace
{
const id ALICE = ID(_A, _L, _I, _C, _E, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A,
                    _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A, _A,
                    _A, _A, _A, _A);
constexpr sint64 START = 10000000000LL;

class QGraftTest : protected ContractTesting
{
public:
    QGraftTest()
    {
        initEmptySpectrum();
        initEmptyUniverse();
        INIT_CONTRACT(QGRAFT);
        callSystemProcedure(QGRAFT_CONTRACT_INDEX, INITIALIZE);
        increaseEnergy(ALICE, START);
    }
    QGRAFT::GetInfo_output info()
    {
        QGRAFT::GetInfo_input in{};
        QGRAFT::GetInfo_output out{};
        callFunction(QGRAFT_CONTRACT_INDEX, 1, in, out);
        return out;
    }
    uint32 propose(uint64 shardCount, sint64 amount)
    {
        QGRAFT::ProposeModel_input in{};
        for (uint64 i = 0; i < shardCount && i < QGRAFT_MAX_SHARDS; ++i)
            in.shardSha256.set(i, id(i + 1, 2, 3, 4));
        in.shardCount = shardCount;
        in.licence = QGRAFT_LICENCE_MIT;
        QGRAFT::ProposeModel_output out{};
        invokeUserProcedure(QGRAFT_CONTRACT_INDEX, 1, in, out, ALICE, amount);
        return out.returnCode;
    }
    uint32 expireRequest(uint64 requestId, sint64 amount)
    {
        QGRAFT::ExpireRequest_input in{ requestId };
        QGRAFT::ExpireRequest_output out{};
        invokeUserProcedure(QGRAFT_CONTRACT_INDEX, 8, in, out, ALICE, amount);
        return out.returnCode;
    }
};
}

// The inputs must fit a transaction: the real QPI rejects anything over MAX_INPUT_SIZE at compile time.
TEST(ContractQGraft, InputsFitATransaction)
{
    EXPECT_LE(sizeof(QGRAFT::ProposeModel_input), (size_t)MAX_INPUT_SIZE);
    EXPECT_LE(sizeof(QGRAFT::RevealReceipt_input), (size_t)MAX_INPUT_SIZE);
    EXPECT_LE(sizeof(QGRAFT::SettleBatch_input), (size_t)MAX_INPUT_SIZE);
}

TEST(ContractQGraft, InitializeSetsDefaults)
{
    QGraftTest t;
    auto i = t.info();
    EXPECT_EQ(i.modelCount, 0u);
    EXPECT_EQ(i.keeperFee, QGRAFT_DEFAULT_KEEPER_FEE);
    EXPECT_GT(i.nodeBps, 0);
    EXPECT_LE(i.nodeBps + i.verifierBps + i.royaltyBps + (sint64)QGRAFT_MAX_CREATOR_BPS, 10000);
}

TEST(ContractQGraft, BadProposalIsRefunded)
{
    QGraftTest t;
    EXPECT_EQ(t.propose(0, QGRAFT_DEFAULT_MODEL_DEPOSIT), QGRAFT_ERR_BAD_INPUT);
    EXPECT_EQ(t.propose(QGRAFT_MAX_SHARDS + 1, QGRAFT_DEFAULT_MODEL_DEPOSIT), QGRAFT_ERR_BAD_INPUT);
    EXPECT_EQ(getBalance(ALICE), START);
    EXPECT_EQ(t.info().modelCount, 0u);
}

TEST(ContractQGraft, KeeperFeeIsChargedExactly)
{
    QGraftTest t;
    // underpaid: refused and refunded
    EXPECT_EQ(t.expireRequest(7, QGRAFT_DEFAULT_KEEPER_FEE - 1), QGRAFT_ERR_PAYMENT);
    EXPECT_EQ(getBalance(ALICE), START);
    // overpaid on a request that doesn't exist: the fee is burned (keeper spam costs QU), the excess comes back
    EXPECT_EQ(t.expireRequest(7, QGRAFT_DEFAULT_KEEPER_FEE + 500), QGRAFT_ERR_WRONG_STATE);
    EXPECT_EQ(getBalance(ALICE), START - QGRAFT_DEFAULT_KEEPER_FEE);
}
