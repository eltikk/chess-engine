#pragma once

#include "Board.h"
#include "Move.h"

class Evaluation {
public:
    // Material by piece type, from pawn to king. Kings are never captured, so theirs is 0.
    static constexpr int pieceValues[6] = {100, 320, 330, 500, 900, 0};

    static int evaluate(const Board& board);

    // Non-pawn material, from 0 (pawn endgame) to 24 (every piece on the board)
    static int gamePhase(const Board& board);

    // One side's middlegame king safety: 0 when sheltered, negative when weakened or attacked
    static int kingSafety(const Board& board, bool white);

    // Static exchange evaluation: the material the side to move wins with a legal move once both
    // sides have recaptured on its destination for as long as that pays. Each side captures with
    // its least valuable piece, the lowest square first among equals, and may stop at any point.
    // Captures that would leave the king attacked are skipped, so pins, checks and defended
    // squares are respected, and recapturing pawns promote to queens. Threats, checks and mates
    // elsewhere are ignored, and the least valuable piece is not always the best capture: moving
    // it can open a line for the opponent. Castling scores 0.
    static int staticExchange(const Board& board, const Move& move);
};