#include "Evaluation.h"
#include "MoveGenerator.h"
#include "Search.h"
#include "TestUtils.h"
#include "TranspositionTable.h"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <random>
#include <string>
#include <vector>

#ifdef COUNT_CALLS

// The linker sends every call of Evaluation::evaluate and MoveGenerator::hasLegalMove from another
// file here, under their mangled names. See CMakeLists.txt.
static std::uint64_t evaluations = 0;
static std::uint64_t watchedHash = 0;
static std::uint64_t watchedEvaluations = 0;
static std::uint64_t legalMoveSearches = 0;

extern "C" int __real__ZN10Evaluation8evaluateERK5Board(const Board& board);

extern "C" int __wrap__ZN10Evaluation8evaluateERK5Board(const Board& board) {
    ++evaluations;
    watchedEvaluations += board.getHash() == watchedHash;
    return __real__ZN10Evaluation8evaluateERK5Board(board);
}

extern "C" bool __real__ZN13MoveGenerator12hasLegalMoveER5Board(Board& board);

extern "C" bool __wrap__ZN13MoveGenerator12hasLegalMoveER5Board(Board& board) {
    ++legalMoveSearches;
    return __real__ZN13MoveGenerator12hasLegalMoveER5Board(board);
}

#endif

namespace {

constexpr int infinity = 1000000;
constexpr int mateScore = 100000;
constexpr int mateThreshold = mateScore - 1000;

const char* kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

const char* quiet = "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - 0 8";

// A quiet threat, Qh5, wins more than three margins within two more plies
const char* quietThreat = "rn1qkbr1/p1pbnN1p/8/1p2P1p1/4p1Q1/1PP3P1/P2B1P1P/RN2KB1R w Kkq - 0 1";

// No side can capture or check for several plies, so every move is quiet
const char* locked = "1n2k3/8/p7/P6p/7P/8/8/4K1N1 w - - 0 1";

bool isQuietMove(const Move& move) {
    return move.type == MoveType::Quiet || move.type == MoveType::DoublePawnPush ||
           move.type == MoveType::KingCastle || move.type == MoveType::QueenCastle;
}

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

// Position of a move in the order a search without killers or history tries it, or -1
int orderedIndex(Board& board, const std::string& uci) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves);

    for (int i = 0; i < moves.count; ++i) {
        if (moves.moves[i].toUCI() == uci) {
            return i;
        }
    }

    return -1;
}

int staticEval(const Board& board) {
    const int eval = Evaluation::evaluate(board);
    return board.isWhiteToMove() ? eval : -eval;
}

struct NodeResult {
    int score = 0;
    // Main and quiescence search nodes together
    std::uint64_t nodes = 0;
    std::uint64_t prunedMoves = 0;
};

// Searches the node with only futility pruning enabled, unless reverseFutility is set
NodeResult searchNode(Board& board, int depth, int alpha, int beta, int ply = 0,
                      TranspositionTable* tt = nullptr, bool futility = true,
                      bool reverseFutility = false) {
    Search::Control control;
    control.futilityPruning = futility;
    control.reverseFutilityPruning = reverseFutility;

    NodeResult result;
    result.score = Search::negamax(board, depth, ply, alpha, beta, &result.nodes, &result.nodes, tt,
                                   nullptr, &control);
    result.prunedMoves = control.futilityPrunedMoves;
    return result;
}

// Moves skipped at depth 1, where all the node's children are in quiescence search, with a null
// window margin above the static eval
std::uint64_t prunedAtDepthOne(const char* fen, int margin = 1000) {
    Board board;
    board.loadFEN(fen);
    const int alpha = staticEval(board) + margin;
    return searchNode(board, 1, alpha, alpha + 1).prunedMoves;
}

// What futility pruning may and may not skip at a node, against an opponent with a piece and when
// no position repeats
struct MoveKinds {
    std::uint64_t prunable = 0;
    // Protected moves after the first, which is always searched
    int captures = 0;
    int enPassant = 0;
    int promotions = 0;
    int promotionCaptures = 0;
    int quietChecks = 0;
    int castlingChecks = 0;
};

void countMoves(Board& board, MoveKinds& kinds) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves);

    for (int i = 1; i < moves.count; ++i) {
        const Move& move = moves.moves[i];

        UndoState undo;
        board.makeMove(move, undo);
        const bool check = MoveGenerator::isKingInCheck(board, board.isWhiteToMove());
        board.unmakeMove(move, undo);

        const bool castling =
            move.type == MoveType::KingCastle || move.type == MoveType::QueenCastle;

        if (isQuietMove(move)) {
            kinds.prunable += !check;
            kinds.quietChecks += check && !castling;
            kinds.castlingChecks += check && castling;
        }

        kinds.captures += move.type == MoveType::Capture;
        kinds.enPassant += move.type == MoveType::EnPassant;
        kinds.promotions += move.type == MoveType::Promotion;
        kinds.promotionCaptures += move.type == MoveType::PromotionCapture;
    }
}

