#include "MoveGenerator.h"
#include "TestUtils.h"

TEST_CASE("Knight attack table handles a corner") {
    EXPECT_EQ(Test::bitboard({"b3", "c2"}),
              MoveGenerator::getKnightAttacks(Test::square("a1")));
}

TEST_CASE("King attack table handles a corner") {
    EXPECT_EQ(Test::bitboard({"a2", "b1", "b2"}),
              MoveGenerator::getKingAttacks(Test::square("a1")));
}

TEST_CASE("White pawn attack table handles file edges") {
    EXPECT_EQ(Test::bitboard({"b3"}),
              MoveGenerator::getPawnAttacks(Test::square("a2"), true));
    EXPECT_EQ(Test::bitboard({"g3"}),
              MoveGenerator::getPawnAttacks(Test::square("h2"), true));
}

TEST_CASE("Bishop move generation respects blockers") {
    Board board;

    board.loadFEN("4k3/8/1p3p2/8/3B4/2P5/8/4K3 w - - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateBishopMoves(board, moves);

    EXPECT_EQ(7, moves.count);
}

TEST_CASE("Rook move generation respects blockers") {
    Board board;
    board.loadFEN("4k3/8/3p4/8/3R1p2/8/3P4/4K3 w - - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateRookMoves(board, moves);

    EXPECT_EQ(8, moves.count);
}

TEST_CASE("Queen move generation respects blockers") {
    Board board;
    board.loadFEN("4k3/8/3p1p2/8/3Q4/2P5/3P4/4K3 w - - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateQueenMoves(board, moves);

    EXPECT_TRUE(moves.count > 0);
}

TEST_CASE("White pawn attacks square") {
    Board board;
    board.loadFEN("8/7k/8/8/8/2P5/8/7K w - - 0 1"); // white pawn c3

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true) // d4
    );
}

TEST_CASE("Knight attacks square") {
    Board board;
    board.loadFEN("8/7k/8/5N2/8/8/8/7K w - - 0 1"); // knight f5

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("Bishop attacks square") {
    Board board;
    board.loadFEN("8/7k/8/8/8/8/1B6/7K w - - 0 1"); // bishop b2

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("Rook attacks square") {
    Board board;
    board.loadFEN("3R4/7k/8/8/8/8/8/7K w - - 0 1"); // rook d8

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("Queen attacks square") {
    Board board;
    board.loadFEN("8/7k/8/8/Q7/8/8/7K w - - 0 1"); // queen a4

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("King attacks square") {
    Board board;
    board.loadFEN("8/7k/8/8/8/2K5/8/8 w - - 0 1"); // king c3

    EXPECT_TRUE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("Square is not attacked") {
    Board board;
    board.loadFEN("8/7k/8/8/8/8/8/7K w - - 0 1");

    EXPECT_FALSE(
        MoveGenerator::isSquareAttacked(board, 27, true)
    );
}

TEST_CASE("White king is in check") {
    Board board;
    board.loadFEN("4r2k/8/8/8/8/8/8/4K3 w - - 0 1");

    EXPECT_TRUE(
        MoveGenerator::isKingInCheck(board, true)
    );
}

TEST_CASE("White king is not in check") {
    Board board;
    board.loadFEN("7k/8/8/8/8/8/8/4K3 w - - 0 1");

    EXPECT_FALSE(
        MoveGenerator::isKingInCheck(board, true)
    );
}

TEST_CASE("White kingside castling is generated when legal") {
    Board board;
    board.loadFEN("4k3/8/8/8/8/8/8/4K2R w K - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateCastlingMoves(board, moves);

    EXPECT_EQ(1, moves.count);

    EXPECT_EQ(4, moves.moves[0].from); // e1
    EXPECT_EQ(6, moves.moves[0].to);   // g1
    EXPECT_EQ(MoveType::KingCastle, moves.moves[0].type);
}

TEST_CASE("White kingside castling is blocked by attacked transit square") {
    Board board;
    board.loadFEN("4kr2/8/8/8/8/8/8/4K2R w K - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateCastlingMoves(board, moves);

    EXPECT_EQ(0, moves.count);
}

TEST_CASE("Starting position has 20 pseudo-legal moves") {
    Board board;
    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generatePseudoLegalMoves(board, moves);

    EXPECT_EQ(20, moves.count);
}


TEST_CASE("Pinned knight has no legal moves") {
    Board board;
    board.loadFEN("4r2k/8/8/8/8/8/4N3/4K3 w - - 0 1"); // knight e2 pinned by rook e8

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateLegalMoves(board, moves);

    EXPECT_EQ(4, moves.count); // Kd1, Kd2, Kf1, Kf2

    for (int i = 0; i < moves.count; i++) {
        EXPECT_FALSE(moves.moves[i].from == Test::square("e2"));
    }
}

TEST_CASE("King in check only has evasions") {
    Board board;
    board.loadFEN("4r2k/8/8/8/8/8/R7/4K3 w - - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateLegalMoves(board, moves);

    EXPECT_EQ(5, moves.count); // Kd1, Kd2, Kf1, Kf2, Re2

    for (int i = 0; i < moves.count; i++) {
        EXPECT_FALSE(moves.moves[i].to == Test::square("e2") &&
                     moves.moves[i].from == Test::square("e1"));
    }
}

TEST_CASE("En passant exposing the king is illegal") {
    Board board;
    board.loadFEN("8/8/8/K2pP2r/8/8/8/7k w - d6 0 1");

    MoveList pseudoMoves;
    MoveList legalMoves;

    MoveGenerator::init();
    MoveGenerator::generatePseudoLegalMoves(board, pseudoMoves);
    MoveGenerator::generateLegalMoves(board, legalMoves);

    bool pseudoHasEnPassant = false;
    for (int i = 0; i < pseudoMoves.count; i++) {
        if (pseudoMoves.moves[i].type == MoveType::EnPassant) {
            pseudoHasEnPassant = true;
        }
    }

    bool legalHasEnPassant = false;
    for (int i = 0; i < legalMoves.count; i++) {
        if (legalMoves.moves[i].type == MoveType::EnPassant) {
            legalHasEnPassant = true;
        }
    }

    EXPECT_TRUE(pseudoHasEnPassant);
    EXPECT_FALSE(legalHasEnPassant);
}

TEST_CASE("Starting position has 20 legal moves") {
    Board board;
    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateLegalMoves(board, moves);

    EXPECT_EQ(20, moves.count);
}

TEST_CASE("Kiwipete has 48 legal moves including both castles") {
    Board board;
    board.loadFEN("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1");

    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateLegalMoves(board, moves);

    EXPECT_EQ(48, moves.count);

    bool hasKingCastle = false;
    bool hasQueenCastle = false;
    for (int i = 0; i < moves.count; i++) {
        if (moves.moves[i].type == MoveType::KingCastle) {
            hasKingCastle = true;
        }
        if (moves.moves[i].type == MoveType::QueenCastle) {
            hasQueenCastle = true;
        }
    }

    EXPECT_TRUE(hasKingCastle);
    EXPECT_TRUE(hasQueenCastle);
}

TEST_CASE("Legal move generation leaves the board unchanged") {
    Board board;
    board.loadFEN("r3k2r/8/8/3pP3/8/8/8/R3K2R w KQkq d6 5 10");

    Board original = board;
    MoveList moves;

    MoveGenerator::init();
    MoveGenerator::generateLegalMoves(board, moves);

    for (int p = 0; p < PIECE_COUNT; p++) {
        Piece piece = static_cast<Piece>(p);

        EXPECT_EQ(original.getPieceBitboard(piece), board.getPieceBitboard(piece));
    }

    EXPECT_EQ(original.getOccupied(), board.getOccupied());
    EXPECT_EQ(original.isWhiteToMove(), board.isWhiteToMove());
    EXPECT_EQ(original.getCastlingRights(), board.getCastlingRights());
    EXPECT_EQ(original.getEnPassantSquare(), board.getEnPassantSquare());
    EXPECT_EQ(original.getHalfmoveClock(), board.getHalfmoveClock());
    EXPECT_EQ(original.getFullmoveCounter(), board.getFullmoveCounter());
}

namespace {

// Compares hasLegalMove with the generator at every position up to depth plies away
void checkHasLegalMove(Board& board, int depth, int& positions, int& withoutMoves, int& wrong) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    const std::uint64_t hash = board.getHash();

    ++positions;
    withoutMoves += moves.count == 0;
    wrong += MoveGenerator::hasLegalMove(board) != (moves.count > 0) || board.getHash() != hash;

    for (int i = 0; depth > 0 && i < moves.count; ++i) {
        UndoState undo;
        board.makeMove(moves.moves[i], undo);
        checkHasLegalMove(board, depth - 1, positions, withoutMoves, wrong);
        board.unmakeMove(moves.moves[i], undo);
    }
}

} // namespace

TEST_CASE("hasLegalMove agrees with the legal move generator") {
    MoveGenerator::init();

    // The last four reach many checkmates and stalemates
    const char* positions[] = {
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "7k/8/5K2/8/8/8/8/1Q4R1 w - - 0 1",
        "7k/7b/p3pK2/p3p3/p3p3/p3p3/P3P3/7R w - - 0 1",
        "4R1bk/p7/p3p3/p3p1K1/P3p3/4P3/8/8 w - - 0 1",
        "5bnr/4p1pq/4Qpkr/7p/7P/4P3/PPPP1PP1/RNB1KBNR b KQ - 2 10",
    };

    int visited = 0;
    int withoutMoves = 0;
    int wrong = 0;

    for (const char* fen : positions) {
        Board board;
        board.loadFEN(fen);
        checkHasLegalMove(board, 3, visited, withoutMoves, wrong);
    }

    EXPECT_TRUE(visited > 100000);
    EXPECT_TRUE(withoutMoves > 50);
    EXPECT_EQ(0, wrong);
}

TEST_CASE("hasLegalMove finds a single legal move") {
    struct Position {
        const char* fen;
        int moves;
    };

    const Position positions[] = {
        // Black can only capture en passant, or is stalemated without it
        {"k7/2Q5/8/8/2Pp4/3P4/8/4K3 b - c3 0 1", 1},
        {"k7/2Q5/8/8/2Pp4/3P4/8/4K3 b - - 0 1", 0},
        // Only the knight can move
        {"k7/2Q5/8/8/8/8/2P5/n3K3 b - - 0 1", 2},
        // The bishop is pinned, and the pawns are blocked
        {"7k/5K1b/p3p3/p3p3/p3p3/p3p3/P3P3/7R b - - 0 1", 0},
    };

    MoveGenerator::init();

    for (const Position& position : positions) {
        Board board;
        board.loadFEN(position.fen);
        MoveList moves;
        MoveGenerator::generateLegalMoves(board, moves);
        EXPECT_EQ(position.moves, moves.count);
        EXPECT_EQ(position.moves > 0, MoveGenerator::hasLegalMove(board));
    }
}
