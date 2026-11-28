#include "Evaluation.h"
#include "MoveGenerator.h"
#include "TestUtils.h"
#include <algorithm>
#include <cctype>
#include <random>
#include <string>

namespace {

constexpr int pawn = Evaluation::pieceValues[0];
constexpr int knight = Evaluation::pieceValues[1];
constexpr int bishop = Evaluation::pieceValues[2];
constexpr int rook = Evaluation::pieceValues[3];
constexpr int queen = Evaluation::pieceValues[4];

int staticExchange(const char* fen, const std::string& uci) {
    Board board;
    board.loadFEN(fen);

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    for (int i = 0; i < moves.count; ++i) {
        if (moves.moves[i].toUCI() == uci) {
            return Evaluation::staticExchange(board, moves.moves[i]);
        }
    }

    EXPECT_TRUE(false);
    return 0;
}

int pieceType(const Board& board, int square) {
    const std::string types = "pnbrqk";
    return static_cast<int>(types.find(static_cast<char>(std::tolower(board.getPieceAt(square)))));
}

bool isCapture(const Move& move) {
    return move.type == MoveType::Capture || move.type == MoveType::PromotionCapture;
}

// The exchange on square for the side to move, played out on the board with legal moves: it may
// stop, or capture with its least valuable piece, the lowest square first among equals, promoting
// to a queen
int referenceExchange(Board& board, int square) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    const Move* best = nullptr;

    for (int i = 0; i < moves.count; ++i) {
        const Move& move = moves.moves[i];

        if (move.to != square || !isCapture(move) ||
            (move.promotionPiece != PIECE_COUNT && move.promotionPiece % 6 != 4)) {
            continue;
        }

        if (best == nullptr || pieceType(board, move.from) < pieceType(board, best->from) ||
            (pieceType(board, move.from) == pieceType(board, best->from) &&
             move.from < best->from)) {
            best = &move;
        }
    }

    if (best == nullptr) {
        return 0;
    }

    const int gain = Evaluation::pieceValues[pieceType(board, square)] +
                     (best->promotionPiece != PIECE_COUNT ? queen - pawn : 0);

    const Move move = *best;
    UndoState undo;
    board.makeMove(move, undo);
    const int result = gain - referenceExchange(board, square);
    board.unmakeMove(move, undo);

    return std::max(result, 0);
}

int referenceStaticExchange(Board& board, const Move& move) {
    if (move.type == MoveType::KingCastle || move.type == MoveType::QueenCastle) {
        return 0;
    }

    int gain = 0;

    if (move.type == MoveType::EnPassant) {
        gain = pawn;
    } else if (isCapture(move)) {
        gain = Evaluation::pieceValues[pieceType(board, move.to)];
    }

    if (move.promotionPiece != PIECE_COUNT) {
        gain += Evaluation::pieceValues[move.promotionPiece % 6] - pawn;
    }

    UndoState undo;
    board.makeMove(move, undo);
    const int result = gain - referenceExchange(board, move.to);
    board.unmakeMove(move, undo);

    return result;
}

} // namespace

TEST_CASE("Static exchange evaluation scores winning, equal and losing captures") {
    EXPECT_EQ(knight, staticExchange("4k3/8/8/3n4/4P3/8/8/4K3 w - - 0 1", "e4d5"));
    EXPECT_EQ(knight - pawn, staticExchange("4k3/8/2p5/3n4/4P3/8/8/4K3 w - - 0 1", "e4d5"));
    EXPECT_EQ(0, staticExchange("3r2k1/3r4/8/8/8/8/8/3RK3 w - - 0 1", "d1d7"));
    EXPECT_EQ(pawn - queen, staticExchange("4k3/8/2p5/3p4/8/8/8/3QK3 w - - 0 1", "d1d5"));
}

TEST_CASE("Static exchange evaluation plays out multiple attackers and defenders") {
    EXPECT_EQ(pawn, staticExchange("1k1r4/1pp4p/p7/4p3/8/P5P1/1PP4P/2K1R3 w - - 0 1", "e1e5"));

    // After NxP NxN, White stops: RxN loses the rook to BxR, and QxB the queen to QxQ
    EXPECT_EQ(pawn - knight,
              staticExchange("1k1r3q/1ppn3p/p4b2/4p3/8/P2N2P1/1PP1R1BP/2K1Q3 w - - 0 1", "d3e5"));
}

TEST_CASE("Static exchange evaluation finds attackers behind the capturing pieces") {
    // The rook on d1 recaptures through d2 once the first rook has gone
    EXPECT_EQ(pawn, staticExchange("3rk3/8/8/3p4/8/8/3R4/3RK3 w - - 0 1", "d2d5"));

    // The queen behind the bishop recaptures on the diagonal
    EXPECT_EQ(knight - bishop + pawn,
              staticExchange("4k3/8/5p2/4n3/8/8/1B6/Q3K3 w - - 0 1", "b2e5"));
}

