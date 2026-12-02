#include "Evaluation.h"
#include "MoveGenerator.h"
#include "Search.h"
#include "TestUtils.h"
#include "TranspositionTable.h"
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

constexpr int infinity = 1000000;
constexpr int mateScore = 100000;
constexpr int mateThreshold = mateScore - 1000;

const char* kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

// Without hanging pieces, so the static eval is a fair guess of the score
const char* quiet = "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - 0 8";

// Win at Chess 1: Qg6 is a quiet queen sacrifice that mates in two, after which Black's static
// eval is a queen up
const char* quietSacrifice = "2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1";

// Plays moves given in UCI notation, which must be legal
void playMoves(Board& board, std::initializer_list<const char*> moves) {
    for (const char* uci : moves) {
        MoveList legal;
        MoveGenerator::generateLegalMoves(board, legal);
        bool found = false;

        for (int i = 0; i < legal.count && !found; ++i) {
            if (legal.moves[i].toUCI() == uci) {
                UndoState undo;
                board.makeMove(legal.moves[i], undo);
                found = true;
            }
        }

        EXPECT_TRUE(found);
    }
}

int staticEval(const Board& board) {
    const int eval = Evaluation::evaluate(board);
    return board.isWhiteToMove() ? eval : -eval;
}

struct NodeResult {
    int score = 0;
    // Main and quiescence search nodes together
    std::uint64_t nodes = 0;
    std::uint64_t cutoffs = 0;
    std::uint64_t nullMoveTries = 0;
};

// Searches the node with only reverse futility pruning enabled, unless nullMovePruning is set
NodeResult searchNode(Board& board, int depth, int alpha, int beta, int ply = 0,
                      TranspositionTable* tt = nullptr, bool nullMovePruning = false) {
    Search::Control control;
    control.reverseFutilityPruning = true;
    control.nullMovePruning = nullMovePruning;

    NodeResult result;
    result.score = Search::negamax(board, depth, ply, alpha, beta, &result.nodes, &result.nodes,
                                   tt, nullptr, &control);
    result.cutoffs = control.reverseFutilityCutoffs;
    result.nullMoveTries = control.nullMoveTries;
    return result;
}

// Whether the node itself was pruned: it is counted, but none of its moves are searched. At depth
// 1 its children are in quiescence search, so no other node can be pruned.
bool prunedAtDepthOne(Board& board, int alpha, int beta, int ply = 0) {
    const NodeResult result = searchNode(board, 1, alpha, beta, ply);
    return result.cutoffs == 1 && result.nodes == 1;
}

// The same, with a null window well below the static eval
bool prunedFarBelowEval(const char* fen) {
    Board board;
    board.loadFEN(fen);
    const int beta = staticEval(board) - 500;
    return prunedAtDepthOne(board, beta - 1, beta);
}

// Late move reductions, null move pruning and SEE pruning stay enabled, as in the engine
std::vector<Search::IterationInfo> iterate(Board& board, int depth, bool reverseFutilityPruning) {
    std::vector<Search::IterationInfo> iterations;
    Search::Limits limits;
    limits.depth = depth;
    limits.reverseFutilityPruning = reverseFutilityPruning;
    Search::findBestMove(board, limits, nullptr, [&iterations](const Search::IterationInfo& info) {
        iterations.push_back(info);
    });
    return iterations;
}

} // namespace

TEST_CASE("Reverse futility pruning returns the static eval less the margin") {
    Board board;
    board.loadFEN(quiet);
    const int eval = staticEval(board);

    for (int depth = 1; depth <= Search::reverseFutilityMaxDepth; ++depth) {
        const int bound = eval - Search::reverseFutilityMargin * depth;
        const int beta = bound - 50;

        const NodeResult pruned = searchNode(board, depth, beta - 1, beta);

        // The node is counted, and none of its moves are searched
        EXPECT_EQ(bound, pruned.score);
        EXPECT_EQ(std::uint64_t{1}, pruned.cutoffs);
        EXPECT_EQ(std::uint64_t{1}, pruned.nodes);

        // Without pruning, the node searches its moves and still fails high
        std::uint64_t exactNodes = 0;
        const int exact =
            Search::negamax(board, depth, 0, beta - 1, beta, &exactNodes, &exactNodes);
        EXPECT_TRUE(exact >= beta);
        EXPECT_TRUE(exactNodes > 1);
    }
}

TEST_CASE("Reverse futility pruning needs the full margin above beta") {
    Board board;
    board.loadFEN(quiet);
    const int bound = staticEval(board) - Search::reverseFutilityMargin;

    // Beta exactly at the static eval less the margin is pruned; one more is searched
    EXPECT_TRUE(prunedAtDepthOne(board, bound - 1, bound));
    EXPECT_FALSE(prunedAtDepthOne(board, bound, bound + 1));
}

