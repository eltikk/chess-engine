#include "Evaluation.h"
#include "MoveGenerator.h"
#include "Search.h"
#include "TestUtils.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int infinity = 1000000;
constexpr int mateScore = 100000;

const char* startPosition = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Bxa6 and gxh3 win material and dxe6 is an even trade. Nxg6, Nxd7 and Nxf7 give up the knight
// for a pawn (-220), Qxh3 the queen for a bishop and a pawn (-300) and Qxf6 the queen for a
// knight (-580).
const char* kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

// bxa8 promotes with a capture, while b8 promotes onto a square the a8 rook covers, which loses
// the pawn. Rxa8, Bxd5 and Bxf5 win material.
const char* promotions = "r3k3/1P6/8/3p1p2/2N1B3/8/5PPP/R3K2R w KQq - 0 1";

// Nothing covers e8, so every promotion wins material, and Bxc4 wins a knight
const char* safePromotions = "6k1/4P3/8/8/2n5/1B6/8/4K3 w - - 0 1";

// cxd5 and Nxd5 both win the queen, and Nxh5 wins the exchange (+180) as the queen retakes
const char* queenAndRook = "6k1/8/8/3q3r/2P2N2/8/8/6K1 w - - 0 1";

// exd6 en passant wins a pawn
const char* enPassant = "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1";

// The f8 bishop covers d6, so exd6 en passant is an even trade, and Nxf8 wins a bishop for a
// knight (+10). Ne7 drops the knight to the king or bishop.
const char* defendedEnPassant = "4kb2/8/6N1/3pP3/8/8/8/4K3 w - d6 0 1";

// Exchanges that lose at most this much, the difference between a bishop and a knight, are ordered
// as near-equal exchanges
constexpr int minorPieceDifference = Evaluation::pieceValues[2] - Evaluation::pieceValues[1];

// Bxf6 gives up the bishop for the pinned knight (-10). Nxe5 (-220) and Bxa6 and Bxf7+ (-230 each)
// lose material.
const char* pinnedKnights =
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10";

bool isQuiet(const Move& move) {
    return move.type == MoveType::Quiet || move.type == MoveType::DoublePawnPush ||
           move.type == MoveType::KingCastle || move.type == MoveType::QueenCastle;
}

bool sameMove(const Move& a, const Move& b) {
    return a.from == b.from && a.to == b.to && a.promotionPiece == b.promotionPiece &&
           a.type == b.type;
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

std::vector<std::string> orderedMoves(Board& board, const Move& ttMove = Move{},
                                      const Search::MoveOrdering* ordering = nullptr, int ply = 0) {
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves, ttMove, ordering, ply);

    std::vector<std::string> result;

    for (int i = 0; i < moves.count; ++i) {
        result.push_back(moves.moves[i].toUCI());
    }

    return result;
}

std::vector<std::string> orderedMoves(const char* fen, const Move& ttMove = Move{},
                                      const Search::MoveOrdering* ordering = nullptr) {
    Board board;
    board.loadFEN(fen);
    return orderedMoves(board, ttMove, ordering);
}

int indexOf(const std::vector<std::string>& moves, const std::string& uci) {
    const auto found = std::find(moves.begin(), moves.end(), uci);
    EXPECT_TRUE(found != moves.end());
    return static_cast<int>(found - moves.begin());
}

std::vector<std::string> quietMoves(const char* fen) {
    Board board;
    board.loadFEN(fen);

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    std::vector<std::string> result;

    for (int i = 0; i < moves.count; ++i) {
        if (isQuiet(moves.moves[i])) {
            result.push_back(moves.moves[i].toUCI());
        }
    }

    return result;
}

// Index of the first and one past the last quiet move
struct QuietRange {
    int first;
    int last;
};

