#include "Evaluation.h"
#include "MoveGenerator.h"
#include "Search.h"
#include "TestUtils.h"
#include <cstdint>
#include <initializer_list>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int infinity = 1000000;
constexpr int mateScore = 100000;

// Qxd5 gives up the queen for a pawn (-800) without check, and is White's only capture
const char* losingCapture = "4k3/8/2p5/3p4/8/8/8/3QK3 w - - 0 1";

// White is in check and Qxb1, which gives up the queen for a rook (-400), is the only legal move.
// Rxb1 then mates.
const char* onlyEvasionLoses = "1r4k1/8/8/8/8/8/Q4PPP/1r4K1 w - - 0 1";

// Rxd6+ gives up the rook for a pawn (-400), but the check makes the b6 rook take on d6, so it no
// longer guards b8
const char* checkingDeflection = "3k4/1P6/1r1pR3/8/4PP2/K1p5/8/8 w - - 0 1";

// Win at Chess 4: Qxh7+ gives up the queen for a pawn (-800) and mates
const char* queenSacrifice = "r1bq2rk/pp3pbp/2p1p1pQ/7P/3P4/2PB1N2/PP3PPR/2KR4 w - - 0 1";

struct QuiescenceResult {
    int score = 0;
    std::uint64_t qNodes = 0;
    std::uint64_t pruned = 0;
};

QuiescenceResult quiescence(Board& board, bool seePruning, int ply = 0) {
    Search::Control control;
    control.seePruning = seePruning;

    QuiescenceResult result;
    result.score = Search::negamax(board, 0, ply, -infinity, infinity, nullptr, &result.qNodes,
                                   nullptr, nullptr, &control);
    result.pruned = control.seePrunedCaptures;
    return result;
}

QuiescenceResult quiescence(const char* fen, bool seePruning) {
    Board board;
    board.loadFEN(fen);
    return quiescence(board, seePruning);
}

int staticEval(const char* fen) {
    Board board;
    board.loadFEN(fen);
    const int eval = Evaluation::evaluate(board);
    return board.isWhiteToMove() ? eval : -eval;
}

Move findMove(Board& board, const char* uci) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    for (int i = 0; i < moves.count; ++i) {
        if (moves.moves[i].toUCI() == uci) {
            return moves.moves[i];
        }
    }

    EXPECT_TRUE(false);
    return Move{};
}

// Plays moves given in UCI notation, which must be legal
void playMoves(Board& board, std::initializer_list<const char*> moves) {
    for (const char* uci : moves) {
        const Move move = findMove(board, uci);
        UndoState undo;
        board.makeMove(move, undo);
    }
}

bool sameBoardState(const Board& a, const Board& b) {
    for (int piece = 0; piece < PIECE_COUNT; ++piece) {
        if (a.getPieceBitboard(static_cast<Piece>(piece)) !=
            b.getPieceBitboard(static_cast<Piece>(piece))) {
            return false;
        }
    }

    return a.getOccupied() == b.getOccupied() && a.isWhiteToMove() == b.isWhiteToMove() &&
           a.getHash() == b.getHash() && a.getCastlingRights() == b.getCastlingRights() &&
           a.getEnPassantSquare() == b.getEnPassantSquare() &&
           a.getHalfmoveClock() == b.getHalfmoveClock() &&
           a.getFullmoveCounter() == b.getFullmoveCounter() && a.getHistory() == b.getHistory();
}

// Pruning changes nothing here: the score and the nodes searched match quiescence without it
void expectNothingPruned(const char* fen) {
    const QuiescenceResult pruned = quiescence(fen, true);
    const QuiescenceResult exact = quiescence(fen, false);

    EXPECT_EQ(std::uint64_t{0}, pruned.pruned);
    EXPECT_EQ(exact.qNodes, pruned.qNodes);
    EXPECT_EQ(exact.score, pruned.score);
}

std::vector<Search::IterationInfo> iterate(const char* fen, int depth, bool seePruning) {
    Board board;
    board.loadFEN(fen);

    std::vector<Search::IterationInfo> iterations;
    Search::Limits limits;
    limits.depth = depth;
    limits.seePruning = seePruning;
    Search::findBestMove(board, limits, nullptr, [&iterations](const Search::IterationInfo& info) {
        iterations.push_back(info);
    });
    return iterations;
}

} // namespace