// Every other pruning technique stays enabled, as in the engine
std::vector<Search::IterationInfo> iterate(Board& board, int depth, bool futilityPruning) {
    std::vector<Search::IterationInfo> iterations;
    Search::Limits limits;
    limits.depth = depth;
    limits.futilityPruning = futilityPruning;
    Search::findBestMove(board, limits, nullptr, [&iterations](const Search::IterationInfo& info) {
        iterations.push_back(info);
    });
    return iterations;
}

} // namespace

TEST_CASE("Futility pruning skips quiet moves and returns the bound it assumed for them") {
    Board board;
    board.loadFEN(locked);
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    const int alpha = staticEval(board) + Search::futilityMargin + 50;
    const NodeResult pruned = searchNode(board, 1, alpha, alpha + 1);

    // Only the node and its first move are searched
    EXPECT_EQ(static_cast<std::uint64_t>(moves.count - 1), pruned.prunedMoves);
    EXPECT_EQ(std::uint64_t{2}, pruned.nodes);

    // A skipped move may score up to the bound, so the node does too
    EXPECT_EQ(staticEval(board) + Search::futilityMargin, pruned.score);

    // The moves are in fact no better
    const NodeResult exact = searchNode(board, 1, alpha, alpha + 1, 0, nullptr, false);
    EXPECT_EQ(std::uint64_t{0}, exact.prunedMoves);
    EXPECT_TRUE(exact.score <= pruned.score);
    EXPECT_EQ(static_cast<std::uint64_t>(moves.count + 1), exact.nodes);
}

TEST_CASE("Futility pruning needs the full margin below alpha and exactly one ply left") {
    Board board;
    board.loadFEN(locked);
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    const std::uint64_t moveCount = static_cast<std::uint64_t>(moves.count);
    const int bound = staticEval(board) + Search::futilityMargin;

    // Alpha exactly at the static eval plus the margin prunes; one less does not
    const NodeResult pruned = searchNode(board, 1, bound, bound + 1);
    EXPECT_EQ(bound, pruned.score);
    EXPECT_EQ(moveCount - 1, pruned.prunedMoves);
    EXPECT_EQ(std::uint64_t{2}, pruned.nodes);

    const NodeResult searched = searchNode(board, 1, bound - 1, bound);
    EXPECT_TRUE(searched.score < bound - 1);
    EXPECT_EQ(std::uint64_t{0}, searched.prunedMoves);
    EXPECT_EQ(moveCount + 1, searched.nodes);

    // With more plies left every move is searched, however far above the static eval alpha is.
    // Reverse futility pruning cuts off every reply at once, so only this node could skip moves.
    for (int depth = 2; depth <= 4; ++depth) {
        const int alpha = staticEval(board) + 1000;
        const NodeResult deep = searchNode(board, depth, alpha, alpha + 1, 0, nullptr, true, true);
        EXPECT_EQ(std::uint64_t{0}, deep.prunedMoves);
        EXPECT_EQ(moveCount + 1, deep.nodes);
    }
}

TEST_CASE("The futility margin covers the best quiet move of a middlegame position") {
    // Kd1 makes the king safer, which the evaluation counts as 157 in all. No other
    // move gains more than 25.
    Board board;
    board.loadFEN("2k1n2r/p2n1B1p/2b4b/1r6/3PP3/q5P1/P1K2P1P/Rn3QR1 w - - 0 1");
    const int alpha = staticEval(board) + 156;
    EXPECT_TRUE(orderedIndex(board, "c2d1") > 0);
    EXPECT_EQ(alpha + 1, searchNode(board, 1, alpha, alpha + 1).score);
}

TEST_CASE("Futility pruning skips nothing in PV nodes, mate windows, check or against bare pawns") {
    Board board;
    board.loadFEN(quiet);
    const int alpha = staticEval(board) + 1000;

    EXPECT_TRUE(searchNode(board, 1, alpha, alpha + 1).prunedMoves > 0);

    // PV nodes, whose scores must be exact
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, alpha, alpha + 2).prunedMoves);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, -infinity, infinity).prunedMoves);

    // Still a PV node after its first move, Bxd5, has raised alpha to just below beta
    Board hanging;
    hanging.loadFEN("4k1n1/8/8/3q4/8/1B6/8/4K3 w - - 0 1");
    const int best = Search::negamax(hanging, 1, 0, -infinity, infinity);
    EXPECT_TRUE(best >= staticEval(hanging) + Search::futilityMargin);
    EXPECT_EQ(0, orderedIndex(hanging, "b3d5"));
    const NodeResult raised = searchNode(hanging, 1, best - 10, best + 1);
    EXPECT_EQ(best, raised.score);
    EXPECT_EQ(std::uint64_t{0}, raised.prunedMoves);

    // Windows that only a mate can beat
    EXPECT_TRUE(searchNode(board, 1, mateThreshold - 2, mateThreshold - 1).prunedMoves > 0);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, mateThreshold - 1, mateThreshold).prunedMoves);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, mateScore - 4, mateScore - 3).prunedMoves);

    // Without control, or with pruning disabled in it
    const NodeResult disabled = searchNode(board, 1, alpha, alpha + 1, 0, nullptr, false);
    std::uint64_t nodes = 0;
    const int exact = Search::negamax(board, 1, 0, alpha, alpha + 1, &nodes, &nodes);
    EXPECT_EQ(std::uint64_t{0}, disabled.prunedMoves);
    EXPECT_EQ(nodes, disabled.nodes);
    EXPECT_EQ(exact, disabled.score);

    // In check: the rook checks from e7 but not from d7
    EXPECT_TRUE(prunedAtDepthOne("4k3/3r4/8/8/8/8/8/1N2K3 w - - 0 1") > 0);
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne("4k3/4r3/8/8/8/8/8/1N2K3 w - - 0 1"));

    // Against a king with only pawns, whatever the side to move has
    EXPECT_TRUE(prunedAtDepthOne("4k1n1/pppp4/8/8/8/8/8/1N2K3 w - - 0 1") > 0);
    EXPECT_TRUE(prunedAtDepthOne("4k1n1/pppp4/8/8/8/8/P7/4K3 w - - 0 1") > 0);
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne("4k3/pppp4/8/8/8/8/8/1N2K3 w - - 0 1"));
}

