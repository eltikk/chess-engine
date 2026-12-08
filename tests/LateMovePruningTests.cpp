#include "Evaluation.h"
#include "MoveGenerator.h"
#include "Search.h"
#include "TestUtils.h"
#include "TranspositionTable.h"
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int infinity = 1000000;
constexpr int mateScore = 100000;
constexpr int mateThreshold = mateScore - 1000;

const char* kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

// Searched in this order: cxd5, then 31 quiet moves none of which gives check, then Nxd5, which
// loses material. No quiet move wins enough to beat alpha a pawn above the static eval.
const char* quiet = "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - 0 8";

// Queen against queen: Qg8+, the 18th move searched, skewers the black queen. Qe3+ and Qg6+ also
// give check, and every other move is quiet.
const char* skewer = "8/8/3pk3/3q1p2/5P2/6Q1/8/5K2 w - - 2 8";

bool isQuietMove(const Move& move) {
    return move.type == MoveType::Quiet || move.type == MoveType::DoublePawnPush ||
           move.type == MoveType::KingCastle || move.type == MoveType::QueenCastle;
}

bool sameMove(const Move& a, const Move& b) {
    return a.from == b.from && a.to == b.to && a.promotionPiece == b.promotionPiece;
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

Move findMove(Board& board, const std::string& uci) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    for (int i = 0; i < moves.count; ++i) {
        if (moves.moves[i].toUCI() == uci) {
            return moves.moves[i];
        }
    }

    return Move{};
}

// The node's legal moves in the order a search without a table move, killers or history tries
// them, unless those are given
std::vector<Move> searchOrder(Board& board, const Move& ttMove = Move{},
                              const Search::MoveOrdering* ordering = nullptr, int ply = 0) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves, ttMove, ordering, ply);
    return std::vector<Move>(moves.moves, moves.moves + moves.count);
}