TEST_CASE("Quiescence search prunes captures that lose material without check") {
    const QuiescenceResult pruned = quiescence(losingCapture, true);

    EXPECT_EQ(std::uint64_t{1}, pruned.pruned);
    EXPECT_EQ(std::uint64_t{1}, pruned.qNodes);
    EXPECT_EQ(staticEval(losingCapture), pruned.score);

    // Searching the capture gives the same score
    const QuiescenceResult exact = quiescence(losingCapture, false);

    EXPECT_EQ(std::uint64_t{0}, exact.pruned);
    EXPECT_TRUE(exact.qNodes > 1);
    EXPECT_EQ(exact.score, pruned.score);

    // A search without a control prunes nothing
    Board board;
    board.loadFEN(losingCapture);
    EXPECT_EQ(exact.score, Search::negamax(board, 0));
}

TEST_CASE("Winning, equal and nearly equal captures are searched") {
    // Rxd7 wins an undefended rook
    expectNothingPruned("8/3r3p/k7/8/8/8/7P/3R2K1 w - - 0 1");

    // Rxd7 Bxd7 is an even trade
    expectNothingPruned("8/3r3p/k1b5/8/8/8/7P/3R2K1 w - - 0 1");

    // Bxd5 cxd5 gives up a bishop for a knight (-10)
    expectNothingPruned("4k3/8/2p5/3n4/8/1B6/8/4K3 w - - 0 1");

    // Rxd5 exd5 Rxd5 gives up the exchange for a knight and a pawn (-80)
    const char* exchangeForMinor = "4k3/8/4p3/3n4/8/8/3R4/3RK3 w - - 0 1";
    Board board;
    board.loadFEN(exchangeForMinor);
    EXPECT_EQ(-80, Evaluation::staticExchange(board, findMove(board, "d2d5")));
    expectNothingPruned(exchangeForMinor);
}

TEST_CASE("Captures that lose exactly the margin are searched") {
    // Two light-squared bishops and two rooks against three knights on d5: every capture of the
    // pawn loses exactly a pawn. Without promoted pieces no plain capture scores -100.
    const char* exactMargin = "7k/5B2/1n6/3p4/1n3n2/1B6/3R4/3R3K w - - 0 1";
    Board board;
    board.loadFEN(exactMargin);

    for (const char* uci : {"b3d5", "f7d5", "d2d5"}) {
        EXPECT_EQ(-Search::seePruningMargin,
                  Evaluation::staticExchange(board, findMove(board, uci)));
    }

    expectNothingPruned(exactMargin);
}

TEST_CASE("Check evasions are never pruned, so quiescence search still sees checkmate") {
    const QuiescenceResult result = quiescence(onlyEvasionLoses, true);

    // Qxb1 Rxb1#
    EXPECT_EQ(-(mateScore - 2), result.score);
    EXPECT_EQ(quiescence(onlyEvasionLoses, false).score, result.score);
}

TEST_CASE("Losing captures that give check are searched") {
    // Rxd6+ Rxd6 b8=Q+ wins, which standing pat cannot see
    const QuiescenceResult deflection = quiescence(checkingDeflection, true);

    EXPECT_EQ(quiescence(checkingDeflection, false).score, deflection.score);
    EXPECT_TRUE(deflection.score > staticEval(checkingDeflection) + 200);

    // Qxh7+ mates within quiescence search, since every reply is an evasion
    const QuiescenceResult sacrifice = quiescence(queenSacrifice, true);

    EXPECT_EQ(mateScore - 3, sacrifice.score);
    EXPECT_TRUE(sacrifice.pruned > 0);
}

TEST_CASE("Promotions are searched, including underpromotions and ones onto covered squares") {
    // Every promotion on b8, which the knight covers, loses the pawn
    expectNothingPruned("4k3/1P1n4/8/8/8/8/8/4K3 w - - 0 1");

    // Promotions with and without captures, some onto covered squares
    expectNothingPruned("r3k3/1P6/8/3p1p2/2N1B3/8/5PPP/R3K2R w KQq - 0 1");

    // d8=N+ forks the king and queen, which d8=Q does not
    const char* knightFork = "8/1k1P1q1p/8/8/8/8/P7/K7 w - - 0 1";
    expectNothingPruned(knightFork);

    Board board;
    board.loadFEN(knightFork);
    const int score = quiescence(board, true).score;

    const Move queenPromotion = findMove(board, "d7d8q");
    UndoState undo;
    board.makeMove(queenPromotion, undo);
    const int queenScore = -quiescence(board, true, 1).score;
    board.unmakeMove(queenPromotion, undo);

    EXPECT_TRUE(score > queenScore + 200);
}

TEST_CASE("En passant captures are searched") {
    // exd6 wins a pawn
    const char* enPassant = "4k3/7p/8/3pP3/8/8/7P/4K3 w - d6 0 1";
    expectNothingPruned(enPassant);
    EXPECT_TRUE(quiescence(enPassant, true).score > staticEval(enPassant) + 50);

    // The f8 bishop retakes on d6
    expectNothingPruned("4kb2/8/6N1/3pP3/8/8/8/4K3 w - d6 0 1");
}