QuietRange quietRange(const char* fen, const std::vector<std::string>& ordered) {
    const std::vector<std::string> quiets = quietMoves(fen);
    QuietRange range{static_cast<int>(ordered.size()), 0};

    for (const std::string& quiet : quiets) {
        const int index = indexOf(ordered, quiet);
        range.first = std::min(range.first, index);
        range.last = std::max(range.last, index + 1);
    }

    // The quiet moves are contiguous
    EXPECT_EQ(static_cast<int>(quiets.size()), range.last - range.first);
    return range;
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

int value(char piece) {
    const std::string types = "pnbrqk";
    const auto type = types.find(static_cast<char>(std::tolower(piece)));
    return type < 5 ? Evaluation::pieceValues[type] : 0;
}

// The MVV-LVA order of captures and promotions as a pair compared lexicographically: promotion
// captures, then promotions, then captures, and within each the most valuable victim and
// promotion, then the least valuable attacker
std::pair<int, int> tacticalKey(const Board& board, const Move& move) {
    const int promotion =
        move.promotionPiece != PIECE_COUNT ? Evaluation::pieceValues[move.promotionPiece % 6] : 0;

    switch (move.type) {
    case MoveType::PromotionCapture:
        return {2, value(board.getPieceAt(move.to)) * 10 + promotion};
    case MoveType::Promotion:
        return {1, promotion};
    case MoveType::EnPassant:
        return {0, value('p') * 10 - value('p')};
    default:
        return {0, value(board.getPieceAt(move.to)) * 10 - value(board.getPieceAt(move.from))};
    }
}

// Checks a full ordering against the specification in Search::orderMoves, from first principles:
// the table move; captures and promotions with an exchange of 0 or more, or that only give up a
// bishop for a knight, by MVV-LVA; killers; other quiet moves by history; captures and promotions
// that lose more material by their exchange. Moves of equal score keep their order in legal, the
// input. Returns the number of violations.
int orderingViolations(Board& board, const MoveList& ordered, const Move& ttMove,
                       const Search::MoveOrdering* ordering, int ply) {
    MoveList legal;
    MoveGenerator::generateLegalMoves(board, legal);

    int violations = 0;

    // A permutation of the legal moves
    if (ordered.count != legal.count) {
        return 1;
    }

    for (int i = 0; i < legal.count; ++i) {
        int found = 0;

        for (int j = 0; j < ordered.count; ++j) {
            found += sameMove(legal.moves[i], ordered.moves[j]);
        }

        violations += found != 1;
    }

    int start = 0;

    if (ordered.count > 0 && sameMove(ordered.moves[0], ttMove)) {
        start = 1;
    } else {
        for (int i = 0; i < legal.count; ++i) {
            violations += sameMove(legal.moves[i], ttMove);
        }
    }

    // Killers that are quiet moves of this position, other than the table move
    std::vector<Move> killers;

    if (ordering != nullptr) {
        for (const Move& killer : ordering->killers[ply]) {
            for (int i = 0; i < legal.count; ++i) {
                const Move& move = legal.moves[i];

                const bool listed = std::any_of(killers.begin(), killers.end(),
                                                [&](const Move& k) { return sameMove(k, move); });

                if (isQuiet(move) && move.from == killer.from && move.to == killer.to &&
                    move.promotionPiece == killer.promotionPiece && !sameMove(move, ttMove) &&
                    !listed) {
                    killers.push_back(move);
                }
            }
        }
    }

    enum Band { Good, Quiet, Losing };

    int previousBand = Good;
    std::pair<int, int> previousKey{3, 0};
    int previousExchange = 0;
    int previousHistory = Search::MoveOrdering::maxHistory;
    int previousIndex = -1;

    auto inputIndex = [&](const Move& move) {
        for (int i = 0; i < legal.count; ++i) {
            if (sameMove(legal.moves[i], move)) {
                return i;
            }
        }

        return -1;
    };
    std::size_t quietIndex = 0;

    for (int i = start; i < ordered.count; ++i) {
        const Move& move = ordered.moves[i];
        const int exchange = isQuiet(move) ? 0 : Evaluation::staticExchange(board, move);
        const int band = isQuiet(move) ? Quiet : exchange >= -minorPieceDifference ? Good : Losing;

        if (band < previousBand) {
            ++violations;
        }

        if (band != previousBand) {
            previousKey = {3, 0};
            previousExchange = 0;
            previousHistory = Search::MoveOrdering::maxHistory;
            previousIndex = -1;
        }

        previousBand = band;

        if (band == Good) {
            const std::pair<int, int> key = tacticalKey(board, move);
            violations +=
                key > previousKey || (key == previousKey && inputIndex(move) < previousIndex);
            previousKey = key;
        } else if (band == Losing) {
            violations += exchange > previousExchange ||
                          (exchange == previousExchange && inputIndex(move) < previousIndex);
            previousExchange = exchange;
        } else if (quietIndex < killers.size()) {
            violations += !sameMove(move, killers[quietIndex]);
            ++quietIndex;
        } else {
            const int history = ordering != nullptr
                                    ? ordering->history[board.isWhiteToMove()][move.from][move.to]
                                    : 0;
            violations += history > previousHistory ||
                          (history == previousHistory && inputIndex(move) < previousIndex);
            previousHistory = history;

            for (const Move& killer : killers) {
                violations += sameMove(move, killer);
            }
        }

        previousIndex = inputIndex(move);
    }

    return violations;
}

// Quiescence search as Search::negamax runs it at depth 0, with the captures and promotions in
// MVV-LVA order whatever their exchange: the same tree, so the same score with a full window, if
// the engine searches every move whatever its order
int referenceQuiescence(Board& board, int alpha, int beta, int ply) {
    if (ply > 0 && (board.repetitionDistance(ply) != 0 || board.isInsufficientMaterial())) {
        return 0;
    }

    const bool inCheck = MoveGenerator::isKingInCheck(board, board.isWhiteToMove());

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    if (moves.count == 0) {
        return inCheck ? -mateScore + ply : 0;
    }

    if (ply > 0 && board.isFiftyMoveRule()) {
        return 0;
    }

    if (!inCheck) {
        const int eval = Evaluation::evaluate(board);
        const int standPat = board.isWhiteToMove() ? eval : -eval;

        if (standPat >= beta) {
            return standPat;
        }

        alpha = std::max(alpha, standPat);
    }

    // The engine's quiescence depth limit is never reached from these positions
    if (ply >= 64) {
        EXPECT_TRUE(false);
        return alpha;
    }

    std::vector<Move> searched;

    for (int i = 0; i < moves.count; ++i) {
        if (inCheck || !isQuiet(moves.moves[i])) {
            searched.push_back(moves.moves[i]);
        }
    }

    // Quiet evasions last
    std::stable_sort(searched.begin(), searched.end(), [&](const Move& a, const Move& b) {
        const std::pair<int, int> none{-1, 0};
        return (isQuiet(a) ? none : tacticalKey(board, a)) >
               (isQuiet(b) ? none : tacticalKey(board, b));
    });

    for (const Move& move : searched) {
        UndoState undo;
        board.makeMove(move, undo);
        const int score = -referenceQuiescence(board, -beta, -alpha, ply + 1);
        board.unmakeMove(move, undo);

        if (score >= beta) {
            return score;
        }

        alpha = std::max(alpha, score);
    }

    return alpha;
}

const char* walkStarts[] = {
    startPosition,
    kiwipete,
    promotions,
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
    "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
    "r1b1k2r/ppppnppp/2n2q2/2b5/3NP3/2P1B3/PP3PPP/RN1QKB1R w KQkq - 0 1",
};

// Calls visit on every position of deterministic random games from walkStarts
template <typename Visit> void forEachWalkPosition(int games, int plies, Visit visit) {
    std::mt19937 random(20261129);

    for (const char* fen : walkStarts) {
        for (int game = 0; game < games; ++game) {
            Board board;
            board.loadFEN(fen);

            for (int ply = 0; ply < plies; ++ply) {
                MoveList moves;
                MoveGenerator::generateLegalMoves(board, moves);

                if (moves.count == 0) {
                    break;
                }

                visit(board, random);

                const Move move = moves.moves[random() % moves.count];
                UndoState undo;
                board.makeMove(move, undo);
            }
        }
    }
}

} // namespace