int orderedIndex(Board& board, const std::string& uci) {
    const std::vector<Move> moves = searchOrder(board);

    for (std::size_t i = 0; i < moves.size(); ++i) {
        if (moves[i].toUCI() == uci) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

bool givesCheck(Board& board, const Move& move) {
    UndoState undo;
    board.makeMove(move, undo);
    const bool check = MoveGenerator::isKingInCheck(board, board.isWhiteToMove());
    board.unmakeMove(move, undo);
    return check;
}

// The moves late move pruning may skip in a node that fails low: from index first on in search
// order, the quiet moves that give no check and are not killers. The positions this is used on
// have no repetitions and no stalemating moves.
std::vector<std::string> lateQuietMoves(Board& board, int first, const Move& ttMove = Move{},
                                        const Search::MoveOrdering* ordering = nullptr,
                                        int ply = 0) {
    const std::vector<Move> moves = searchOrder(board, ttMove, ordering, ply);
    std::vector<std::string> late;

    for (std::size_t i = static_cast<std::size_t>(first); i < moves.size(); ++i) {
        const bool killer = ordering != nullptr && (sameMove(moves[i], ordering->killers[ply][0]) ||
                                                    sameMove(moves[i], ordering->killers[ply][1]));

        if (isQuietMove(moves[i]) && !killer && !givesCheck(board, moves[i])) {
            late.push_back(moves[i].toUCI());
        }
    }

    return late;
}

int staticEval(const Board& board) {
    const int eval = Evaluation::evaluate(board);
    return board.isWhiteToMove() ? eval : -eval;
}

struct Options {
    bool lateMovePruning = true;
    bool futilityPruning = false;
    bool lateMoveReductions = false;
    int ply = 0;
    TranspositionTable* tt = nullptr;
    Search::MoveOrdering* ordering = nullptr;
};

struct NodeResult {
    int score = 0;
    // Main and quiescence search nodes together
    std::uint64_t nodes = 0;
    std::uint64_t prunedMoves = 0;
    std::uint64_t futilityPrunedMoves = 0;
    std::uint64_t reducedSearches = 0;
};

// Searches the node with only late move pruning enabled, unless options say otherwise
NodeResult searchNode(Board& board, int depth, int alpha, int beta, const Options& options = {}) {
    Search::Control control;
    control.lateMovePruning = options.lateMovePruning;
    control.futilityPruning = options.futilityPruning;
    control.lateMoveReductions = options.lateMoveReductions;

    NodeResult result;
    result.score = Search::negamax(board, depth, options.ply, alpha, beta, &result.nodes,
                                   &result.nodes, options.tt, nullptr, &control, options.ordering);
    result.prunedMoves = control.lateMovePrunedMoves;
    result.futilityPrunedMoves = control.futilityPrunedMoves;
    result.reducedSearches = control.reducedSearches;
    return result;
}

// Moves skipped at depth one, where the node's children are all in quiescence search and the count
// is the node's own, with a null window far above the static eval
std::uint64_t prunedAtDepthOne(const char* fen, int margin = 1000) {
    Board board;
    board.loadFEN(fen);
    const int alpha = staticEval(board) + margin;
    return searchNode(board, 1, alpha, alpha + 1).prunedMoves;
}

// The node's moves, in search order, that a null window search far above the static eval left in
// the table. With two or more plies left every child searched fails high on its first reply and is
// stored, so these are the moves the node searched rather than skipped.
std::vector<std::string> searchedMoves(Board& board, int depth, const Options& options = {}) {
    TranspositionTable tt(1);
    Options withTable = options;
    withTable.tt = &tt;
    const int alpha = staticEval(board) + 1000;
    searchNode(board, depth, alpha, alpha + 1, withTable);

    std::vector<std::string> searched;

    for (const Move& move : searchOrder(board)) {
        UndoState undo;
        board.makeMove(move, undo);
        const std::uint64_t hits = tt.getHits();
        int score = 0;
        Move stored{};
        tt.probe(board.getHash(), 0, -infinity, infinity, 1, score, stored);
        board.unmakeMove(move, undo);

        if (tt.getHits() != hits) {
            searched.push_back(move.toUCI());
        }
    }

    return searched;
}

// The node's moves in search order without those given
std::vector<std::string> movesExcept(Board& board, const std::vector<std::string>& excluded) {
    std::vector<std::string> rest;

    for (const Move& move : searchOrder(board)) {
        bool found = false;

        for (const std::string& uci : excluded) {
            found = found || uci == move.toUCI();
        }

        if (!found) {
            rest.push_back(move.toUCI());
        }
    }

    return rest;
}

// Every other pruning technique stays enabled, as in the engine
std::vector<Search::IterationInfo> iterate(Board& board, int depth, bool lateMovePruning) {
    std::vector<Search::IterationInfo> iterations;
    Search::Limits limits;
    limits.depth = depth;
    limits.lateMovePruning = lateMovePruning;
    Search::findBestMove(board, limits, nullptr, [&iterations](const Search::IterationInfo& info) {
        iterations.push_back(info);
    });
    return iterations;
}

} // namespace

TEST_CASE("Late move pruning searches four, seven and twelve moves with one to three plies left") {
    EXPECT_EQ(3, Search::lateMovePruningMaxDepth);
    EXPECT_EQ(4, Search::lateMovePruningMoves(1));
    EXPECT_EQ(7, Search::lateMovePruningMoves(2));
    EXPECT_EQ(12, Search::lateMovePruningMoves(3));
}

TEST_CASE("Late move pruning skips the quiet moves after the fourth with one ply left") {
    Board board;
    board.loadFEN(quiet);
    const std::vector<Move> moves = searchOrder(board);
    EXPECT_EQ(33, static_cast<int>(moves.size()));

    // Moves 4 to 31 are skipped. The 4th is quiet like the 5th, so the boundary is exact.
    EXPECT_TRUE(isQuietMove(moves[3]) && isQuietMove(moves[4]));
    EXPECT_EQ(std::size_t{28}, lateQuietMoves(board, 4).size());

    const std::uint64_t hash = board.getHash();
    const int alpha = staticEval(board) + 1000;
    const NodeResult pruned = searchNode(board, 1, alpha, alpha + 1);
    EXPECT_EQ(std::uint64_t{28}, pruned.prunedMoves);

    // The node fails low, and returns alpha, as nothing bounds what the skipped moves score. A
    // search of every move returns its best score, which is lower.
    EXPECT_EQ(alpha, pruned.score);
    const NodeResult exact = searchNode(board, 1, alpha, alpha + 1, {.lateMovePruning = false});
    EXPECT_EQ(std::uint64_t{0}, exact.prunedMoves);
    EXPECT_TRUE(exact.score < alpha);
    EXPECT_TRUE(exact.nodes > pruned.nodes);

    // Skipped moves are taken back
    EXPECT_EQ(hash, board.getHash());
}

TEST_CASE("The number of moves searched grows with depth, and deeper nodes skip none") {
    Board board;
    board.loadFEN(quiet);
    const std::uint64_t hash = board.getHash();

    // Two and three plies left search the first seven and twelve moves, then the losing capture
    EXPECT_TRUE(movesExcept(board, lateQuietMoves(board, 7)) == searchedMoves(board, 2));
    EXPECT_TRUE(movesExcept(board, lateQuietMoves(board, 12)) == searchedMoves(board, 3));
    EXPECT_EQ(std::size_t{25}, lateQuietMoves(board, 7).size());
    EXPECT_EQ(std::size_t{20}, lateQuietMoves(board, 12).size());

    // Four plies left search every move
    EXPECT_EQ(std::size_t{33}, searchedMoves(board, 4).size());
    EXPECT_TRUE(searchedMoves(board, 4, {.lateMovePruning = false}) == searchedMoves(board, 4));
    EXPECT_EQ(std::size_t{33}, searchedMoves(board, 3, {.lateMovePruning = false}).size());

    EXPECT_EQ(hash, board.getHash());
}

TEST_CASE("Late move pruning skips nothing in PV nodes, mate windows, check or near the limit") {
    Board board;
    board.loadFEN(quiet);
    const int alpha = staticEval(board) + 1000;
    EXPECT_TRUE(searchNode(board, 1, alpha, alpha + 1).prunedMoves > 0);

    // PV nodes, whose scores must be exact
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, alpha, alpha + 2).prunedMoves);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, -infinity, infinity).prunedMoves);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 2, alpha, alpha + 2).prunedMoves);

    // Windows that only a mate can beat
    EXPECT_TRUE(searchNode(board, 1, mateThreshold - 2, mateThreshold - 1).prunedMoves > 0);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, mateThreshold - 1, mateThreshold).prunedMoves);
    EXPECT_EQ(std::uint64_t{0}, searchNode(board, 1, mateScore - 4, mateScore - 3).prunedMoves);

    // Disabled, or without control: the same search as one that cannot prune
    const NodeResult disabled = searchNode(board, 1, alpha, alpha + 1, {.lateMovePruning = false});
    std::uint64_t nodes = 0;
    const int exact = Search::negamax(board, 1, 0, alpha, alpha + 1, &nodes, &nodes);
    EXPECT_EQ(std::uint64_t{0}, disabled.prunedMoves);
    EXPECT_EQ(nodes, disabled.nodes);
    EXPECT_EQ(exact, disabled.score);

    // In check: the rook checks from e7 but not from d7. In check the king has six quiet evasions,
    // two more than are searched with one ply left.
    Board inCheck;
    inCheck.loadFEN("4k3/4r3/8/8/4K3/8/8/1N6 w - - 0 1");
    EXPECT_EQ(std::size_t{6}, lateQuietMoves(inCheck, 0).size());
    EXPECT_TRUE(prunedAtDepthOne("4k3/3r4/8/8/4K3/8/8/1N6 w - - 0 1") > 0);
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne("4k3/4r3/8/8/4K3/8/8/1N6 w - - 0 1"));

    // The fifty-move limit: a quiet move at clock 99 reaches it, one at clock 98 does not
    const std::string placement = "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R2QKB1R w KQ - ";
    const std::string atClock98 = placement + "98 60";
    const std::string atClock99 = placement + "99 60";
    EXPECT_EQ(std::uint64_t{28}, prunedAtDepthOne(atClock98.c_str()));
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne(atClock99.c_str()));

    // With three plies left the limit is reached from clock 97
    Board at96;
    at96.loadFEN((placement + "96 60").c_str());
    Board at97;
    at97.loadFEN((placement + "97 60").c_str());
    EXPECT_TRUE(movesExcept(at96, lateQuietMoves(at96, 12)) == searchedMoves(at96, 3));
    EXPECT_EQ(std::size_t{33}, searchedMoves(at97, 3).size());
}