TEST_CASE("Reverse futility pruning only applies where the static eval is a safe bound") {
    Board board;
    board.loadFEN(quiet);
    const int beta = staticEval(board) - 500;

    EXPECT_TRUE(prunedAtDepthOne(board, beta - 1, beta));

    // PV nodes, whose scores must be exact
    EXPECT_FALSE(prunedAtDepthOne(board, beta - 2, beta));
    EXPECT_FALSE(prunedAtDepthOne(board, -infinity, infinity));

    // Nodes deeper than the maximum depth, even with beta below the margin such a depth would need
    const int deepDepth = Search::reverseFutilityMaxDepth + 1;
    const int deepBeta = staticEval(board) - Search::reverseFutilityMargin * deepDepth - 50;
    const NodeResult deep = searchNode(board, deepDepth, deepBeta - 1, deepBeta);
    EXPECT_TRUE(deep.nodes > 1);
    EXPECT_EQ(std::uint64_t{1},
              searchNode(board, Search::reverseFutilityMaxDepth, deepBeta - 1, deepBeta).nodes);

    // Mate bounds, which a static eval cannot prove
    EXPECT_FALSE(prunedAtDepthOne(board, -mateThreshold - 1, -mateThreshold));
    EXPECT_TRUE(prunedAtDepthOne(board, -mateThreshold, -mateThreshold + 1));

    // Without control, or with pruning disabled in it
    Search::Control disabled;
    std::uint64_t nodes = 0;
    Search::negamax(board, 1, 0, beta - 1, beta, &nodes, &nodes, nullptr, nullptr, &disabled);
    EXPECT_EQ(std::uint64_t{0}, disabled.reverseFutilityCutoffs);
    EXPECT_TRUE(nodes > 1);

    // Near the fifty-move limit, which the static eval does not see: at depth 1, a clock of 98
    // cannot reach it below this node, but one of 99 can
    EXPECT_TRUE(
        prunedFarBelowEval("r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - 98 60"));
    EXPECT_FALSE(
        prunedFarBelowEval("r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - 99 60"));

    // In check: two queens against a rook, which checks from e7 but not from d7
    EXPECT_TRUE(prunedFarBelowEval("4k3/3r4/8/8/8/8/8/QQ2K3 w - - 0 1"));
    EXPECT_FALSE(prunedFarBelowEval("4k3/4r3/8/8/8/8/8/QQ2K3 w - - 0 1"));

    // Without a piece for the side to move, which may be in zugzwang, whatever the opponent has
    EXPECT_TRUE(prunedFarBelowEval("4k3/8/8/8/8/8/PPPP4/4K1N1 w - - 0 1"));
    EXPECT_FALSE(prunedFarBelowEval("4k3/8/8/8/8/8/PPPP4/4K3 w - - 0 1"));
    EXPECT_FALSE(prunedFarBelowEval("3qk3/8/8/8/8/8/PPPP4/4K3 w - - 0 1"));
    EXPECT_TRUE(prunedFarBelowEval("3qk3/8/8/8/8/8/PPPP4/4K3 b - - 0 1"));
}

TEST_CASE("Draws and stalemate are scored before reverse futility pruning") {
    // White's bishop and knight are pinned and its king is boxed in: stalemate, not check
    Board stalemate;
    stalemate.loadFEN("r7/8/8/8/8/2k5/B7/KN5r w - - 0 1");
    MoveList moves;
    MoveGenerator::generateLegalMoves(stalemate, moves);
    EXPECT_EQ(0, moves.count);
    EXPECT_FALSE(MoveGenerator::isKingInCheck(stalemate, true));

    int beta = staticEval(stalemate) - 500;
    NodeResult result = searchNode(stalemate, 1, beta - 1, beta);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.cutoffs);

    // Insufficient material
    Board knight;
    knight.loadFEN("4k3/8/8/8/8/8/8/4K1N1 w - - 0 1");
    beta = staticEval(knight) - 500;
    result = searchNode(knight, 1, beta - 1, beta, 1);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.cutoffs);

    // A threefold repetition, though White is a queen up
    Board repeated;
    repeated.loadFEN("4k3/8/2p5/3p4/8/8/8/3QK3 w - - 0 1");
    playMoves(repeated, {"e1e2", "e8e7", "e2e1", "e7e8", "e1e2", "e8e7", "e2e1", "e7e8"});
    beta = staticEval(repeated) - 500;
    result = searchNode(repeated, 1, beta - 1, beta, 1);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.cutoffs);

    // The fifty-move limit, though White is a queen up
    Board fiftyMoves;
    fiftyMoves.loadFEN("4k3/8/2p5/3p4/8/8/8/3QK3 w - - 100 80");
    beta = staticEval(fiftyMoves) - 500;
    result = searchNode(fiftyMoves, 1, beta - 1, beta, 1);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.cutoffs);
}