TEST_CASE("Winning and equal captures are ordered before quiet moves") {
    const std::vector<std::string> ordered = orderedMoves(kiwipete);
    const QuietRange quiets = quietRange(kiwipete, ordered);

    // Bxa6 and gxh3 win material and dxe6 trades evenly; nothing else does
    EXPECT_EQ(3, quiets.first);
    EXPECT_EQ(0, indexOf(ordered, "e2a6"));
    EXPECT_EQ(1, indexOf(ordered, "g2h3"));
    EXPECT_EQ(2, indexOf(ordered, "d5e6"));
}

TEST_CASE("Losing captures are ordered after quiet moves, the smallest loss first") {
    const std::vector<std::string> ordered = orderedMoves(kiwipete);
    const QuietRange quiets = quietRange(kiwipete, ordered);
    const int size = static_cast<int>(ordered.size());

    EXPECT_EQ(size - 5, quiets.last);

    // The three knight captures lose 220 each, so they keep their generated order
    for (const char* knightCapture : {"e5g6", "e5d7", "e5f7"}) {
        const int index = indexOf(ordered, knightCapture);
        EXPECT_TRUE(index >= quiets.last && index < size - 2);
    }

    EXPECT_TRUE(indexOf(ordered, "e5g6") < indexOf(ordered, "e5d7"));
    EXPECT_TRUE(indexOf(ordered, "e5d7") < indexOf(ordered, "e5f7"));

    EXPECT_EQ(size - 2, indexOf(ordered, "f3h3"));
    EXPECT_EQ(size - 1, indexOf(ordered, "f3f6"));
}