TEST_CASE("Late move pruning needs a piece to move, whatever the opponent has") {
    // White has only pawns: every move is a king or pawn move, any of which may decide the ending
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne("4k1n1/8/8/8/8/8/PPPP4/4K3 w - - 0 1"));
    EXPECT_EQ(std::uint64_t{0}, prunedAtDepthOne("4k3/pppp4/8/8/8/8/PPPP4/4K3 w - - 0 1"));

    // White has a knight, Black only pawns
    EXPECT_TRUE(prunedAtDepthOne("4k3/pppp4/8/8/8/8/8/1N2K3 w - - 0 1") > 0);
    EXPECT_TRUE(prunedAtDepthOne("4k3/pppp4/8/8/8/8/PPPP4/1N2K3 w - - 0 1") > 0);
}

TEST_CASE("Pawn endings are searched without late move pruning") {
    const char* endings[] = {
        "8/k7/3p4/p2P1p2/P2P1P2/8/8/K7 w - - 0 1",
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
            EXPECT_EQ(std::uint64_t{0}, pruned[i].lateMovePrunedMoves);
            EXPECT_EQ(unpruned[i].score, pruned[i].score);
            EXPECT_EQ(unpruned[i].nodes, pruned[i].nodes);
        }
    }
}

TEST_CASE("Late move pruning searches captures, promotions and checks wherever they are ordered") {
    const char* positions[] = {
        kiwipete,
        quiet,
        skewer,
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "1n2k3/P7/8/8/8/8/8/1N2K3 w - - 0 1",
        // En passant after a capture of the queen
        "rnb1kbnr/ppp2ppp/8/3pP3/6q1/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3",
        // Castling puts the rook on the black king's file
        "5k2/8/8/8/8/n7/8/4K2R w K - 0 1",
        // Every knight move discovers check
        "4k3/8/8/4N3/8/8/8/q3RK2 w - - 0 1",
        // The pinned rook has pseudo-legal moves along the rank, which are not counted
        "3r2k1/8/8/8/3R4/8/2N5/3K4 w - - 0 1",
    };

    int protectedLate = 0;

    for (const char* fen : positions) {
        Board board;
        board.loadFEN(fen);
        EXPECT_FALSE(MoveGenerator::isKingInCheck(board, board.isWhiteToMove()));

        const std::vector<Move> moves = searchOrder(board);

        for (std::size_t i = 4; i < moves.size(); ++i) {
            protectedLate += !isQuietMove(moves[i]) || givesCheck(board, moves[i]);
        }

        const std::uint64_t hash = board.getHash();
        const int alpha = staticEval(board) + 3000;
        const NodeResult result = searchNode(board, 1, alpha, alpha + 1);
        EXPECT_EQ(lateQuietMoves(board, 4).size(), result.prunedMoves);
        EXPECT_EQ(alpha, result.score);

        // Skipped moves are taken back
        EXPECT_EQ(hash, board.getHash());
    }

    EXPECT_TRUE(protectedLate > 20);

    // The moves that are searched are those that can beat alpha: Qg8+ wins the queen after the
    // quiet moves before it are skipped, and Qe3+ and Qg6+ are searched too
    Board board;
    board.loadFEN(skewer);
    EXPECT_EQ(17, orderedIndex(board, "g3g8"));
    const int alpha = staticEval(board) + 300;
    const NodeResult result = searchNode(board, 1, alpha, alpha + 1);
    EXPECT_TRUE(result.score > alpha);
    EXPECT_EQ(std::uint64_t{11}, result.prunedMoves);
}