TEST_CASE("A reverse futility cutoff is not stored and comes before a null move") {
    Board board;
    board.loadFEN(quiet);
    const int beta = staticEval(board) - 500;

    TranspositionTable tt(1);
    const NodeResult result = searchNode(board, 3, beta - 1, beta, 0, &tt, true);

    EXPECT_EQ(std::uint64_t{1}, result.cutoffs);
    EXPECT_EQ(std::uint64_t{0}, result.nullMoveTries);
    EXPECT_EQ(std::uint64_t{1}, result.nodes);

    // The cutoff leaves no entry for the node
    const std::uint64_t hitsBefore = tt.getHits();
    int stored = 0;
    Move move{};
    tt.probe(board.getHash(), 0, -infinity, infinity, 0, stored, move);
    EXPECT_EQ(hitsBefore, tt.getHits());

    // A table entry that decides the node is used before pruning is considered
    tt.store(board.getHash(), 3, beta - 10, TranspositionTable::Bound::Upper, Move{}, 0,
             TranspositionTable::noClock);
    const NodeResult fromTable = searchNode(board, 3, beta - 1, beta, 0, &tt, true);
    EXPECT_EQ(beta - 10, fromTable.score);
    EXPECT_EQ(std::uint64_t{0}, fromTable.cutoffs);
}

TEST_CASE("Reverse futility pruning keeps mate scores and distances") {
    struct MateScenario {
        const char* fen;
        int depth;
        int expected;
    };

    // Qg6 is still found at depth 3, the first depth that sees the mate
    const MateScenario mates[] = {
        {quietSacrifice, 3, mateScore - 3},
        {quietSacrifice, 6, mateScore - 3},
        {"r1bq2rk/pp3pbp/2p1p1pQ/7P/3P4/2PB1N2/PP3PPR/2KR4 w - - 0 1", 5, mateScore - 3},
        {"5k2/6pp/p1qN4/1p1p4/3P4/2PKP2Q/PP3r2/3R4 b - - 0 1", 5, mateScore - 3},
        {"7k/8/5K2/8/8/8/8/R7 w - - 0 1", 6, mateScore - 3},
        {"1k1r4/pp1b1R2/6pp/4p3/2B5/4Q3/PPP2B2/2Kq4 w - - 1 2", 6, -(mateScore - 4)},
    };

    for (const MateScenario& mate : mates) {
        Board board;
        board.loadFEN(mate.fen);

        const auto pruned = iterate(board, mate.depth, true);
        const auto exact = iterate(board, mate.depth, false);

        EXPECT_EQ(static_cast<std::size_t>(mate.depth), pruned.size());
        EXPECT_EQ(exact.size(), pruned.size());

        if (!pruned.empty() && !exact.empty()) {
            EXPECT_EQ(mate.expected, pruned.back().score);
            EXPECT_EQ(exact.back().bestMove.toUCI(), pruned.back().bestMove.toUCI());
        }
    }
}

TEST_CASE("Pawn endings are searched without reverse futility pruning") {
    // Neither side has a piece, so nothing is pruned and the search is unchanged
    const char* endings[] = {
        "8/k7/3p4/p2P1p2/P2P1P2/8/8/K7 w - - 0 1",
        "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1",
        "8/8/8/3k4/8/3K4/3P4/8 w - - 0 1",
    };

    for (const char* fen : endings) {
        Board board;
        board.loadFEN(fen);

        const auto pruned = iterate(board, 11, true);
        const auto exact = iterate(board, 11, false);

        EXPECT_EQ(exact.size(), pruned.size());

        for (std::size_t i = 0; i < pruned.size() && i < exact.size(); ++i) {
            EXPECT_EQ(std::uint64_t{0}, pruned[i].reverseFutilityCutoffs);
            EXPECT_EQ(exact[i].score, pruned[i].score);
            EXPECT_EQ(exact[i].nodes, pruned[i].nodes);
            EXPECT_EQ(exact[i].bestMove.toUCI(), pruned[i].bestMove.toUCI());
        }
    }
}

TEST_CASE("Iterative deepening reports reverse futility cutoffs and can disable pruning") {
    Board board;
    board.loadFEN(kiwipete);

    const auto pruned = iterate(board, 6, true);
    const auto exact = iterate(board, 6, false);

    EXPECT_EQ(std::size_t{6}, pruned.size());
    EXPECT_EQ(std::size_t{6}, exact.size());

    if (pruned.size() == 6 && exact.size() == 6) {
        EXPECT_TRUE(pruned.back().reverseFutilityCutoffs > 0);
        EXPECT_TRUE(pruned.back().nodes < exact.back().nodes);
        EXPECT_EQ(std::uint64_t{0}, exact.back().reverseFutilityCutoffs);

        // Counts accumulate over the iterations of one search
        for (std::size_t i = 1; i < pruned.size(); ++i) {
            EXPECT_TRUE(pruned[i - 1].reverseFutilityCutoffs <= pruned[i].reverseFutilityCutoffs);
        }
    }

    // The same search twice gives the same result
    const auto again = iterate(board, 6, true);
    EXPECT_EQ(pruned.size(), again.size());

    for (std::size_t i = 0; i < pruned.size() && i < again.size(); ++i) {
        EXPECT_EQ(pruned[i].nodes, again[i].nodes);
        EXPECT_EQ(pruned[i].score, again[i].score);
        EXPECT_EQ(pruned[i].reverseFutilityCutoffs, again[i].reverseFutilityCutoffs);
    }
}