TEST_CASE("Futility pruning skips exactly the quiet moves that do not give check") {
    const char* positions[] = {
        kiwipete,
        quiet,
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "1n2k3/P7/8/8/8/8/8/4K3 w - - 0 1",
        // En passant after a capture of the queen
        "rnb1kbnr/ppp2ppp/8/3pP3/6q1/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3",
        // Castling puts the rook on the black king's file
        "5k2/8/8/8/8/n7/8/4K2R w K - 0 1",
        // Every knight move discovers check
        "4k3/8/8/4N3/8/8/8/q3RK2 w - - 0 1",
    };

    MoveKinds all;

    for (const char* fen : positions) {
        Board board;
        board.loadFEN(fen);
        EXPECT_FALSE(MoveGenerator::isKingInCheck(board, board.isWhiteToMove()));

        const std::uint64_t before = all.prunable;
        countMoves(board, all);

        const std::uint64_t hash = board.getHash();
        const int alpha = staticEval(board) + 3000;
        EXPECT_EQ(all.prunable - before, searchNode(board, 1, alpha, alpha + 1).prunedMoves);

        // Skipped moves are taken back
        EXPECT_EQ(hash, board.getHash());
    }

    // Every kind of protected move was there to be skipped
    EXPECT_TRUE(all.captures > 0);
    EXPECT_TRUE(all.enPassant > 0);
    EXPECT_TRUE(all.promotions > 0);
    EXPECT_TRUE(all.promotionCaptures > 0);
    EXPECT_TRUE(all.quietChecks > 0);
    EXPECT_TRUE(all.castlingChecks > 0);
}

TEST_CASE("A quiet mate after hopeless moves is found") {
    // White is a queen and a knight for a rook down, but Ra8 mates on the back rank
    Board board;
    board.loadFEN("6k1/5ppp/7n/7q/8/8/8/R5K1 w - - 0 1");
    EXPECT_TRUE(orderedIndex(board, "a1a8") > 1);

    const int alpha = staticEval(board) + Search::futilityMargin;
    const NodeResult result = searchNode(board, 1, alpha, alpha + 1);
    EXPECT_EQ(mateScore - 1, result.score);
    EXPECT_TRUE(result.prunedMoves > 0);
}