TEST_CASE("Late move pruning searches killers wherever they are ordered") {
    // With a quiet table move first and three winning captures, the killers come fifth and sixth
    Board board;
    board.loadFEN(kiwipete);
    const Move ttMove = findMove(board, "a2a3");
    Search::MoveOrdering ordering;
    ordering.killers[0] = {findMove(board, "d2g5"), findMove(board, "e1d1")};

    const std::vector<Move> moves = searchOrder(board, ttMove, &ordering);
    EXPECT_EQ(std::string("a2a3"), moves[0].toUCI());
    EXPECT_EQ(std::string("d2g5"), moves[4].toUCI());
    EXPECT_EQ(std::string("e1d1"), moves[5].toUCI());

    TranspositionTable tt(1);
    tt.store(board.getHash(), 0, 0, TranspositionTable::Bound::Exact, ttMove, 0);

    const int alpha = staticEval(board) + 1000;
    const NodeResult result =
        searchNode(board, 1, alpha, alpha + 1, {.tt = &tt, .ordering = &ordering});
    EXPECT_EQ(lateQuietMoves(board, 4, ttMove, &ordering).size(), result.prunedMoves);
    EXPECT_EQ(lateQuietMoves(board, 4, ttMove).size() - 2, result.prunedMoves);
}

TEST_CASE("Late move pruning does not skip draws that beat alpha") {
    // A queen down, White can repeat the position twice reached after Kf2, the 7th move
    Board repeated;
    repeated.loadFEN("3q4/4k3/2p5/3p4/8/8/4K3/N7 w - - 0 1");
    playMoves(repeated, {"e2f2", "e7e8", "f2e2", "e8e7", "e2f2", "e7e8", "f2e2", "e8e7"});
    EXPECT_EQ(6, orderedIndex(repeated, "e2f2"));
    const int alpha = -300;
    EXPECT_TRUE(staticEval(repeated) < alpha);

    NodeResult result = searchNode(repeated, 1, alpha, alpha + 1);
    EXPECT_EQ(0, result.score);
    EXPECT_TRUE(result.prunedMoves > 0);

    // The same position reached without a repetition is lost, and Kf2 is skipped with the rest
    Board fresh;
    fresh.loadFEN("3q4/4k3/2p5/3p4/8/8/4K3/N7 w - - 0 1");
    result = searchNode(fresh, 1, alpha, alpha + 1);
    EXPECT_EQ(alpha, result.score);
    EXPECT_EQ(lateQuietMoves(fresh, 4).size(), result.prunedMoves);

    struct Stalemate {
        const char* fen;
        const char* move;
        int index;
        int alpha;
    };

    // Black has a bishop, but the move leaves it pinned or boxed in, its pawns blocked and its king
    // without a square. White is behind, so below zero the draw is worth finding.
    const Stalemate stalemates[] = {
        {"7k/7b/p3pK2/p3p3/p3p3/p3p3/P3P3/7R w - - 0 1", "f6f7", 16, -50},
        {"4R1bk/p7/p3p3/p3p1K1/P3p3/4P3/8/8 w - - 0 1", "g5g6", 10, -77},
    };

    for (const Stalemate& stalemate : stalemates) {
        Board board;
        board.loadFEN(stalemate.fen);
        EXPECT_EQ(stalemate.index, orderedIndex(board, stalemate.move));

        result = searchNode(board, 1, stalemate.alpha, stalemate.alpha + 1);
        EXPECT_EQ(0, result.score);
        EXPECT_TRUE(result.prunedMoves > 0);

        // From zero the stalemate cannot beat alpha, and it is skipped with the other moves
        result = searchNode(board, 1, 0, 1);
        EXPECT_EQ(0, result.score);
        EXPECT_EQ(lateQuietMoves(board, 4).size(), result.prunedMoves);

        playMoves(board, {stalemate.move});
        MoveList replies;
        MoveGenerator::generateLegalMoves(board, replies);
        EXPECT_EQ(0, replies.count);
        EXPECT_FALSE(MoveGenerator::isKingInCheck(board, board.isWhiteToMove()));
    }
}

TEST_CASE("While every searched move is mated, late moves are searched for a defence") {
    // After f7, every knight move lets f8=Q mate. The king moves come after them, and Kb8, the
    // fifth, is the only defence.
    Board board;
    board.loadFEN("2k5/R4P2/8/K7/7P/7n/8/8 b - - 0 39");
    const std::vector<Move> moves = searchOrder(board);
    EXPECT_EQ(std::string("c8b8"), moves[4].toUCI());

    for (int i = 0; i < 4; ++i) {
        UndoState undo;
        board.makeMove(moves[i], undo);
        EXPECT_TRUE(-Search::negamax(board, 0, 1, -infinity, infinity) <= -mateThreshold);
        board.unmakeMove(moves[i], undo);
    }

    const int alpha = staticEval(board) - 400;
    const int exact = Search::negamax(board, 1, 0, alpha, alpha + 1);
    EXPECT_TRUE(exact > alpha && exact < mateThreshold);

    const NodeResult result = searchNode(board, 1, alpha, alpha + 1);
    EXPECT_EQ(exact, result.score);

    // Once a defence has been searched, the moves after it may be skipped
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
    const int highAlpha = staticEval(board) + 1000;
    const NodeResult high = searchNode(board, 1, highAlpha, highAlpha + 1);
    EXPECT_EQ(highAlpha, high.score);
    EXPECT_TRUE(high.prunedMoves > 0);
}

