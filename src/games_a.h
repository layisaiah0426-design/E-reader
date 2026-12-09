#pragma once
//
// games_a.h — Games A: Chess (vs device), Sudoku, Solitaire, Minesweeper.
//
// Turn-based, tap-only, e-ink friendly (black/white/grey, letters not
// bitmaps). Every game saves progress on exit via Store::saveGame and
// restores it via Store::loadGame, so a game in progress stays put
// when you leave and come back. Full refresh every 4th move
// (FULL_REFRESH_EVERY_N_TURNS in config.h); partial refresh otherwise.
//
// Chess: 8x8, tap a piece then tap a destination. Full legal-move
// checking for all pieces, INCLUDING castling and en passant (both
// implemented), pawn promotion to queen (automatic). Device opponent:
// capture the most valuable piece available, else a random legal
// move, with a 1-ply check-avoidance preference (it never moves into
// check — all its moves are legal — and it prefers moves whose
// destination is not attacked by White and moves that give check).
// Shows "Check!" / "Checkmate" / "Stalemate" / whose turn.
// Board + turn + castling rights + en-passant square are saved as a
// FEN-ish string inside the JSON blob.
//
// Sudoku: 9x9, 3 easy puzzles (one classic puzzle plus two deterministic
// transforms of it — digit permutation + row/column-band shuffles —
// so every puzzle is guaranteed valid). New Game cycles the puzzles.
// Tap a cell then tap a number 1-9 (or Erase). Mistakes count, selected
// cell / row / column highlighted, win message when complete and valid.
//
// Solitaire (Klondike, draw 1): 7 tableau columns, stock/waste,
// 4 foundations. Tap a card to select, tap a destination to move
// (alternating colours descending on tableau, same-suit ascending on
// foundations). Tap stock to draw. Win when all foundations complete.
// NOTE (limitation, not a bug): cards cannot be moved back out of a
// foundation onto the tableau.
//
// Minesweeper: 9x9, 10 mines. Tap to reveal; there is no long-press on
// this touch panel, so a Flag mode toggle button switches taps between
// reveal and flag/unflag. Number clues, flood-reveal of empty areas,
// win when all safe cells are revealed, lose shows the mines.
// Mines are placed after the first tap, so the first tap is never a mine.
//
// All drawing goes through Ui:: only — no display.* / GxEPD2 calls.
// Pieces/cards are drawn as letters: chess white pieces normal,
// black pieces bold; solitaire red suits (hearts/diamonds) bold,
// black suits (clubs/spades) normal.
//

#include <Arduino.h>

namespace eink {

// ---------------------------------------------------------------- chess
void chessNewGame();
void chessDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool chessTap(int16_t x, int16_t y);
void chessSave();
bool chessLoad();
const char *chessName();
String chessStatus();

// ---------------------------------------------------------------- sudoku
void sudokuNewGame();
void sudokuDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool sudokuTap(int16_t x, int16_t y);
void sudokuSave();
bool sudokuLoad();
const char *sudokuName();
String sudokuStatus();

// ---------------------------------------------------------------- solitaire
void solitaireNewGame();
void solitaireDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool solitaireTap(int16_t x, int16_t y);
void solitaireSave();
bool solitaireLoad();
const char *solitaireName();
String solitaireStatus();

// ---------------------------------------------------------------- minesweeper
void minesweeperNewGame();
void minesweeperDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool minesweeperTap(int16_t x, int16_t y);
void minesweeperSave();
bool minesweeperLoad();
const char *minesweeperName();
String minesweeperStatus();

}  // namespace eink