TEST_CASE("Futility pruning does not skip draws that beat its bound") {
    // A queen down, White repeats with a later move than its first
    Board repeated;
    repeated.loadFEN("3qk3/8/2p5/3p4/8/8/8/N3K3 w - - 0 1");
    playMoves(repeated,
              {"e1e2", "e8e7", "e2e1", "e7e8", "e1e2", "e8e7", "e2e1", "e7e8", "e1e2", "e8e7"});
    EXPECT_TRUE(orderedIndex(repeated, "e2e1") > 0);
    int alpha = -300;
    EXPECT_TRUE(staticEval(repeated) + Search::futilityMargin <= alpha);

    NodeResult result = searchNode(repeated, 1, alpha, alpha + 1);
    EXPECT_EQ(0, result.score);

    // Within the search, a single earlier occurrence is enough if it comes after the root, which
    // is four plies before the position after Ke1 exactly when this node is at ply 3
    Board once;
    once.loadFEN("3q4/4k3/2p5/3p4/8/8/8/N3K3 b - - 0 1");
    playMoves(once, {"e7e8", "e1e2", "e8e7"});
    EXPECT_TRUE(orderedIndex(once, "e2e1") > 0);
    result = searchNode(once, 1, alpha, alpha + 1, 4);
    EXPECT_EQ(0, result.score);
    result = searchNode(once, 1, alpha, alpha + 1, 3);
    EXPECT_TRUE(result.score <= alpha);
    EXPECT_TRUE(result.prunedMoves > 0);

    // The same position reached without a repetition is lost, and its moves are skipped
    Board fresh;
    fresh.loadFEN("3q4/4k3/2p5/3p4/8/8/4K3/N7 w - - 0 1");
    result = searchNode(fresh, 1, alpha, alpha + 1);
    EXPECT_TRUE(result.score <= alpha);
    EXPECT_TRUE(result.prunedMoves > 0);

    // Kb6 stalemates Black, whose pawns are blocked and four more than White's
    Board stalemate;
    stalemate.loadFEN("k7/P7/5p1p/1Kp2p1p/2p2p1p/2P2P1P/8/8 w - - 0 1");
    EXPECT_TRUE(orderedIndex(stalemate, "b5b6") > 0);
    alpha = -100;
    EXPECT_TRUE(staticEval(stalemate) + Search::futilityMargin <= alpha);

    result = searchNode(stalemate, 1, alpha, alpha + 1);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);

    // The fifty-move limit, though White is a queen for a knight down. The first move, Nxb3,
    // restarts the clock and loses, but any other reaches the limit. Black has no capture or pawn
    // move.
    const std::string lost = "3q2k1/8/8/8/8/1p6/1P6/N3K3 w - - ";
    Board draw;
    draw.loadFEN(lost + "99 80");
    EXPECT_EQ(0, orderedIndex(draw, "a1b3"));
    alpha = staticEval(draw) + Search::futilityMargin + 100;
    EXPECT_TRUE(alpha < 0);
    result = searchNode(draw, 1, alpha, alpha + 1);
    EXPECT_EQ(0, result.score);
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);

    // The lowest clock that can reach the limit below the node, and one less
    Board near;
    near.loadFEN(lost + std::to_string(Board::fiftyMoveLimit - 1) + " 80");
    Board far;
    far.loadFEN(lost + std::to_string(Board::fiftyMoveLimit - 2) + " 80");
    EXPECT_EQ(std::uint64_t{0}, searchNode(near, 1, alpha, alpha + 1).prunedMoves);

    result = searchNode(far, 1, alpha, alpha + 1);
    EXPECT_TRUE(result.prunedMoves > 0);
    EXPECT_TRUE(result.score <= alpha);
}

TEST_CASE("A stalemate that beats the futility bound is found though the opponent has a piece") {
    struct Stalemate {
        const char* fen;
        const char* move;
        int alpha;
    };

    // Black has a bishop, but the move leaves it pinned or boxed in, its pawns blocked and its king
    // without a square. White is far behind, so the draw is worth finding.
    const Stalemate stalemates[] = {
        {"7k/7b/p3pK2/p3p3/p3p3/p3p3/P3P3/7R w - - 0 1", "f6f7", -50},
        {"4R1bk/p7/p3p3/p3p1K1/P3p3/4P3/8/8 w - - 0 1", "g5g6", -77},
    };

    for (const Stalemate& stalemate : stalemates) {
        Board board;
        board.loadFEN(stalemate.fen);
        const int alpha = stalemate.alpha;

        // The node is one that skips quiet moves, and would skip this one
        EXPECT_TRUE(staticEval(board) + Search::futilityMargin <= alpha);
        EXPECT_TRUE(orderedIndex(board, stalemate.move) > 0);

        for (const bool reverseFutility : {false, true}) {
            const NodeResult result =
                searchNode(board, 1, alpha, alpha + 1, 0, nullptr, true, reverseFutility);
            EXPECT_EQ(0, result.score);
        }

        playMoves(board, {stalemate.move});
        MoveList replies;
        MoveGenerator::generateLegalMoves(board, replies);
        EXPECT_EQ(0, replies.count);
        EXPECT_FALSE(MoveGenerator::isKingInCheck(board, board.isWhiteToMove()));
    }
}

TEST_CASE("With three plies left a quiet move that wins material later is not skipped") {
    Board board;
    board.loadFEN(quietThreat);

    // Three margins above the static eval, which Qh5 still beats
    const int alpha = 607;
    EXPECT_EQ(alpha, staticEval(board) + 3 * 160);
    const int exact = Search::negamax(board, 3, 0, alpha, alpha + 1);
    EXPECT_TRUE(exact > alpha);

    // Without reverse futility pruning, which makes its own guess about the replies
    EXPECT_TRUE(searchNode(board, 3, alpha, alpha + 1).score > alpha);

    // With every pruning enabled, when the table already knows the moves' scores
    TranspositionTable tt(8);

    auto enablePruning = [](Search::Control& control) {
        control.nullMovePruning = true;
        control.lateMoveReductions = true;
        control.seePruning = true;
        control.reverseFutilityPruning = true;
        control.futilityPruning = true;
    };

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    for (int i = 0; i < moves.count; ++i) {
        UndoState undo;
        board.makeMove(moves.moves[i], undo);
        Search::Control control;
        enablePruning(control);
        Search::negamax(board, 2, 1, -infinity, infinity, nullptr, nullptr, &tt, nullptr, &control);
        board.unmakeMove(moves.moves[i], undo);
    }

    Search::Control control;
    enablePruning(control);
    EXPECT_EQ(774, Search::negamax(board, 3, 0, alpha, alpha + 1, nullptr, nullptr, &tt, nullptr,
                                   &control));

    // Nor does it leave a bound that misleads a later search without pruning
    EXPECT_EQ(774, Search::negamax(board, 3, 0, 700, 701, nullptr, nullptr, &tt));
}