TEST_CASE("A node that skips late moves keeps the scores and distances of known mates") {
    struct MateScenario {
        const char* fen;
        int depth;
        int expected;
    };

    const MateScenario mates[] = {
        // Win at Chess 1: a quiet queen sacrifice, then mate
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

TEST_CASE("Checkmate and stalemate are scored before late move pruning") {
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
            const NodeResult result = searchNode(board, depth, alpha, alpha + 1, {.ply = 1});
            EXPECT_EQ(terminal.score, result.score);
            EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
        }
    }
}

TEST_CASE("A fail low that skipped late moves is not stored, and a fail high is") {
    Board board;
    board.loadFEN(quiet);
    const int alpha = staticEval(board) + 1000;

    TranspositionTable tt(1);
    NodeResult result = searchNode(board, 1, alpha, alpha + 1, {.tt = &tt});
    EXPECT_EQ(alpha, result.score);
    EXPECT_TRUE(result.prunedMoves > 0);

    int stored = 0;
    Move move{};
    EXPECT_FALSE(tt.probe(board.getHash(), 0, -infinity, infinity, 0, stored, move));
    EXPECT_EQ(std::uint64_t{0}, tt.getHits());

    // Nor does it replace what the table knows about the position
    tt.store(board.getHash(), 1, staticEval(board), TranspositionTable::Bound::Lower, Move{}, 0);
    searchNode(board, 1, alpha, alpha + 1, {.tt = &tt});
    EXPECT_TRUE(tt.probe(board.getHash(), 1, alpha - 2000, staticEval(board), 0, stored, move));
    EXPECT_EQ(staticEval(board), stored);

    // A fail low that searched every move is stored
    TranspositionTable searchedTable(1);
    result =
        searchNode(board, 1, alpha, alpha + 1, {.lateMovePruning = false, .tt = &searchedTable});
    EXPECT_TRUE(searchedTable.probe(board.getHash(), 1, alpha, alpha + 1, 0, stored, move));
    EXPECT_EQ(result.score, stored);

    // So is a fail high after skipped moves, whose score comes from a move that was searched
    Board skewered;
    skewered.loadFEN(skewer);
    const int skewerAlpha = staticEval(skewered) + 300;
    TranspositionTable skewerTable(1);
    result = searchNode(skewered, 1, skewerAlpha, skewerAlpha + 1, {.tt = &skewerTable});
    EXPECT_TRUE(result.prunedMoves > 0);
    EXPECT_TRUE(result.score > skewerAlpha);
    EXPECT_TRUE(
        skewerTable.probe(skewered.getHash(), 1, skewerAlpha, skewerAlpha + 1, 0, stored, move));
    EXPECT_EQ(result.score, stored);
    EXPECT_EQ(std::string("g3g8"), move.toUCI());

    // And a later search without pruning that reads the table agrees with one that does not
    EXPECT_EQ(Search::negamax(skewered, 1, 0, skewerAlpha, skewerAlpha + 1) > skewerAlpha,
              Search::negamax(skewered, 1, 0, skewerAlpha, skewerAlpha + 1, nullptr, nullptr,
                              &skewerTable) > skewerAlpha);
}

TEST_CASE("A fail low that skipped late moves reports the draws its searched moves relied on") {
    // At clock 98 Rd2 repeats a position and Re2+ leaves Black only quiet replies, which reach the
    // fifty-move limit. Both are searched while later quiet moves are skipped, and the node fails
    // low. It is not stored, but the nodes above it must not store what relies on those draws.
    Board board;
    board.loadFEN("4k3/2q5/8/8/8/8/5PPP/3R2K1 w - - 90 1");
    playMoves(board, {"d1d2", "c7c5", "d2d1", "c5c7", "d1d2", "c7c5", "d2b2", "c5c7"});
    EXPECT_EQ(98, board.getHalfmoveClock());
    EXPECT_TRUE(orderedIndex(board, "b2d2") >= 4);

    const int alpha = 111;
    Search::Control control;
    control.lateMovePruning = true;
    int historyPly = std::numeric_limits<int>::max();
    int clockPly = std::numeric_limits<int>::max();
    const int score = Search::negamax(board, 1, 1, alpha, alpha + 1, nullptr, nullptr, nullptr,
                                      &historyPly, &control, nullptr, &clockPly);

    EXPECT_EQ(alpha, score);
    EXPECT_TRUE(control.lateMovePrunedMoves > 0);

    // The repeated position is eight plies before Rd2's child at ply 2, and the fifty-move draw
    // reaches back 100 plies from Re2+'s grandchild at ply 3
    EXPECT_EQ(-6, historyPly);
    EXPECT_EQ(-97, clockPly);
}