TEST_CASE("Giving up a bishop for a knight is ordered as an equal exchange") {
    Board board;
    board.loadFEN(pinnedKnights);
    EXPECT_EQ(-minorPieceDifference, Evaluation::staticExchange(board, findMove(board, "g5f6")));

    const std::vector<std::string> ordered = orderedMoves(board);
    const QuietRange quiets = quietRange(pinnedKnights, ordered);

    EXPECT_EQ(std::string("g5f6"), ordered[0]);
    EXPECT_EQ(1, quiets.first);

    // The captures that lose material end the list, the smallest loss first
    const int size = static_cast<int>(ordered.size());
    EXPECT_EQ(size - 3, quiets.last);
    EXPECT_EQ(std::string("f3e5"), ordered[size - 3]);

    for (const char* uci : {"c4a6", "c4f7"}) {
        EXPECT_TRUE(indexOf(ordered, uci) >= size - 2);
    }
}

TEST_CASE("Captures that win material are ordered by MVV-LVA") {
    // Both queen captures first, the pawn before the knight, then the rook capture
    const std::vector<std::string> ordered = orderedMoves(queenAndRook);
    EXPECT_EQ(0, indexOf(ordered, "c4d5"));
    EXPECT_EQ(1, indexOf(ordered, "f4d5"));
    EXPECT_EQ(2, indexOf(ordered, "f4h5"));
    EXPECT_EQ(3, quietRange(queenAndRook, ordered).first);
}

TEST_CASE("Promotion captures come first and safe promotions before captures") {
    const std::vector<std::string> capturing = orderedMoves(promotions);
    const std::vector<std::string> expectedFirst = {"b7a8q", "b7a8r", "b7a8b", "b7a8n", "a1a8"};

    for (std::size_t i = 0; i < expectedFirst.size(); ++i) {
        EXPECT_EQ(expectedFirst[i], capturing[i]);
    }

    // Bxd5 and Bxf5 tie
    EXPECT_TRUE(indexOf(capturing, "e4d5") < 7 && indexOf(capturing, "e4f5") < 7);
    EXPECT_EQ(7, quietRange(promotions, capturing).first);

    const std::vector<std::string> safe = orderedMoves(safePromotions);
    const std::vector<std::string> expectedSafe = {"e7e8q", "e7e8r", "e7e8b", "e7e8n", "b3c4"};

    for (std::size_t i = 0; i < expectedSafe.size(); ++i) {
        EXPECT_EQ(expectedSafe[i], safe[i]);
    }

    EXPECT_EQ(5, quietRange(safePromotions, safe).first);
}

TEST_CASE("Promotions onto a covered square are ordered after quiet moves") {
    Board board;
    board.loadFEN(promotions);

    const std::vector<std::string> ordered = orderedMoves(board);
    const QuietRange quiets = quietRange(promotions, ordered);

    // Each promotion loses the pawn to Rxb8, so they lose 100 each and end the list
    EXPECT_EQ(static_cast<int>(ordered.size()) - 4, quiets.last);

    for (const char* promotion : {"b7b8q", "b7b8r", "b7b8b", "b7b8n"}) {
        EXPECT_EQ(-100, Evaluation::staticExchange(board, findMove(board, promotion)));
        EXPECT_TRUE(indexOf(ordered, promotion) >= quiets.last);
    }
}

TEST_CASE("En passant is ordered as a pawn taking a pawn") {
    const std::vector<std::string> winning = orderedMoves(enPassant);
    EXPECT_EQ(std::string("e5d6"), winning[0]);
    EXPECT_EQ(1, quietRange(enPassant, winning).first);

    // An even trade still precedes the quiet moves, after a capture of a more valuable piece
    const std::vector<std::string> equal = orderedMoves(defendedEnPassant);
    EXPECT_EQ(std::string("g6f8"), equal[0]);
    EXPECT_EQ(std::string("e5d6"), equal[1]);
    EXPECT_EQ(2, quietRange(defendedEnPassant, equal).first);

    Board board;
    board.loadFEN(defendedEnPassant);
    EXPECT_EQ(0, Evaluation::staticExchange(board, findMove(board, "e5d6")));
}