TEST_CASE("The score is only raised to the bound if a move was skipped") {
    // Against a king with only pawns every move is searched, far below alpha
    Board board;
    board.loadFEN("4k3/pppp4/8/8/8/8/8/1N2K3 w - - 0 1");
    const int alpha = staticEval(board) + 1000;
    const NodeResult result = searchNode(board, 1, alpha, alpha + 1);
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
    EXPECT_EQ(searchNode(board, 1, alpha, alpha + 1, 0, nullptr, false).score, result.score);
    EXPECT_TRUE(result.score < staticEval(board) + Search::futilityMargin);

    // Against a queen quiet moves could be skipped, but White has only two captures
    Board captures;
    captures.loadFEN("4k3/8/8/3ppp2/4P3/8/5q2/7K w - - 0 1");
    MoveList moves;
    MoveGenerator::generateLegalMoves(captures, moves);
    EXPECT_EQ(2, moves.count);

    const int capturesAlpha = staticEval(captures) + 1000;
    const NodeResult searched = searchNode(captures, 1, capturesAlpha, capturesAlpha + 1);
    EXPECT_EQ(std::uint64_t{0}, searched.prunedMoves);
    EXPECT_EQ(searchNode(captures, 1, capturesAlpha, capturesAlpha + 1, 0, nullptr, false).score,
              searched.score);
    EXPECT_TRUE(searched.score < staticEval(captures) + Search::futilityMargin);
}

TEST_CASE("A node whose searched moves are all mated is not checkmated") {
    // The first move lets Qxh2 mate. White could defend with Nf3, g3 or h3, which are skipped.
    Board board;
    board.loadFEN("r5k1/5ppp/3b4/8/7q/8/P4PPP/5RKN w - - 0 1");
    const int bound = staticEval(board) + Search::futilityMargin;

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves);

    UndoState undo;
    board.makeMove(moves.moves[0], undo);
    EXPECT_EQ(mateScore - 2, Search::negamax(board, 0, 1, -infinity, infinity));
    board.unmakeMove(moves.moves[0], undo);

    const NodeResult result = searchNode(board, 1, bound, bound + 1);
    EXPECT_EQ(static_cast<std::uint64_t>(moves.count - 1), result.prunedMoves);
    EXPECT_EQ(bound, result.score);
}

TEST_CASE("Checkmate and stalemate are scored before futility pruning") {
    struct Terminal {
        const char* fen;
        int score;
    };

    const Terminal terminals[] = {
        {"R5k1/5ppp/8/8/8/8/8/6K1 b - - 0 1", -mateScore + 1},
        {"7k/5Q2/8/8/8/8/8/6K1 b - - 0 1", 0},
        {"k7/P7/1K6/8/8/8/8/6N1 b - - 0 1", 0},
    };

    for (const Terminal& terminal : terminals) {
        for (int depth = 1; depth <= 3; ++depth) {
            Board board;
            board.loadFEN(terminal.fen);
            const int alpha = staticEval(board) + 1000;
            const NodeResult result = searchNode(board, depth, alpha, alpha + 1, 1);
            EXPECT_EQ(terminal.score, result.score);
            EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
        }
    }
}

TEST_CASE("A fail low that skipped moves is not stored") {
    Board board;
    board.loadFEN(locked);
    const int bound = staticEval(board) + Search::futilityMargin;
    const int alpha = bound + 50;

    TranspositionTable tt(1);
    NodeResult result = searchNode(board, 1, alpha, alpha + 1, 0, &tt);
    EXPECT_EQ(bound, result.score);
    EXPECT_TRUE(result.prunedMoves > 0);

    int stored = 0;
    Move move{};
    EXPECT_FALSE(tt.probe(board.getHash(), 0, -infinity, infinity, 0, stored, move));
    EXPECT_EQ(std::uint64_t{0}, tt.getHits());

    // Nor does it replace what the table knows about the position
    tt.store(board.getHash(), 1, staticEval(board), TranspositionTable::Bound::Lower, Move{}, 0);
    searchNode(board, 1, alpha, alpha + 1, 0, &tt);
    EXPECT_TRUE(tt.probe(board.getHash(), 1, bound - 400, staticEval(board), 0, stored, move));
    EXPECT_EQ(staticEval(board), stored);

    // In this constructed position Kd1 gains 216, more than the margin, and no other move beats
    // alpha. The pruned search misses it, but the table must not repeat the mistake.
    Board wrong;
    wrong.loadFEN("4N2b/k7/2Q5/1n6/nr6/q6r/2K3N1/b4R2 w - - 0 1");
    const int wrongAlpha = staticEval(wrong) + Search::futilityMargin;
    TranspositionTable wrongTable(1);
    result = searchNode(wrong, 1, wrongAlpha, wrongAlpha + 1, 0, &wrongTable);
    EXPECT_EQ(wrongAlpha, result.score);
    EXPECT_TRUE(Search::negamax(wrong, 1, 0, wrongAlpha, wrongAlpha + 1, nullptr, nullptr,
                                &wrongTable) > wrongAlpha);

    // A fail low that searched every move is stored
    TranspositionTable searchedTable(1);
    result = searchNode(board, 1, bound - 1, bound, 0, &searchedTable);
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
    EXPECT_TRUE(searchedTable.probe(board.getHash(), 1, bound - 1, bound, 0, stored, move));
    EXPECT_EQ(result.score, stored);

    // So is a fail high after skipped moves, whose score comes from a move that was searched
    Board mate;
    mate.loadFEN("6k1/5ppp/7n/7q/8/8/8/R5K1 w - - 0 1");
    const int mateAlpha = staticEval(mate) + Search::futilityMargin;
    TranspositionTable mateTable(1);
    result = searchNode(mate, 1, mateAlpha, mateAlpha + 1, 0, &mateTable);
    EXPECT_TRUE(result.prunedMoves > 0);
    EXPECT_TRUE(mateTable.probe(mate.getHash(), 1, mateAlpha, mateAlpha + 1, 0, stored, move));
    EXPECT_EQ(mateScore - 1, stored);
    EXPECT_EQ(std::string("a1a8"), move.toUCI());
}