TEST_CASE("A bound stored above a fail low that skipped late moves keeps its guess") {
    // An accepted cost of the heuristic: a guessed fail low is not stored, but the node above it
    // stores a bound that relies on it. Here Ka5 is searched first, and the reply node skips the
    // king moves that keep Black above alpha, so Ka5 fails high on a score the position does not
    // reach.
    Board board;
    board.loadFEN("1k6/3n1P2/1K6/7P/8/8/8/8 w - - 0 44");
    EXPECT_EQ(std::string("b6a5"), searchOrder(board).front().toUCI());
    EXPECT_EQ(-90, Search::negamax(board, 2, 0, -infinity, infinity));
    EXPECT_TRUE(searchNode(board, 2, -78, -77, {.lateMovePruning = false}).score <= -78);

    TranspositionTable tt(1);
    int historyPly = std::numeric_limits<int>::max();
    int clockPly = std::numeric_limits<int>::max();
    Search::Control control;
    control.lateMovePruning = true;
    EXPECT_EQ(-77, Search::negamax(board, 2, 0, -78, -77, nullptr, nullptr, &tt, &historyPly,
                                   &control, nullptr, &clockPly));
    EXPECT_TRUE(control.lateMovePrunedMoves > 0);

    // No draw is relied on, so nothing is reported and the bound holds at any clock
    EXPECT_EQ(std::numeric_limits<int>::max(), historyPly);
    EXPECT_EQ(std::numeric_limits<int>::max(), clockPly);

    // The reply node guessed: it skipped moves that beat alpha and was not stored
    UndoState undo;
    const Move ka5 = findMove(board, "b6a5");
    board.makeMove(ka5, undo);
    EXPECT_TRUE(Search::negamax(board, 1, 1, 77, 78) > 77);
    EXPECT_EQ(77, searchNode(board, 1, 77, 78, {.ply = 1}).score);
    int stored = 0;
    Move move{};
    EXPECT_FALSE(tt.probe(board.getHash(), 0, -infinity, infinity, 1, stored, move));
    EXPECT_EQ(std::uint64_t{0}, tt.getHits());
    board.unmakeMove(ka5, undo);

    // The root stored a lower bound of -77 at depth 2 on Ka5, which holds at any clock
    EXPECT_TRUE(tt.probe(board.getHash(), 2, -78, -77, 0, stored, move));
    EXPECT_EQ(-77, stored);
    EXPECT_EQ(std::string("b6a5"), move.toUCI());
    bool clockDependent = true;
    EXPECT_TRUE(tt.probe(board.getHash(), 2, -78, -77, 0, stored, move, 60, &clockDependent));
    EXPECT_FALSE(clockDependent);
    EXPECT_FALSE(tt.probe(board.getHash(), 2, -77, -76, 0, stored, move));
    EXPECT_FALSE(tt.probe(board.getHash(), 2, -infinity, infinity, 0, stored, move));
    EXPECT_FALSE(tt.probe(board.getHash(), 3, -78, -77, 0, stored, move));

    // A later search without late move pruning that reads the table inherits the wrong verdict,
    // while a full window search, which cannot use a lower bound, still finds the exact score
    EXPECT_EQ(-77, searchNode(board, 2, -78, -77, {.lateMovePruning = false, .tt = &tt}).score);
    EXPECT_EQ(-77, searchNode(board, 2, -90, -89, {.lateMovePruning = false, .tt = &tt}).score);
    EXPECT_EQ(-90, Search::negamax(board, 2, 0, -infinity, infinity, nullptr, nullptr, &tt));

    // With the table cleared it is right again
    tt.clear();
    EXPECT_TRUE(searchNode(board, 2, -78, -77, {.lateMovePruning = false, .tt = &tt}).score <= -78);
    EXPECT_TRUE(searchNode(board, 2, -90, -89, {.lateMovePruning = false, .tt = &tt}).score <= -90);
    EXPECT_EQ(-90, Search::negamax(board, 2, 0, -infinity, infinity, nullptr, nullptr, &tt));
}