TEST_CASE("Static exchange evaluation respects pins") {
    // The knight on d7 is pinned to its king by the bishop
    EXPECT_EQ(pawn, staticExchange("4k3/3n4/8/1B2p3/8/5N2/8/4K3 w - - 0 1", "f3e5"));
    EXPECT_EQ(pawn - knight, staticExchange("4k3/3n4/8/4p3/1B6/5N2/8/4K3 w - - 0 1", "f3e5"));

    // A pinned piece may still capture along the pin
    EXPECT_EQ(pawn + rook - queen, staticExchange("4k3/4r3/8/4p3/8/8/1Q6/K3R3 w - - 0 1", "b2e5"));

    // The bishop on e4 is pinned until the rook pinning it leaves the e-file to capture
    const char* releasedPin = "4k3/8/8/8/4b3/N6K/8/1n2R3 w - - 0 1";
    EXPECT_EQ(knight, staticExchange(releasedPin, "a3b1"));
    EXPECT_EQ(knight - rook + bishop, staticExchange(releasedPin, "e1b1"));

    // Bxd5 uncovers a check from the rook, so cxd5 is illegal
    EXPECT_EQ(knight, staticExchange("4k3/8/2p5/3n4/4B3/8/8/K3R3 w - - 0 1", "e4d5"));
    EXPECT_EQ(knight - bishop, staticExchange("4k3/8/2p5/3n4/4B3/8/8/K4R2 w - - 0 1", "e4d5"));
}

TEST_CASE("Static exchange evaluation lets kings capture only undefended pieces") {
    EXPECT_EQ(pawn, staticExchange("4k3/8/8/8/8/8/3p4/4K3 w - - 0 1", "e1d2"));
    EXPECT_EQ(pawn - rook, staticExchange("4k3/3p4/8/8/8/8/8/3RK3 w - - 0 1", "d1d7"));
    EXPECT_EQ(pawn, staticExchange("4k3/3p4/8/1B6/8/8/8/3RK3 w - - 0 1", "d1d7"));

    // The second rook defends d7 once the first has captured there
    EXPECT_EQ(pawn, staticExchange("4k3/3p4/8/8/8/8/3R4/3RK3 w - - 0 1", "d2d7"));
}

TEST_CASE("Static exchange evaluation handles en passant") {
    EXPECT_EQ(pawn, staticExchange("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", "e5d6"));
    EXPECT_EQ(0, staticExchange("4k3/2p5/8/3pP3/8/8/8/4K3 w - d6 0 1", "e5d6"));

    // Removing the captured pawn opens the file for the rook on d1
    EXPECT_EQ(pawn, staticExchange("3rk3/8/8/3pP3/8/8/8/3RK3 w - d6 0 1", "e5d6"));
}

TEST_CASE("Static exchange evaluation handles promotions") {
    EXPECT_EQ(queen - pawn, staticExchange("4k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8q"));
    EXPECT_EQ(knight - pawn, staticExchange("4k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8n"));

    // Promoting on a defended square loses the pawn, whatever it becomes
    EXPECT_EQ(-pawn, staticExchange("r3k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8q"));
    EXPECT_EQ(-pawn, staticExchange("r3k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8n"));

    EXPECT_EQ(rook + queen - pawn, staticExchange("r3k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7a8q"));
    EXPECT_EQ(rook - pawn, staticExchange("r3k3/1P6/1n6/8/8/8/8/4K3 w - - 0 1", "b7a8q"));

    // Recapturing on c8 would cost Black the knight to a second promotion
    EXPECT_EQ(rook + queen - pawn, staticExchange("2r4k/nP1P4/8/8/8/8/8/4K3 w - - 0 1", "b7c8q"));
}

TEST_CASE("Static exchange evaluation scores quiet moves and castling") {
    EXPECT_EQ(-knight, staticExchange("4k3/8/3p4/8/8/5N2/8/4K3 w - - 0 1", "f3e5"));
    EXPECT_EQ(0, staticExchange("4k3/8/3p4/8/8/5N2/8/4K3 w - - 0 1", "f3g5"));
    EXPECT_EQ(0, staticExchange("4k3/8/8/8/8/8/8/4K2R w K - 0 1", "e1g1"));
}

TEST_CASE("Static exchange evaluation matches an exchange played out with legal moves") {
    const char* starts[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
        "1k1r3q/1ppn3p/p4b2/4p3/8/P2N2P1/1PP1R1BP/2K1Q3 w - - 0 1",
    };

    std::mt19937 random(2026);
    int compared = 0;
    int mismatches = 0;
    int enPassant = 0;
    int promotionCaptures = 0;

    for (const char* fen : starts) {
        for (int game = 0; game < 12; ++game) {
            Board board;
            board.loadFEN(fen);

            for (int ply = 0; ply < 60; ++ply) {
                MoveList moves;
                MoveGenerator::generateLegalMoves(board, moves);

                if (moves.count == 0) {
                    break;
                }

                for (int i = 0; i < moves.count; ++i) {
                    const Move& move = moves.moves[i];
                    const int expected = referenceStaticExchange(board, move);

                    ++compared;
                    enPassant += move.type == MoveType::EnPassant;
                    promotionCaptures += move.type == MoveType::PromotionCapture;

                    if (Evaluation::staticExchange(board, move) != expected) {
                        ++mismatches;
                    }
                }

                const Move move = moves.moves[random() % moves.count];
                UndoState undo;
                board.makeMove(move, undo);
            }
        }
    }

    EXPECT_EQ(0, mismatches);
    EXPECT_TRUE(compared > 100000);
    EXPECT_TRUE(enPassant > 0);
    EXPECT_TRUE(promotionCaptures > 0);
}