TEST_CASE("A fail low that skipped moves reports the draws its searched moves relied on") {
    // At clock 98 Rd2 repeats a position and Re2+ leaves Black only quiet replies, which reach the
    // fifty-move limit. Both are searched while other quiet moves are skipped, and the node fails
    // low. It is not stored, but the nodes above it must not store what relies on those draws.
    Board board;
    board.loadFEN("4k3/2q5/8/8/8/8/5PPP/3R2K1 w - - 90 1");
    playMoves(board, {"d1d2", "c7c5", "d2d1", "c5c7", "d1d2", "c7c5", "d2b2", "c5c7"});
    EXPECT_EQ(98, board.getHalfmoveClock());

    const int alpha = 111;
    EXPECT_TRUE(staticEval(board) + Search::futilityMargin <= alpha);

    Search::Control control;
    control.futilityPruning = true;
    int historyPly = std::numeric_limits<int>::max();
    int clockPly = std::numeric_limits<int>::max();
    const int score = Search::negamax(board, 1, 1, alpha, alpha + 1, nullptr, nullptr, nullptr,
                                      &historyPly, &control, nullptr, &clockPly);

    EXPECT_TRUE(score <= alpha);
    EXPECT_TRUE(control.futilityPrunedMoves > 0);

    // The repeated position is eight plies before Rd2's child at ply 2, and the fifty-move draw
    // reaches back 100 plies from Re2+'s grandchild at ply 3
    EXPECT_EQ(-6, historyPly);
    EXPECT_EQ(-97, clockPly);
}

TEST_CASE("Futility pruning agrees with an exact search on a sample of random games") {
    // Positions from random games, from the middlegame to bare endings, searched against an oracle
    // that prunes nothing. Where the margin covers what one quiet move gains, every verdict and
    // bound above the pruned nodes holds too, from an empty table and from the one the pruned
    // search leaves behind. It does in this fixed sample, but not in every position: the test of
    // what is stored has a counterexample.
    const char* starts[] = {
        kiwipete,
        quiet,
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "8/5pk1/4r1p1/7p/R6P/6P1/5PK1/8 w - - 0 1",
        "8/2k5/1p1b4/p2p4/P2P2n1/1P3K2/3B4/8 w - - 0 1",
        "8/5k2/3p4/q2P1p2/5P2/8/4KQ2/8 b - - 0 1",
    };

    std::mt19937 random(20261203);
    std::uint64_t prunedMoves = 0;
    int nodes = 0;
    int wrongBounds = 0;
    int wrongVerdicts = 0;
    int wrongFromTable = 0;
    TranspositionTable tt(1);

    for (int game = 0; game < 90; ++game) {
        Board board;
        board.loadFEN(starts[game % 6]);
        EXPECT_FALSE(MoveGenerator::isKingInCheck(board, !board.isWhiteToMove()));

        for (int move = 0; move < 60; ++move) {
            MoveList moves;
            MoveGenerator::generateLegalMoves(board, moves);

            if (moves.count == 0) {
                break;
            }

            UndoState undo;
            board.makeMove(moves.moves[random() % moves.count], undo);

            for (int depth = 1; depth <= 3; ++depth) {
                // Depth 3 costs most of the time, so only every fourth position is searched to it
                if (depth == 3 && move % 4 != 0) {
                    continue;
                }

                const int gap = Search::futilityMargin + static_cast<int>(random() % 400);
                const int alpha = staticEval(board) + gap;

                const NodeResult pruned = searchNode(board, depth, alpha, alpha + 1, 1);
                const int exact = Search::negamax(board, depth, 1, alpha, alpha + 1);

                ++nodes;
                prunedMoves += pruned.prunedMoves;
                wrongVerdicts += (pruned.score > alpha) != (exact > alpha);
                wrongBounds += pruned.score <= alpha && exact > pruned.score;

                if (move % 8 == 0) {
                    tt.clear();
                    searchNode(board, depth, alpha, alpha + 1, 1, &tt);
                    const int window = alpha - static_cast<int>(random() % 300);
                    const bool fromTable = Search::negamax(board, depth, 1, window, window + 1,
                                                           nullptr, nullptr, &tt) > window;
                    wrongFromTable += fromTable != (Search::negamax(board, depth, 1, window,
                                                                    window + 1) > window);
                }
            }
        }
    }

    EXPECT_TRUE(nodes > 10000);
    EXPECT_TRUE(prunedMoves > 100000);
    EXPECT_EQ(0, wrongBounds);
    EXPECT_EQ(0, wrongVerdicts);
    EXPECT_EQ(0, wrongFromTable);
}