TEST_CASE("The node above a fail low that skipped late moves stores only what its draws allow") {
    // The parent of the clock-98 node above, ordered c5c7 first by a table move. That node skips
    // late moves and fails low, so the parent fails high on c5c7 and receives its draw tags.
    const auto searchParent = [](Board& parent, TranspositionTable& tt, int& historyPly,
                                 int& clockPly) {
        tt.store(parent.getHash(), 0, 0, TranspositionTable::Bound::Upper, findMove(parent, "c5c7"),
                 0);
        Search::Control control;
        control.lateMovePruning = true;
        historyPly = std::numeric_limits<int>::max();
        clockPly = std::numeric_limits<int>::max();
        EXPECT_EQ(-111, Search::negamax(parent, 2, 0, -112, -111, nullptr, nullptr, &tt,
                                        &historyPly, &control, nullptr, &clockPly));
        EXPECT_TRUE(control.lateMovePrunedMoves > 0);
    };

    int stored = 0;
    Move move{};
    int historyPly = 0;
    int clockPly = 0;

    // Reached by repeating moves, the child's Rd2 relies on a repetition above the parent, which
    // therefore stores nothing and leaves the table move's entry in place
    Board repeated;
    repeated.loadFEN("4k3/2q5/8/8/8/8/5PPP/3R2K1 w - - 90 1");
    playMoves(repeated, {"d1d2", "c7c5", "d2d1", "c5c7", "d1d2", "c7c5", "d2b2"});
    TranspositionTable repeatedTable(1);
    searchParent(repeated, repeatedTable, historyPly, clockPly);
    EXPECT_EQ(-6, historyPly);
    EXPECT_EQ(-97, clockPly);
    EXPECT_FALSE(repeatedTable.probe(repeated.getHash(), 2, -112, -111, 0, stored, move, 97));
    EXPECT_TRUE(repeatedTable.probe(repeated.getHash(), 0, 0, 1, 0, stored, move, 97));
    EXPECT_EQ(0, stored);

    // The same position without that history relies only on the fifty-move draw, so the parent's
    // fail high is stored for its clock alone
    Board fresh;
    fresh.loadFEN("4k3/8/8/2q5/8/8/1R3PPP/6K1 b - - 97 1");
    EXPECT_EQ(fresh.getHash(), repeated.getHash());
    TranspositionTable freshTable(1);
    searchParent(fresh, freshTable, historyPly, clockPly);
    EXPECT_EQ(std::numeric_limits<int>::max(), historyPly);
    EXPECT_EQ(-97, clockPly);
    bool clockDependent = false;
    EXPECT_TRUE(
        freshTable.probe(fresh.getHash(), 2, -112, -111, 0, stored, move, 97, &clockDependent));
    EXPECT_EQ(-111, stored);
    EXPECT_TRUE(clockDependent);
    EXPECT_FALSE(freshTable.probe(fresh.getHash(), 2, -112, -111, 0, stored, move, 0));
}

TEST_CASE("Futility pruning takes the quiet moves it can skip before late move pruning") {
    Board board;
    board.loadFEN(quiet);
    const int bound = staticEval(board) + Search::futilityMargin;

    // Far enough below alpha, futility pruning skips every quiet move after the first, and the node
    // returns its bound rather than alpha
    NodeResult result = searchNode(board, 1, bound + 50, bound + 51,
                                   {.lateMovePruning = true, .futilityPruning = true});
    EXPECT_EQ(std::uint64_t{31}, result.futilityPrunedMoves);
    EXPECT_EQ(std::uint64_t{0}, result.prunedMoves);
    EXPECT_EQ(bound, result.score);

    // Closer to alpha, only late move pruning applies
    result =
        searchNode(board, 1, bound - 1, bound, {.lateMovePruning = true, .futilityPruning = true});
    EXPECT_EQ(std::uint64_t{0}, result.futilityPrunedMoves);
    EXPECT_EQ(std::uint64_t{28}, result.prunedMoves);
    EXPECT_EQ(bound - 1, result.score);
}

TEST_CASE("Late move pruning skips moves late move reductions would have reduced") {
    // With three plies left moves from the fourth on are reduced, and from the thirteenth on
    // skipped. The children have too few plies left to reduce, so the counts are the node's own.
    Board board;
    board.loadFEN(quiet);
    const int alpha = staticEval(board) + 1000;

    const NodeResult reduced = searchNode(board, 3, alpha, alpha + 1,
                                          {.lateMovePruning = false, .lateMoveReductions = true});
    EXPECT_EQ(std::uint64_t{29}, reduced.reducedSearches);

    const NodeResult both = searchNode(board, 3, alpha, alpha + 1,
                                       {.lateMovePruning = true, .lateMoveReductions = true});
    EXPECT_EQ(std::uint64_t{9}, both.reducedSearches);
    EXPECT_EQ(alpha, both.score);

    // Reductions do not change which moves are skipped
    EXPECT_TRUE(searchedMoves(board, 3) ==
                searchedMoves(board, 3, {.lateMovePruning = true, .lateMoveReductions = true}));
}

TEST_CASE("Late move pruning agrees with an unpruned search on random games") {
    // Positions from random games, from the middlegame to bare endings, searched to depth 1 near
    // the static eval. Skipped moves can make a node fail low wrongly, which is the heuristic's
    // accepted cost. But a fail high comes from a searched move, whose score is exact with one ply
    // left, and so does what is stored in the table. A fail low that skipped moves returns alpha.
    const char* starts[] = {
        kiwipete,
        quiet,
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "8/5pk1/4r1p1/7p/R6P/6P1/5PK1/8 w - - 0 1",
        "8/2k5/1p1b4/p2p4/P2P2n1/1P3K2/3B4/8 w - - 0 1",
        "8/5k2/3p4/q2P1p2/5P2/8/4KQ2/8 b - - 0 1",
    };

    std::mt19937 random(20261206);
    std::uint64_t prunedMoves = 0;
    int nodes = 0;
    int prunedFailLows = 0;
    int wrongFailHighs = 0;
    int notAlpha = 0;
    int wrongFromTable = 0;
    int disabledDiffers = 0;
    TranspositionTable tt(1);

    for (int game = 0; game < 120; ++game) {
        Board board;
        board.loadFEN(starts[game % 6]);

        for (int move = 0; move < 60; ++move) {
            MoveList moves;
            MoveGenerator::generateLegalMoves(board, moves);

            if (moves.count == 0) {
                break;
            }

            UndoState undo;
            board.makeMove(moves.moves[random() % moves.count], undo);

            const int alpha = staticEval(board) + static_cast<int>(random() % 500) - 200;
            tt.clear();
            const NodeResult pruned = searchNode(board, 1, alpha, alpha + 1, {.ply = 1, .tt = &tt});
            const int exact = Search::negamax(board, 1, 1, alpha, alpha + 1);

            ++nodes;
            prunedMoves += pruned.prunedMoves;
            wrongFailHighs += pruned.score > alpha && exact <= alpha;

            if (pruned.prunedMoves > 0 && pruned.score <= alpha) {
                ++prunedFailLows;
                notAlpha += pruned.score != alpha;
            }

            const int window = alpha - static_cast<int>(random() % 300);
            const bool fromTable =
                Search::negamax(board, 1, 1, window, window + 1, nullptr, nullptr, &tt) > window;
            wrongFromTable +=
                fromTable != (Search::negamax(board, 1, 1, window, window + 1) > window);

            disabledDiffers +=
                searchNode(board, 1, alpha, alpha + 1, {.lateMovePruning = false, .ply = 1})
                    .score != exact;
        }
    }

    EXPECT_TRUE(nodes > 5000);
    EXPECT_TRUE(prunedMoves > 10000);
    EXPECT_TRUE(prunedFailLows > 1000);
    EXPECT_EQ(0, wrongFailHighs);
    EXPECT_EQ(0, notAlpha);
    EXPECT_EQ(0, wrongFromTable);
    EXPECT_EQ(0, disabledDiffers);
}