TEST_CASE("The table move is ordered first whatever its exchange") {
    Board board;
    board.loadFEN(kiwipete);
    const std::vector<std::string> plain = orderedMoves(board);

    // A quiet move and a winning capture sort to the same score with or without the table, so
    // the other moves keep their order
    for (const char* uci : {"a2a3", "g2h3"}) {
        const std::vector<std::string> ordered = orderedMoves(board, findMove(board, uci));
        EXPECT_EQ(std::string(uci), ordered[0]);

        std::vector<std::string> rest = plain;
        rest.erase(std::find(rest.begin(), rest.end(), uci));
        EXPECT_TRUE(std::equal(rest.begin(), rest.end(), ordered.begin() + 1));
    }

    // The worst losing capture still comes first, and the other moves keep their bands
    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    const Move worst = findMove(board, "f3f6");
    Search::orderMoves(board, moves, worst);
    EXPECT_EQ(std::string("f3f6"), moves.moves[0].toUCI());
    EXPECT_EQ(0, orderingViolations(board, moves, worst, nullptr, 0));

    // A table move that is not legal here changes nothing
    Move stale = findMove(board, "a2a3");
    stale.to = stale.from;
    EXPECT_TRUE(orderedMoves(board, stale) == plain);
}

TEST_CASE("Positions without captures order quiet moves by killers and history") {
    Board board;
    board.loadFEN(startPosition);

    MoveList generated;
    MoveGenerator::generateLegalMoves(board, generated);

    // Without history every move scores the same, so the generated order is kept
    const std::vector<std::string> plain = orderedMoves(board);
    EXPECT_EQ(std::size_t{20}, plain.size());

    for (int i = 0; i < generated.count; ++i) {
        EXPECT_EQ(generated.moves[i].toUCI(), plain[i]);
    }

    Search::MoveOrdering ordering;
    ordering.killers[3] = {findMove(board, "g1f3"), findMove(board, "b1c3")};
    ordering.history[1][Test::square("e2")][Test::square("e4")] = 500;
    ordering.history[1][Test::square("c2")][Test::square("c4")] = 100;
    ordering.history[0][Test::square("d2")][Test::square("d4")] = 900;

    const std::vector<std::string> ordered = orderedMoves(board, Move{}, &ordering, 3);
    const std::vector<std::string> expected = {"g1f3", "b1c3", "e2e4", "c2c4"};

    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(expected[i], ordered[i]);
    }

    // Killers of another ply do not count, and Black's history does not order White's moves
    const std::vector<std::string> otherPly = orderedMoves(board, Move{}, &ordering, 4);
    EXPECT_EQ(std::string("e2e4"), otherPly[0]);
    EXPECT_EQ(std::string("c2c4"), otherPly[1]);

    // The table move goes before the killers, and a killer that is the table move is not
    // repeated
    const std::vector<std::string> withTable =
        orderedMoves(board, findMove(board, "b1c3"), &ordering, 3);
    EXPECT_EQ(std::string("b1c3"), withTable[0]);
    EXPECT_EQ(std::string("g1f3"), withTable[1]);
    EXPECT_EQ(std::string("e2e4"), withTable[2]);
}

TEST_CASE("Killers stay with the quiet moves when a losing capture shares their squares") {
    // A quiet Ne5-f7 that caused a cutoff elsewhere is now Nxf7, a losing capture
    Board board;
    board.loadFEN(kiwipete);

    Move quietNf7 = findMove(board, "e5f7");
    quietNf7.type = MoveType::Quiet;

    Search::MoveOrdering ordering;
    ordering.killers[0] = {quietNf7, findMove(board, "a2a3")};

    const std::vector<std::string> ordered = orderedMoves(board, Move{}, &ordering);
    const QuietRange quiets = quietRange(kiwipete, ordered);

    EXPECT_EQ(std::string("a2a3"), ordered[quiets.first]);
    EXPECT_TRUE(indexOf(ordered, "e5f7") >= quiets.last);

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);
    Search::orderMoves(board, moves, Move{}, &ordering, 0);
    EXPECT_EQ(0, orderingViolations(board, moves, Move{}, &ordering, 0));
}