TEST_CASE("Futility pruning keeps the scores and distances of known mates") {
    struct MateScenario {
        const char* fen;
        int depth;
        int expected;
    };

    const MateScenario mates[] = {
        // Win at Chess 1: a quiet queen sacrifice, then mate
        {"2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1", 3, mateScore - 3},
        {"2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1", 6, mateScore - 3},
        {"r1bq2rk/pp3pbp/2p1p1pQ/7P/3P4/2PB1N2/PP3PPR/2KR4 w - - 0 1", 5, mateScore - 3},
        {"5k2/6pp/p1qN4/1p1p4/3P4/2PKP2Q/PP3r2/3R4 b - - 0 1", 5, mateScore - 3},
        {"7k/8/5K2/8/8/8/8/R7 w - - 0 1", 6, mateScore - 3},
        {"1k1r4/pp1b1R2/6pp/4p3/2B5/4Q3/PPP2B2/2Kq4 w - - 1 2", 6, -(mateScore - 4)},
    };

    for (const MateScenario& mate : mates) {
        Board board;
        board.loadFEN(mate.fen);

        const auto pruned = iterate(board, mate.depth, true);
        const auto unpruned = iterate(board, mate.depth, false);

        EXPECT_EQ(static_cast<std::size_t>(mate.depth), pruned.size());
        EXPECT_EQ(unpruned.size(), pruned.size());

        if (!pruned.empty() && !unpruned.empty()) {
            EXPECT_EQ(mate.expected, pruned.back().score);
            EXPECT_EQ(unpruned.back().bestMove.toUCI(), pruned.back().bestMove.toUCI());
        }
    }
}

TEST_CASE("Pawn endings are searched without futility pruning") {
    const char* endings[] = {
        "8/k7/3p4/p2P1p2/P2P1P2/8/8/K7 w - - 0 1",
        "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1",
        "8/8/8/3k4/8/3K4/3P4/8 w - - 0 1",
    };

    for (const char* fen : endings) {
        Board board;
        board.loadFEN(fen);

        // Too shallow for a pawn to promote, which would give its side a piece
        const auto pruned = iterate(board, 8, true);
        const auto unpruned = iterate(board, 8, false);

        EXPECT_EQ(unpruned.size(), pruned.size());

        for (std::size_t i = 0; i < pruned.size() && i < unpruned.size(); ++i) {
            EXPECT_EQ(std::uint64_t{0}, pruned[i].futilityPrunedMoves);
            EXPECT_EQ(unpruned[i].score, pruned[i].score);
            EXPECT_EQ(unpruned[i].nodes, pruned[i].nodes);
        }
    }
}

TEST_CASE("Iterative deepening reports futility pruned moves and can disable pruning") {
    Board board;
    board.loadFEN(kiwipete);

    const auto pruned = iterate(board, 6, true);
    const auto unpruned = iterate(board, 6, false);

    EXPECT_EQ(std::size_t{6}, pruned.size());
    EXPECT_EQ(std::size_t{6}, unpruned.size());

    if (pruned.size() == 6 && unpruned.size() == 6) {
        EXPECT_TRUE(pruned.back().futilityPrunedMoves > 0);
        EXPECT_TRUE(pruned.back().nodes < unpruned.back().nodes);
        EXPECT_EQ(std::uint64_t{0}, unpruned.back().futilityPrunedMoves);

        // Counts accumulate over the iterations of one search
        for (std::size_t i = 1; i < pruned.size(); ++i) {
            EXPECT_TRUE(pruned[i - 1].futilityPrunedMoves <= pruned[i].futilityPrunedMoves);
        }
    }

    // The same search twice gives the same result
    const auto again = iterate(board, 6, true);
    EXPECT_EQ(pruned.size(), again.size());

    for (std::size_t i = 0; i < pruned.size() && i < again.size(); ++i) {
        EXPECT_EQ(pruned[i].nodes, again[i].nodes);
        EXPECT_EQ(pruned[i].score, again[i].score);
        EXPECT_EQ(pruned[i].futilityPrunedMoves, again[i].futilityPrunedMoves);
    }
}