TEST_CASE("Interrupting a search that skips late moves restores the board") {
    Board board;
    board.loadFEN(kiwipete);
    const Board original = board;
    const std::atomic<bool> stopRequested = true;
    const int alpha = staticEval(board) + 200;

    Search::Control full;
    full.lateMovePruning = true;
    const int fullScore =
        Search::negamax(board, 4, 0, alpha, alpha + 1, nullptr, nullptr, nullptr, nullptr, &full);
    EXPECT_TRUE(full.lateMovePrunedMoves > 0);

    bool allRestored = true;
    bool allStopped = true;
    bool rootNeverStored = true;

    for (std::uint64_t call = 1; call <= Search::stopCheckInterval; call += call < 64 ? 1 : 29) {
        TranspositionTable tt(1);
        Search::Control control;
        control.lateMovePruning = true;
        control.stopRequested = &stopRequested;
        control.checkCounter = Search::stopCheckInterval - call;

        Search::negamax(board, 4, 0, -infinity, infinity, nullptr, nullptr, &tt, nullptr, &control);

        allRestored = allRestored && board.getHash() == original.getHash() &&
                      board.getHistory() == original.getHistory();
        allStopped = allStopped && control.stopped;

        const std::uint64_t hits = tt.getHits();
        int score = 0;
        Move move{};
        tt.probe(original.getHash(), 0, -infinity, infinity, 0, score, move);
        rootNeverStored = rootNeverStored && tt.getHits() == hits;
    }

    EXPECT_TRUE(allRestored);
    EXPECT_TRUE(allStopped);
    EXPECT_TRUE(rootNeverStored);

    // A stop condition that is read but not set has no effect
    const std::atomic<bool> notRequested = false;
    Search::Control unset;
    unset.lateMovePruning = true;
    unset.stopRequested = &notRequested;
    EXPECT_EQ(fullScore, Search::negamax(board, 4, 0, alpha, alpha + 1, nullptr, nullptr, nullptr,
                                         nullptr, &unset));
    EXPECT_FALSE(unset.stopped);
    EXPECT_EQ(full.lateMovePrunedMoves, unset.lateMovePrunedMoves);
}

TEST_CASE("Iterative deepening reports late move pruned moves and can disable pruning") {
    Board board;
    board.loadFEN(kiwipete);

    const auto pruned = iterate(board, 6, true);
    const auto unpruned = iterate(board, 6, false);

    EXPECT_EQ(std::size_t{6}, pruned.size());
    EXPECT_EQ(std::size_t{6}, unpruned.size());

    if (pruned.size() == 6 && unpruned.size() == 6) {
        // The root searches every move, and its children are not pruned in the first iteration
        EXPECT_EQ(std::uint64_t{0}, pruned.front().lateMovePrunedMoves);
        EXPECT_TRUE(pruned.back().lateMovePrunedMoves > 0);
        EXPECT_TRUE(pruned.back().nodes < unpruned.back().nodes);

        for (const Search::IterationInfo& info : unpruned) {
            EXPECT_EQ(std::uint64_t{0}, info.lateMovePrunedMoves);
        }

        // Counts accumulate over the iterations of one search
        for (std::size_t i = 1; i < pruned.size(); ++i) {
            EXPECT_TRUE(pruned[i - 1].lateMovePrunedMoves <= pruned[i].lateMovePrunedMoves);
        }
    }

    // The same search twice gives the same result
    const auto again = iterate(board, 6, true);
    EXPECT_EQ(pruned.size(), again.size());

    for (std::size_t i = 0; i < pruned.size() && i < again.size(); ++i) {
        EXPECT_EQ(pruned[i].nodes, again[i].nodes);
        EXPECT_EQ(pruned[i].score, again[i].score);
        EXPECT_EQ(pruned[i].lateMovePrunedMoves, again[i].lateMovePrunedMoves);
    }
}