TEST_CASE("Pinned defenders and x-ray attackers keep winning captures searchable") {
    // The d6 knight is pinned to the king, so Rxe4 wins a pawn
    const char* pinnedDefender = "5k2/2p5/3n4/8/1B2p3/8/8/4R1K1 w - - 0 1";

    // The d1 rook backs up Rxd5, which would lose the rook without it
    const char* xRay = "3rk3/8/8/3p4/8/8/3R4/3R2K1 w - - 0 1";

    for (const char* fen : {pinnedDefender, xRay}) {
        const QuiescenceResult pruned = quiescence(fen, true);

        EXPECT_EQ(quiescence(fen, false).score, pruned.score);
        EXPECT_TRUE(pruned.score > staticEval(fen) + 50);
    }
}

TEST_CASE("Draws and checkmate are scored before captures are pruned") {
    // A threefold repetition is a draw, though the side to move is a queen up
    Board repeated;
    repeated.loadFEN(losingCapture);
    playMoves(repeated, {"e1e2", "e8e7", "e2e1", "e7e8", "e1e2", "e8e7", "e2e1", "e7e8"});
    EXPECT_EQ(0, quiescence(repeated, true, 1).score);

    // So is the fifty-move limit
    Board fiftyMoves;
    fiftyMoves.loadFEN("4k3/8/2p5/3p4/8/8/8/3QK3 w - - 100 80");
    EXPECT_EQ(0, quiescence(fiftyMoves, true, 1).score);

    // Checkmate takes precedence over the fifty-move limit
    Board mated;
    mated.loadFEN("1r4k1/8/8/8/8/8/5PPP/1r4K1 w - - 100 80");
    EXPECT_EQ(-(mateScore - 1), quiescence(mated, true, 1).score);
}

TEST_CASE("Sacrifices are still found by the full search with SEE pruning") {
    struct Sacrifice {
        const char* fen;
        const char* bestMove;
    };

    // Win at Chess 1, 4 and 5: Qg6 and Qxh7+ sacrifice the queen, Qc4+ forces mate
    const Sacrifice sacrifices[] = {
        {"2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1", "g3g6"},
        {queenSacrifice, "h6h7"},
        {"5k2/6pp/p1qN4/1p1p4/3P4/2PKP2Q/PP3r2/3R4 b - - 0 1", "c6c4"},
    };

    for (const Sacrifice& sacrifice : sacrifices) {
        const auto pruned = iterate(sacrifice.fen, 4, true);
        const auto exact = iterate(sacrifice.fen, 4, false);

        EXPECT_EQ(std::size_t{4}, pruned.size());
        EXPECT_EQ(std::size_t{4}, exact.size());

        if (pruned.size() == 4 && exact.size() == 4) {
            EXPECT_EQ(std::string(sacrifice.bestMove), pruned.back().bestMove.toUCI());
            EXPECT_EQ(mateScore - 3, pruned.back().score);
            EXPECT_EQ(exact.back().score, pruned.back().score);
            EXPECT_TRUE(pruned.back().seePrunedCaptures > 0);
            EXPECT_EQ(std::uint64_t{0}, exact.back().seePrunedCaptures);
        }
    }
}

TEST_CASE("Quiescence search with SEE pruning is repeatable and leaves the board unchanged") {
    const char* starts[] = {
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "r1b1k2r/ppppnppp/2n2q2/2b5/3NP3/2P1B3/PP3PPP/RN1QKB1R w KQkq - 0 1",
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
    };

    std::mt19937 random(20261201);
    int boardChanges = 0;
    int mismatches = 0;
    std::uint64_t pruned = 0;

    for (const char* fen : starts) {
        Board board;
        board.loadFEN(fen);

        for (int ply = 0; ply < 30; ++ply) {
            const Board before = board;
            const QuiescenceResult first = quiescence(board, true);
            boardChanges += !sameBoardState(before, board);

            const QuiescenceResult second = quiescence(board, true);
            mismatches += first.score != second.score || first.qNodes != second.qNodes ||
                          first.pruned != second.pruned;
            pruned += first.pruned;

            MoveList moves;
            MoveGenerator::generateLegalMoves(board, moves);

            if (moves.count == 0) {
                break;
            }

            UndoState undo;
            board.makeMove(moves.moves[random() % moves.count], undo);
        }
    }

    EXPECT_EQ(0, boardChanges);
    EXPECT_EQ(0, mismatches);
    EXPECT_TRUE(pruned > 0);
}