#ifdef COUNT_CALLS

namespace {

// How often a search of the node evaluates the node's own position, not those below it
std::uint64_t nodeEvaluations(Board& board, int depth, int alpha, int beta, bool futility,
                              bool reverseFutility) {
    watchedHash = board.getHash();
    watchedEvaluations = 0;
    searchNode(board, depth, alpha, beta, 1, nullptr, futility, reverseFutility);
    return watchedEvaluations;
}

} // namespace

TEST_CASE("Both futility prunings share one evaluation of the node") {
    const char* positions[] = {
        quiet,
        "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R b KQ - 0 8",
    };

    for (const char* fen : positions) {
        Board board;
        board.loadFEN(fen);
        const int alpha = staticEval(board) + 1000;

        EXPECT_TRUE(searchNode(board, 1, alpha, alpha + 1, 1, nullptr, true, true).prunedMoves > 0);

        // Each needs the evaluation on its own, and together they need no more
        EXPECT_EQ(std::uint64_t{0}, nodeEvaluations(board, 1, alpha, alpha + 1, false, false));
        EXPECT_EQ(std::uint64_t{1}, nodeEvaluations(board, 1, alpha, alpha + 1, true, false));
        EXPECT_EQ(std::uint64_t{1}, nodeEvaluations(board, 1, alpha, alpha + 1, false, true));
        EXPECT_EQ(std::uint64_t{1}, nodeEvaluations(board, 1, alpha, alpha + 1, true, true));
    }
}

TEST_CASE("Futility pruning does not evaluate nodes that cheaper tests rule out") {
    struct Rejected {
        const char* reason;
        const char* fen;
        int depth;
        int margin; // Alpha above the static eval
        int window;
    };

    const Rejected rejected[] = {
        {"PV node", quiet, 1, 1000, 2},
        {"two plies left", quiet, 2, 1000, 1},
        {"three plies left", quiet, 3, 1000, 1},
        {"mate window", quiet, 1, mateScore, 1},
        {"in check", "4k3/4r3/8/8/8/8/8/1N2K3 w - - 0 1", 1, 1000, 1},
        {"king and pawns", "4k3/pppp4/8/8/8/8/8/1N2K3 w - - 0 1", 1, 1000, 1},
        {"fifty-move limit", "3q2k1/8/8/8/8/1p6/1P6/N3K3 w - - 99 80", 1, 1000, 1},
        // Bxd5 wins a queen, so the search never gets to a move it could skip
        {"first move cuts off", "4k1n1/8/8/3q4/8/1B6/8/4K3 w - - 0 1", 1, 0, 1},
    };

    for (const Rejected& node : rejected) {
        Board board;
        board.loadFEN(node.fen);
        const int alpha = staticEval(board) + node.margin;
        const std::uint64_t count =
            nodeEvaluations(board, node.depth, alpha, alpha + node.window, true, false);

        if (count != 0) {
            std::cerr << "\n  evaluated although ruled out: " << node.reason << '\n';
        }

        EXPECT_EQ(std::uint64_t{0}, count);
    }
}

TEST_CASE("Futility pruning adds no evaluations to a pawn ending") {
    // Too shallow for a pawn to promote, as in the test of pawn endings above
    Board board;
    board.loadFEN("8/k7/3p4/p2P1p2/P2P1P2/8/8/K7 w - - 0 1");

    evaluations = 0;
    iterate(board, 8, false);
    const std::uint64_t unpruned = evaluations;

    evaluations = 0;
    iterate(board, 8, true);

    EXPECT_TRUE(unpruned > 0);
    EXPECT_EQ(unpruned, evaluations);
}

TEST_CASE("Futility pruning looks for stalemates exactly when the bound is below zero") {
    // A stalemate scores 0, so it beats the bound only if that is negative. These positions put the
    // bound at -1 and at 0.
    Board negative;
    negative.loadFEN(quiet);
    playMoves(negative,
              {"h2h4", "d8d7", "h1h3", "b7b5", "c3d5", "e6d5", "h3h2", "a7a5", "e1d2", "f6g4"});
    EXPECT_EQ(-1, staticEval(negative) + Search::futilityMargin);

    // Each quiet move that neither checks nor repeats is looked at, and none stalemates
    legalMoveSearches = 0;
    NodeResult result = searchNode(negative, 1, -1, 0, 1);
    EXPECT_TRUE(result.prunedMoves > 0);
    EXPECT_EQ(result.prunedMoves, legalMoveSearches);

    Board zero;
    zero.loadFEN(kiwipete);
    playMoves(zero, {"e5d3", "h8h4", "d5d6", "e8f8", "d3b4"});
    EXPECT_EQ(0, staticEval(zero) + Search::futilityMargin);

    legalMoveSearches = 0;
    result = searchNode(zero, 1, 0, 1, 1);
    EXPECT_TRUE(result.prunedMoves > 0);
    EXPECT_EQ(std::uint64_t{0}, legalMoveSearches);
}

#endif