TEST_CASE("Ordering keeps every legal move, follows its bands and leaves the board unchanged") {
    int positions = 0;
    int violations = 0;
    int boardChanges = 0;
    int nondeterministic = 0;
    int losing = 0;
    int enPassantMoves = 0;
    int promotionCaptures = 0;

    forEachWalkPosition(6, 60, [&](Board& board, std::mt19937& random) {
        const Board before = board;

        MoveList legal;
        MoveGenerator::generateLegalMoves(board, legal);

        // Random history, killers drawn from the position's moves and a random table move, or
        // none
        Search::MoveOrdering ordering;

        for (auto& side : ordering.history) {
            for (auto& from : side) {
                for (int& score : from) {
                    score = static_cast<int>(random() % Search::MoveOrdering::maxHistory);
                }
            }
        }

        const int ply = static_cast<int>(random() % 4);
        ordering.killers[ply] = {legal.moves[random() % legal.count],
                                 legal.moves[random() % legal.count]};
        const Move ttMove = random() % 4 == 0 ? Move{} : legal.moves[random() % legal.count];

        const Search::MoveOrdering* orderings[] = {&ordering, nullptr};

        for (const Search::MoveOrdering* used : orderings) {
            MoveList ordered = legal;
            Search::orderMoves(board, ordered, ttMove, used, ply);

            MoveList again = legal;
            Search::orderMoves(board, again, ttMove, used, ply);

            violations += orderingViolations(board, ordered, ttMove, used, ply);
            boardChanges += !sameBoardState(before, board);

            for (int i = 0; i < ordered.count; ++i) {
                nondeterministic += !sameMove(ordered.moves[i], again.moves[i]);
            }
        }

        for (int i = 0; i < legal.count; ++i) {
            const Move& move = legal.moves[i];
            losing +=
                !isQuiet(move) && Evaluation::staticExchange(board, move) < -minorPieceDifference;
            enPassantMoves += move.type == MoveType::EnPassant;
            promotionCaptures += move.type == MoveType::PromotionCapture;
        }

        ++positions;
    });

    EXPECT_EQ(0, violations);
    EXPECT_EQ(0, boardChanges);
    EXPECT_EQ(0, nondeterministic);
    EXPECT_TRUE(positions > 2000);
    EXPECT_TRUE(losing > 1000);
    EXPECT_TRUE(enPassantMoves > 0);
    EXPECT_TRUE(promotionCaptures > 0);
}

TEST_CASE("Quiescence search keeps its score with losing captures ordered last") {
    int mismatches = 0;
    int boardChanges = 0;
    int positions = 0;

    auto compare = [&](Board& board) {
        const Board before = board;
        const int score = Search::negamax(board, 0, 0, -infinity, infinity);

        mismatches += score != referenceQuiescence(board, -infinity, infinity, 0);
        boardChanges += !sameBoardState(before, board);
        ++positions;
    };

    for (const char* fen : walkStarts) {
        Board board;
        board.loadFEN(fen);
        compare(board);
    }

    forEachWalkPosition(3, 40, [&](Board& board, std::mt19937&) { compare(board); });

    EXPECT_EQ(0, mismatches);
    EXPECT_EQ(0, boardChanges);
    EXPECT_TRUE(positions > 500);
}

TEST_CASE("Losing captures ordered after the quiet moves are not reduced") {
    // Kiwipete orders three captures first, so every quiet move is late enough to reduce, and
    // five losing captures after them. A null window that every move fails low against searches
    // them all, and only this node is deep enough to reduce.
    Board board;
    board.loadFEN(kiwipete);

    MoveList moves;
    MoveGenerator::generateLegalMoves(board, moves);

    int quietNonChecks = 0;
    int losing = 0;

    for (int i = 0; i < moves.count; ++i) {
        const Move& move = moves.moves[i];

        if (!isQuiet(move)) {
            losing += Evaluation::staticExchange(board, move) < 0;
            continue;
        }

        UndoState undo;
        board.makeMove(move, undo);
        quietNonChecks += !MoveGenerator::isKingInCheck(board, board.isWhiteToMove());
        board.unmakeMove(move, undo);
    }

    EXPECT_EQ(5, losing);

    Search::Control control;
    control.lateMoveReductions = true;
    constexpr int unreachable = 5000;
    Search::negamax(board, Search::lateMoveReductionMinDepth, 0, unreachable - 1, unreachable,
                    nullptr, nullptr, nullptr, nullptr, &control);

    EXPECT_EQ(static_cast<std::uint64_t>(quietNonChecks), control.reducedSearches);
}
