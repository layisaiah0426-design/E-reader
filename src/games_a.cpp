// games_a.cpp — Games A: Chess, Sudoku, Solitaire, Minesweeper.
// See games_a.h for the per-game rules. All drawing through Ui:: only.
// Tiny deterministic PRNG (xorshift32) seeded from millis() at game
// start — random() is never used.

#include "games_a.h"
#include "config.h"
#include "store.h"
#include "types.h"
#include "ui.h"

namespace eink {

namespace {

// ------------------------------------------------------------ shared helpers
uint32_t g_rng = 0x12345678;
void rngSeed(uint32_t seed) {
  if (seed == 0) seed = 0x9e3779b9;
  g_rng = seed;
}
static uint32_t rngNext() {  // xorshift32
  uint32_t x = g_rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  g_rng = x;
  return x;
}
int rngBelow(int n) {  // 0 .. n-1, n > 0
  if (n <= 1) return 0;
  return (int)(rngNext() % (uint32_t)n);
}
static bool inRect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}
// Full refresh every FULL_REFRESH_EVERY_N_TURNS moves, partial otherwise.
void refreshForMove(int moveCount) {
  if (moveCount > 0 && (moveCount % FULL_REFRESH_EVERY_N_TURNS) == 0)
    Ui::refresh(true);
  else
    Ui::refresh(false);
}
// Minimal JSON field readers (no ArduinoJson dependency here).
String jsonStr(const String &json, const char *key) {
  String pat = String("\"") + key + "\":\"";
  int i = json.indexOf(pat);
  if (i < 0) return "";
  int s = i + pat.length();
  int e = json.indexOf('"', s);
  if (e < 0) return "";
  return json.substring(s, e);
}
long jsonInt(const String &json, const char *key, long def = 0) {
  String pat = String("\"") + key + "\":";
  int i = json.indexOf(pat);
  if (i < 0) return def;
  int s = i + pat.length();
  int e = s;
  while (e < (int)json.length() && (isDigit(json[e]) || json[e] == '-')) e++;
  if (e == s) return def;
  return json.substring(s, e).toInt();
}

// ================================================================ CHESS ====
struct ChessMove {
  int from = -1, to = -1;
  bool castleK = false, castleQ = false, enPassant = false;
};
struct ChessState {
  char board[64];  // 'P','N','B','R','Q','K' white; lowercase black; ' ' empty
  bool whiteToMove = true;
  uint8_t castle = 0;  // bit0 K, bit1 Q, bit2 k, bit3 q
  int ep = -1;         // en-passant target square, or -1
  int moves = 0;       // plies played (drives full-refresh cadence)
  int selected = -1;
  int over = 0;  // 0 playing, 1 checkmate, 2 stalemate
  String msg = "Your turn";
};
ChessState g_chess;
String g_chessTime;
uint8_t g_chessBatt = 0;
bool g_chessWifi = false;

int chessRow(int sq) { return sq / 8; }
int chessCol(int sq) { return sq % 8; }
int chessSq(int r, int c) { return r * 8 + c; }
bool chessOn(int r, int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }
bool chessIsWhite(char p) { return p >= 'A' && p <= 'Z'; }
bool chessIsBlack(char p) { return p >= 'a' && p <= 'z'; }
int chessVal(char p) {
  switch (p) {
    case 'P': case 'p': return 1;
    case 'N': case 'n': return 3;
    case 'B': case 'b': return 3;
    case 'R': case 'r': return 5;
    case 'Q': case 'q': return 9;
    default: return 0;
  }
}
char chessUpper(char p) { return (p >= 'a' && p <= 'z') ? (char)(p - 32) : p; }

// Is sq attacked by the given side, on board b?
bool chessAttacked(const char *b, int sq, bool byWhite) {
  int r = chessRow(sq), c = chessCol(sq);
  // Pawns.
  int pr = byWhite ? r + 1 : r - 1;
  char pawn = byWhite ? 'P' : 'p';
  if (chessOn(pr, c - 1) && b[chessSq(pr, c - 1)] == pawn) return true;
  if (chessOn(pr, c + 1) && b[chessSq(pr, c + 1)] == pawn) return true;
  // Knights.
  static const int8_t kn[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
  char knight = byWhite ? 'N' : 'n';
  for (int i = 0; i < 8; i++) {
    int nr = r + kn[i][0], nc = c + kn[i][1];
    if (chessOn(nr, nc) && b[chessSq(nr, nc)] == knight) return true;
  }
  // King.
  char king = byWhite ? 'K' : 'k';
  for (int dr = -1; dr <= 1; dr++)
    for (int dc = -1; dc <= 1; dc++) {
      if (dr == 0 && dc == 0) continue;
      if (chessOn(r + dr, c + dc) && b[chessSq(r + dr, c + dc)] == king) return true;
    }
  // Sliding pieces.
  static const int8_t dir[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1}};
  for (int d = 0; d < 8; d++) {
    int nr = r + dir[d][0], nc = c + dir[d][1];
    while (chessOn(nr, nc)) {
      char p = b[chessSq(nr, nc)];
      if (p != ' ') {
        char up = chessUpper(p);
        bool diag = d >= 4;
        bool ok = byWhite ? chessIsWhite(p) : chessIsBlack(p);
        if (ok && ((diag && (up == 'B' || up == 'Q')) || (!diag && (up == 'R' || up == 'Q'))))
          return true;
        break;
      }
      nr += dir[d][0];
      nc += dir[d][1];
    }
  }
  return false;
}
int chessKingSq(const char *b, bool white) {
  char k = white ? 'K' : 'k';
  for (int i = 0; i < 64; i++) if (b[i] == k) return i;
  return -1;
}
bool chessInCheck(const char *b, bool white) {
  int k = chessKingSq(b, white);
  return k >= 0 && chessAttacked(b, k, !white);
}

// Apply a move to board b (no legality check). Updates castle/ep on state.
void chessApply(char *b, const ChessMove &m, ChessState &st) {
  char p = b[m.from];
  char captured = b[m.to];
  b[m.to] = p;
  b[m.from] = ' ';
  if (m.enPassant) {
    int capSq = m.to + (chessIsWhite(p) ? 8 : -8);
    b[capSq] = ' ';
  }
  if (m.castleK) {  // rook h -> f
    int r = chessIsWhite(p) ? 7 : 0;
    b[chessSq(r, 5)] = b[chessSq(r, 7)];
    b[chessSq(r, 7)] = ' ';
  }
  if (m.castleQ) {  // rook a -> d
    int r = chessIsWhite(p) ? 7 : 0;
    b[chessSq(r, 3)] = b[chessSq(r, 0)];
    b[chessSq(r, 0)] = ' ';
  }
  // Promotion: always to queen.
  if (chessUpper(p) == 'P' && (chessRow(m.to) == 0 || chessRow(m.to) == 7))
    b[m.to] = chessIsWhite(p) ? 'Q' : 'q';
  // Castling rights lost when king/rook moves or a rook is captured.
  if (chessUpper(p) == 'K') st.castle &= chessIsWhite(p) ? 0xC : 0x3;
  if (m.from == chessSq(7, 0) || m.to == chessSq(7, 0)) st.castle &= ~0x2;
  if (m.from == chessSq(7, 7) || m.to == chessSq(7, 7)) st.castle &= ~0x1;
  if (m.from == chessSq(0, 0) || m.to == chessSq(0, 0)) st.castle &= ~0x8;
  if (m.from == chessSq(0, 7) || m.to == chessSq(0, 7)) st.castle &= ~0x4;
  (void)captured;
  // En-passant target: set only on a double pawn push.
  st.ep = -1;
  if (chessUpper(p) == 'P' && abs(chessRow(m.to) - chessRow(m.from)) == 2)
    st.ep = (m.from + m.to) / 2;
}

// Pseudo-legal moves for the piece on `from` (ignores own-king safety,
// except castling, which also requires the king not to pass through check).
int chessPseudo(const ChessState &st, int from, ChessMove *out, int maxOut) {
  char b[64];
  memcpy(b, st.board, 64);
  char p = b[from];
  if (p == ' ') return 0;
  bool white = chessIsWhite(p);
  int r = chessRow(from), c = chessCol(from);
  int n = 0;
  auto add = [&](int to, bool ck = false, bool cq = false, bool ep = false) {
    if (n < maxOut) { out[n].from = from; out[n].to = to; out[n].castleK = ck; out[n].castleQ = cq; out[n].enPassant = ep; n++; }
  };
  auto slide = [&](const int8_t dirs[][2], int cnt) {
    for (int d = 0; d < cnt; d++) {
      int nr = r + dirs[d][0], nc = c + dirs[d][1];
      while (chessOn(nr, nc)) {
        char q = b[chessSq(nr, nc)];
        if (q == ' ') add(chessSq(nr, nc));
        else { if ((white && chessIsBlack(q)) || (!white && chessIsWhite(q))) add(chessSq(nr, nc)); break; }
        nr += dirs[d][0]; nc += dirs[d][1];
      }
    }
  };
  char up = chessUpper(p);
  if (up == 'P') {
    int dir = white ? -1 : 1;
    int startRow = white ? 6 : 1;
    int nr = r + dir;
    if (chessOn(nr, c) && b[chessSq(nr, c)] == ' ') {
      add(chessSq(nr, c));
      if (r == startRow && b[chessSq(nr + dir, c)] == ' ') add(chessSq(nr + dir, c));
    }
    for (int dc = -1; dc <= 1; dc += 2) {
      int nc = c + dc;
      if (!chessOn(nr, nc)) continue;
      char q = b[chessSq(nr, nc)];
      if (q != ' ' && ((white && chessIsBlack(q)) || (!white && chessIsWhite(q)))) add(chessSq(nr, nc));
      if (chessSq(nr, nc) == st.ep) add(chessSq(nr, nc), false, false, true);
    }
  } else if (up == 'N') {
    static const int8_t kn[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
    for (int i = 0; i < 8; i++) {
      int nr = r + kn[i][0], nc = c + kn[i][1];
      if (!chessOn(nr, nc)) continue;
      char q = b[chessSq(nr, nc)];
      if (q == ' ' || (white && chessIsBlack(q)) || (!white && chessIsWhite(q))) add(chessSq(nr, nc));
    }
  } else if (up == 'K') {
    for (int dr = -1; dr <= 1; dr++)
      for (int dc = -1; dc <= 1; dc++) {
        if (dr == 0 && dc == 0) continue;
        int nr = r + dr, nc = c + dc;
        if (!chessOn(nr, nc)) continue;
        char q = b[chessSq(nr, nc)];
        if (q == ' ' || (white && chessIsBlack(q)) || (!white && chessIsWhite(q))) add(chessSq(nr, nc));
      }
    // Castling: king + rook unmoved, squares between empty, king not in
    // check and does not pass through / land on an attacked square.
    int kr = white ? 7 : 0;
    uint8_t kb = white ? 0x1 : 0x4, qb = white ? 0x2 : 0x8;
    if (r == kr && c == 4 && !chessInCheck(b, white)) {
      if ((st.castle & kb) && b[chessSq(kr, 5)] == ' ' && b[chessSq(kr, 6)] == ' ' &&
          b[chessSq(kr, 7)] == (white ? 'R' : 'r') &&
          !chessAttacked(b, chessSq(kr, 5), !white) && !chessAttacked(b, chessSq(kr, 6), !white))
        add(chessSq(kr, 6), true, false);
      if ((st.castle & qb) && b[chessSq(kr, 3)] == ' ' && b[chessSq(kr, 2)] == ' ' && b[chessSq(kr, 1)] == ' ' &&
          b[chessSq(kr, 0)] == (white ? 'R' : 'r') &&
          !chessAttacked(b, chessSq(kr, 3), !white) && !chessAttacked(b, chessSq(kr, 2), !white))
        add(chessSq(kr, 2), false, true);
    }
  } else {
    static const int8_t rookD[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
    static const int8_t bishD[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
    static const int8_t queenD[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1}};
    if (up == 'R') slide(rookD, 4);
    else if (up == 'B') slide(bishD, 4);
    else slide(queenD, 8);
  }
  return n;
}

// All legal moves for `white` (pseudo moves filtered by king safety).
int chessLegal(const ChessState &st, bool white, ChessMove *out, int maxOut) {
  int n = 0;
  ChessMove tmp[64];
  for (int sq = 0; sq < 64; sq++) {
    char p = st.board[sq];
    if (p == ' ') continue;
    if (white != chessIsWhite(p)) continue;
    int cnt = chessPseudo(st, sq, tmp, 64);
    for (int i = 0; i < cnt; i++) {
      ChessState copy = st;
      chessApply(copy.board, tmp[i], copy);
      if (!chessInCheck(copy.board, white)) {
        if (n < maxOut) out[n++] = tmp[i];
      }
    }
  }
  return n;
}

// Update over/msg for the side to move in st.
void chessUpdateEnd(ChessState &st) {
  ChessMove tmp[256];
  int n = chessLegal(st, st.whiteToMove, tmp, 256);
  bool check = chessInCheck(st.board, st.whiteToMove);
  if (n == 0) {
    st.over = check ? 1 : 2;
    st.msg = check ? (st.whiteToMove ? "Checkmate - you lose" : "Checkmate - you win!")
                   : "Stalemate - draw";
  } else if (check) {
    st.over = 0;
    st.msg = "Check!";
  } else {
    st.over = 0;
    st.msg = st.whiteToMove ? "Your turn" : "Device thinking...";
  }
}

void chessResetBoard(ChessState &st) {
  const char *rows[8] = {"rnbqkbnr", "pppppppp", "        ", "        ",
                         "        ", "        ", "PPPPPPPP", "RNBQKBNR"};
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 8; c++) st.board[chessSq(r, c)] = rows[r][c];
  st.whiteToMove = true;
  st.castle = 0xF;
  st.ep = -1;
  st.moves = 0;
  st.selected = -1;
  st.over = 0;
  st.msg = "Your turn";
}

String chessFen(const ChessState &st) {
  String fen;
  for (int r = 0; r < 8; r++) {
    int empty = 0;
    for (int c = 0; c < 8; c++) {
      char p = st.board[chessSq(r, c)];
      if (p == ' ') empty++;
      else { if (empty) { fen += String(empty); empty = 0; } fen += p; }
    }
    if (empty) fen += String(empty);
    if (r < 7) fen += '/';
  }
  return fen;
}
bool chessFenToBoard(const String &fen, ChessState &st) {
  int sq = 0;
  for (int i = 0; i < (int)fen.length() && sq < 64; i++) {
    char ch = fen[i];
    if (ch == '/') continue;
    if (ch >= '1' && ch <= '8') {
      int n = ch - '0';
      for (int k = 0; k < n && sq < 64; k++) st.board[sq++] = ' ';
    } else {
      st.board[sq++] = ch;
    }
  }
  return sq == 64;
}

// Device move: best capture, else random; prefer destinations White
// does not attack and moves that give check (1-ply avoidance).
void chessAiMove() {
  if (g_chess.over) return;
  ChessMove moves[256];
  int n = chessLegal(g_chess, false, moves, 256);
  if (n == 0) { chessUpdateEnd(g_chess); return; }
  int best = -1, bestScore = -1000000;
  for (int i = 0; i < n; i++) {
    ChessState copy = g_chess;
    char captured = copy.board[moves[i].to];
    if (moves[i].enPassant) captured = 'p';
    chessApply(copy.board, moves[i], copy);
    int score = chessVal(captured) * 10;
    if (chessAttacked(copy.board, moves[i].to, true))
      score -= chessVal(copy.board[moves[i].to]) / 2;  // landing on an attacked square is risky
    if (chessInCheck(copy.board, true)) score += 3;    // giving check
    score += rngBelow(3);  // tie-break jitter so equal moves vary
    if (score > bestScore) { bestScore = score; best = i; }
  }
  if (best < 0) best = rngBelow(n);
  chessApply(g_chess.board, moves[best], g_chess);
  g_chess.moves++;
  g_chess.whiteToMove = true;
  chessUpdateEnd(g_chess);
}

const int16_t CHESS_BX = 46, CHESS_BY = 108, CHESS_CELL = 56;
const int16_t CHESS_NEW_X = 20, CHESS_NEW_Y = 620, CHESS_NEW_W = 160, CHESS_NEW_H = 44;

void chessDrawBoard() {
  Ui::clear();
  Ui::statusBar(g_chessTime, g_chessBatt, g_chessWifi);
  Ui::header("Chess");
  // Board squares: dark squares get a small corner dot (a filled square
  // would hide the black piece letter); grid lines mark every square.
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      int16_t x = CHESS_BX + c * CHESS_CELL, y = CHESS_BY + r * CHESS_CELL;
      Ui::rect(x, y, CHESS_CELL, CHESS_CELL, false);
      if ((r + c) % 2 == 1) Ui::circle(x + 8, y + 8, 3, true);
      char p = g_chess.board[chessSq(r, c)];
      if (p != ' ') {
        String s; s += chessUpper(p);
        Ui::text(x + 18, y + 14, s, 3, chessIsBlack(p));  // black pieces bold
      }
    }
  }
  // Selection highlight + legal-destination dots.
  if (g_chess.selected >= 0 && !g_chess.over) {
    int sr = chessRow(g_chess.selected), sc = chessCol(g_chess.selected);
    Ui::rect(CHESS_BX + sc * CHESS_CELL - 2, CHESS_BY + sr * CHESS_CELL - 2,
             CHESS_CELL + 4, CHESS_CELL + 4, false);
    ChessMove tmp[64];
    int cnt = 0;
    ChessMove all[256];
    int n = chessLegal(g_chess, true, all, 256);
    for (int i = 0; i < n; i++) if (all[i].from == g_chess.selected) tmp[cnt++] = all[i];
    for (int i = 0; i < cnt; i++) {
      int dr = chessRow(tmp[i].to), dc = chessCol(tmp[i].to);
      Ui::circle(CHESS_BX + dc * CHESS_CELL + CHESS_CELL / 2,
                 CHESS_BY + dr * CHESS_CELL + CHESS_CELL / 2, 5, true);
    }
  }
  Ui::text(46, CHESS_BY + 8 * CHESS_CELL + 6, "a        b        c        d        e        f        g        h", 1);
  Ui::textCentered(0, 584, Ui::W, g_chess.msg, 2, true);
  Ui::button(CHESS_NEW_X, CHESS_NEW_Y, CHESS_NEW_W, CHESS_NEW_H, "New Game");
  Ui::text(200, CHESS_NEW_Y + 14, g_chess.whiteToMove ? "White to move" : "Black to move", 2);
  Ui::footerHint("Tap a piece, then tap where it goes. You are White.");
}

}  // namespace
}  // namespace eink

namespace eink {

// ------------------------------------------------------------ chess API
void chessNewGame() {
  rngSeed(millis());
  chessResetBoard(g_chess);
  chessSave();
  chessDrawBoard();
  Ui::refresh(true);
}
void chessDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  g_chessTime = timeStr; g_chessBatt = batteryPct; g_chessWifi = wifiConnected;
  chessDrawBoard();
  refreshForMove(g_chess.moves);
}
bool chessTap(int16_t x, int16_t y) {
  if (inRect(x, y, CHESS_NEW_X, CHESS_NEW_Y, CHESS_NEW_W, CHESS_NEW_H)) {
    chessNewGame();
    return true;
  }
  if (g_chess.over || !g_chess.whiteToMove) return false;
  if (!inRect(x, y, CHESS_BX, CHESS_BY, 8 * CHESS_CELL, 8 * CHESS_CELL)) return false;
  int sq = chessSq((y - CHESS_BY) / CHESS_CELL, (x - CHESS_BX) / CHESS_CELL);
  char p = g_chess.board[sq];
  if (g_chess.selected < 0) {
    if (chessIsWhite(p)) {
      ChessMove all[256];
      int n = chessLegal(g_chess, true, all, 256);
      bool has = false;
      for (int i = 0; i < n; i++) if (all[i].from == sq) has = true;
      if (has) { g_chess.selected = sq; g_chess.msg = "Tap a destination"; }
    }
    chessDrawBoard(); refreshForMove(g_chess.moves);
    return true;
  }
  if (sq == g_chess.selected) {
    g_chess.selected = -1; g_chess.msg = "Your turn";
    chessDrawBoard(); refreshForMove(g_chess.moves);
    return true;
  }
  if (chessIsWhite(p)) {  // reselect another own piece
    g_chess.selected = sq;
    chessDrawBoard(); refreshForMove(g_chess.moves);
    return true;
  }
  ChessMove all[256];
  int n = chessLegal(g_chess, true, all, 256);
  ChessMove *mv = nullptr;
  for (int i = 0; i < n; i++) if (all[i].from == g_chess.selected && all[i].to == sq) mv = &all[i];
  if (!mv) {  // illegal destination: keep selection, say so
    g_chess.msg = "Illegal move";
    chessDrawBoard(); refreshForMove(g_chess.moves);
    return true;
  }
  ChessMove chosen = *mv;
  g_chess.selected = -1;
  chessApply(g_chess.board, chosen, g_chess);
  g_chess.moves++;
  g_chess.whiteToMove = false;
  chessUpdateEnd(g_chess);
  if (!g_chess.over) {
    chessAiMove();  // device replies immediately, same turn
    chessSave();
  } else {
    chessSave();
  }
  chessDrawBoard();
  refreshForMove(g_chess.moves);
  return true;
}
void chessSave() {
  String j = "{\"fen\":\"" + chessFen(g_chess) + "\",\"turn\":\"";
  j += g_chess.whiteToMove ? "w" : "b";
  j += "\",\"castle\":" + String((int)g_chess.castle);
  j += ",\"ep\":" + String(g_chess.ep);
  j += ",\"moves\":" + String(g_chess.moves);
  j += ",\"over\":" + String(g_chess.over);
  j += ",\"msg\":\"" + g_chess.msg + "\"}";
  Store::saveGame("chess", j);
}
bool chessLoad() {
  String j = Store::loadGame("chess");
  if (j.length() == 0) return false;
  String fen = jsonStr(j, "fen");
  ChessState st;
  chessResetBoard(st);
  if (!chessFenToBoard(fen, st)) return false;
  st.whiteToMove = jsonStr(j, "turn") != "b";
  st.castle = (uint8_t)jsonInt(j, "castle", 0xF);
  st.ep = (int)jsonInt(j, "ep", -1);
  st.moves = (int)jsonInt(j, "moves", 0);
  st.over = (int)jsonInt(j, "over", 0);
  st.msg = jsonStr(j, "msg");
  if (st.msg.length() == 0) st.msg = "Your turn";
  st.selected = -1;
  g_chess = st;
  chessUpdateEnd(g_chess);
  // Keep the saved end-state message if the game was over.
  if (st.over) { g_chess.over = st.over; g_chess.msg = st.msg; }
  return true;
}
const char *chessName() { return "Chess"; }
String chessStatus() { return g_chess.msg; }

// =============================================================== SUDOKU ====
namespace {
struct SudokuState {
  uint8_t grid[81];
  uint8_t givens[81];
  uint8_t solution[81];
  uint8_t puzzleIdx = 0;
  int mistakes = 0;
  int selected = -1;  // 0..80, or -1
  bool won = false;
  String msg = "Tap a cell, then a number";
};
SudokuState g_sudoku;
String g_sudokuTime;
uint8_t g_sudokuBatt = 0;
bool g_sudokuWifi = false;

// Classic easy puzzle + solution (81 chars each, '0' = empty).
const char *SUDOKU_BASE =
    "530070000600195000098000060800060003400803001700020006060000280000419005000080079";
const char *SUDOKU_BASE_SOL =
    "534678912672195348198342567859761423426853791713924856961537284287419635345286179";

// Deterministic transform of the base puzzle: digit permutation +
// row shuffles within bands + band order + same for columns.
// Guarantees puzzles 2 and 3 are valid and solvable.
void sudokuBuildPuzzle(uint8_t idx) {
  uint32_t save = g_rng;
  rngSeed(1000u + (uint32_t)idx * 7919u);
  uint8_t digitMap[10];
  for (int d = 0; d < 10; d++) digitMap[d] = d;
  for (int i = 9; i > 1; i--) { int j = rngBelow(i) + 1; uint8_t t = digitMap[i]; digitMap[i] = digitMap[j]; digitMap[j] = t; }
  uint8_t rowPerm[9], colPerm[9];
  uint8_t bands[3] = {0, 1, 2};
  for (int i = 2; i > 0; i--) { int j = rngBelow(i + 1); uint8_t t = bands[i]; bands[i] = bands[j]; bands[j] = t; }
  int rp = 0;
  for (int b = 0; b < 3; b++) {
    uint8_t within[3] = {0, 1, 2};
    for (int i = 2; i > 0; i--) { int j = rngBelow(i + 1); uint8_t t = within[i]; within[i] = within[j]; within[j] = t; }
    for (int k = 0; k < 3; k++) rowPerm[rp++] = bands[b] * 3 + within[k];
  }
  uint8_t stacks[3] = {0, 1, 2};
  for (int i = 2; i > 0; i--) { int j = rngBelow(i + 1); uint8_t t = stacks[i]; stacks[i] = stacks[j]; stacks[j] = t; }
  int cp = 0;
  for (int b = 0; b < 3; b++) {
    uint8_t within[3] = {0, 1, 2};
    for (int i = 2; i > 0; i--) { int j = rngBelow(i + 1); uint8_t t = within[i]; within[i] = within[j]; within[j] = t; }
    for (int k = 0; k < 3; k++) colPerm[cp++] = stacks[b] * 3 + within[k];
  }
  for (int r = 0; r < 9; r++) {
    for (int c = 0; c < 9; c++) {
      int src = rowPerm[r] * 9 + colPerm[c];
      uint8_t pv = (uint8_t)(SUDOKU_BASE[src] - '0');
      uint8_t sv = (uint8_t)(SUDOKU_BASE_SOL[src] - '0');
      g_sudoku.grid[r * 9 + c] = digitMap[pv];
      g_sudoku.givens[r * 9 + c] = digitMap[pv];
      g_sudoku.solution[r * 9 + c] = digitMap[sv];
    }
  }
  g_rng = save;
}
void sudokuReset(uint8_t idx) {
  g_sudoku.puzzleIdx = idx % 3;
  g_sudoku.mistakes = 0;
  g_sudoku.selected = -1;
  g_sudoku.won = false;
  g_sudoku.msg = "Tap a cell, then a number";
  sudokuBuildPuzzle(g_sudoku.puzzleIdx);
}
bool sudokuComplete() {
  for (int i = 0; i < 81; i++) if (g_sudoku.grid[i] == 0) return false;
  return true;
}
const int16_t SUD_X = 54, SUD_Y = 108, SUD_CELL = 48;
const int16_t SUD_PAD_Y = 580, SUD_PAD_H = 48;
const int16_t SUD_NEW_X = 20, SUD_NEW_Y = 748, SUD_NEW_W = 160, SUD_NEW_H = 44;

void sudokuDrawBoard() {
  Ui::clear();
  Ui::statusBar(g_sudokuTime, g_sudokuBatt, g_sudokuWifi);
  Ui::header("Sudoku");
  Ui::text(20, 92, String("Puzzle ") + String((int)g_sudoku.puzzleIdx + 1) + " of 3    Mistakes: " + String(g_sudoku.mistakes), 2);
  int selR = g_sudoku.selected >= 0 ? g_sudoku.selected / 9 : -1;
  int selC = g_sudoku.selected >= 0 ? g_sudoku.selected % 9 : -1;
  for (int r = 0; r < 9; r++) {
    for (int c = 0; c < 9; c++) {
      int16_t x = SUD_X + c * SUD_CELL, y = SUD_Y + r * SUD_CELL;
      Ui::rect(x, y, SUD_CELL, SUD_CELL, false);
      // 3x3 box borders: thicker look via a second offset rect.
      if (c % 3 == 0) Ui::line(x, y, x, y + SUD_CELL);
      if (r % 3 == 0) Ui::line(x, y, x + SUD_CELL, y);
      // Highlight selected row / column / box with a corner dot.
      if (g_sudoku.selected >= 0 && (r == selR || c == selC ||
          (r / 3 == selR / 3 && c / 3 == selC / 3)))
        Ui::circle(x + 6, y + 6, 2, true);
      uint8_t v = g_sudoku.grid[r * 9 + c];
      if (v) {
        String s = String((int)v);
        // Givens bold, entered digits normal.
        Ui::text(x + 17, y + 12, s, 2, g_sudoku.givens[r * 9 + c] != 0);
      }
    }
  }
  if (g_sudoku.selected >= 0) {
    Ui::rect(SUD_X + selC * SUD_CELL - 2, SUD_Y + selR * SUD_CELL - 2,
             SUD_CELL + 4, SUD_CELL + 4, false);
  }
  // Number pad: 1-5 top row, 6-9 + Erase bottom row.
  for (int i = 0; i < 10; i++) {
    int16_t bx = 12 + (i % 5) * 104;
    int16_t by = SUD_PAD_Y + (i / 5) * (SUD_PAD_H + 8);
    String label = (i < 9) ? String(i + 1) : "Erase";
    Ui::button(bx, by, 96, SUD_PAD_H, label);
  }
  Ui::textCentered(0, 700, Ui::W, g_sudoku.won ? "Solved! Well done." : g_sudoku.msg, 2, true);
  Ui::button(SUD_NEW_X, SUD_NEW_Y, SUD_NEW_W, SUD_NEW_H, "New Game");
  Ui::text(200, SUD_NEW_Y + 14, "Cycles puzzles 1-3", 1);
  Ui::footerHint("Tap a cell, then tap 1-9. Erase clears your entry.");
}

}  // namespace
}  // namespace eink

namespace eink {

// ----------------------------------------------------------- sudoku API
void sudokuNewGame() {
  rngSeed(millis());
  sudokuReset((g_sudoku.puzzleIdx + 1) % 3);
  sudokuSave();
  sudokuDrawBoard();
  Ui::refresh(true);
}
void sudokuDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  g_sudokuTime = timeStr; g_sudokuBatt = batteryPct; g_sudokuWifi = wifiConnected;
  sudokuDrawBoard();
  int filled = 0;
  for (int i = 0; i < 81; i++) if (g_sudoku.grid[i] && !g_sudoku.givens[i]) filled++;
  refreshForMove(filled + g_sudoku.mistakes);
}
bool sudokuTap(int16_t x, int16_t y) {
  if (inRect(x, y, SUD_NEW_X, SUD_NEW_Y, SUD_NEW_W, SUD_NEW_H)) {
    sudokuNewGame();
    return true;
  }
  if (inRect(x, y, SUD_X, SUD_Y, 9 * SUD_CELL, 9 * SUD_CELL)) {
    int r = (y - SUD_Y) / SUD_CELL, c = (x - SUD_X) / SUD_CELL;
    g_sudoku.selected = r * 9 + c;
    sudokuDrawBoard(); Ui::refresh(false);
    return true;
  }
  for (int i = 0; i < 10; i++) {
    int16_t bx = 12 + (i % 5) * 104;
    int16_t by = SUD_PAD_Y + (i / 5) * (SUD_PAD_H + 8);
    if (!inRect(x, y, bx, by, 96, SUD_PAD_H)) continue;
    if (g_sudoku.selected < 0 || g_sudoku.won) return true;
    int cell = g_sudoku.selected;
    if (g_sudoku.givens[cell]) { g_sudoku.msg = "That cell is given"; sudokuDrawBoard(); Ui::refresh(false); return true; }
    if (i == 9) {  // Erase
      g_sudoku.grid[cell] = 0;
      g_sudoku.msg = "Erased";
    } else {
      uint8_t d = (uint8_t)(i + 1);
      if (g_sudoku.solution[cell] == d) {
        g_sudoku.grid[cell] = d;
        g_sudoku.msg = "Good";
        if (sudokuComplete()) { g_sudoku.won = true; g_sudoku.msg = "Solved! Well done."; }
      } else {
        g_sudoku.mistakes++;
        g_sudoku.msg = "Not " + String((int)d) + " - try again";
      }
    }
    sudokuSave();
    sudokuDrawBoard();
    int filled = 0;
    for (int k = 0; k < 81; k++) if (g_sudoku.grid[k] && !g_sudoku.givens[k]) filled++;
    refreshForMove(filled + g_sudoku.mistakes);
    return true;
  }
  return false;
}
void sudokuSave() {
  String g;
  for (int i = 0; i < 81; i++) g += (char)('0' + g_sudoku.grid[i]);
  String j = "{\"p\":" + String((int)g_sudoku.puzzleIdx);
  j += ",\"g\":\"" + g + "\"";
  j += ",\"m\":" + String(g_sudoku.mistakes);
  j += ",\"sel\":" + String(g_sudoku.selected);
  j += ",\"won\":" + String(g_sudoku.won ? 1 : 0) + "}";
  Store::saveGame("sudoku", j);
}
bool sudokuLoad() {
  String j = Store::loadGame("sudoku");
  if (j.length() == 0) return false;
  String g = jsonStr(j, "g");
  if (g.length() != 81) return false;
  sudokuReset((uint8_t)jsonInt(j, "p", 0));  // rebuilds givens + solution
  for (int i = 0; i < 81; i++) g_sudoku.grid[i] = (uint8_t)(g[i] - '0');
  g_sudoku.mistakes = (int)jsonInt(j, "m", 0);
  g_sudoku.selected = (int)jsonInt(j, "sel", -1);
  g_sudoku.won = jsonInt(j, "won", 0) != 0;
  g_sudoku.msg = g_sudoku.won ? "Solved! Well done." : "Tap a cell, then a number";
  return true;
}
const char *sudokuName() { return "Sudoku"; }
String sudokuStatus() {
  if (g_sudoku.won) return "Solved!";
  return "Puzzle " + String((int)g_sudoku.puzzleIdx + 1) + " - Mistakes: " + String(g_sudoku.mistakes);
}

// ============================================================ SOLITAIRE ====
namespace {
struct Pile {
  uint8_t cards[52];
  uint8_t up[52];  // 1 = face up
  uint8_t n = 0;
  void clear() { n = 0; }
  void push(uint8_t id, uint8_t faceUp) { if (n < 52) { cards[n] = id; up[n] = faceUp; n++; } }
  bool pop(uint8_t &id, uint8_t &faceUp) {
    if (n == 0) return false;
    n--; id = cards[n]; faceUp = up[n]; return true;
  }
  bool top(uint8_t &id, uint8_t &faceUp) const {
    if (n == 0) return false;
    id = cards[n - 1]; faceUp = up[n - 1]; return true;
  }
};
struct SolitaireState {
  Pile stock, waste, found[4], tab[7];
  uint8_t selKind = 0;  // 0 none, 1 waste, 2 tableau
  uint8_t selCol = 0, selIdx = 0;
  int moves = 0;
  bool won = false;
  String msg = "Tap a card, then a destination";
};
SolitaireState g_sol;
String g_solTime;
uint8_t g_solBatt = 0;
bool g_solWifi = false;

int solRank(uint8_t id) { return id % 13 + 1; }
int solSuit(uint8_t id) { return id / 13; }  // 0 C, 1 D, 2 H, 3 S
bool solIsRed(uint8_t id) { int s = solSuit(id); return s == 1 || s == 2; }
char solSuitChar(uint8_t id) { static const char *S = "CDHS"; return S[solSuit(id)]; }
String solRankStr(uint8_t id) {
  int r = solRank(id);
  if (r == 1) return "A";
  if (r == 11) return "J";
  if (r == 12) return "Q";
  if (r == 13) return "K";
  return String(r);
}
String solCardLabel(uint8_t id) { return solRankStr(id) + String(solSuitChar(id)); }

void solitaireDeal() {
  g_sol.stock.clear(); g_sol.waste.clear();
  for (int i = 0; i < 4; i++) g_sol.found[i].clear();
  for (int i = 0; i < 7; i++) g_sol.tab[i].clear();
  uint8_t deck[52];
  for (int i = 0; i < 52; i++) deck[i] = i;
  for (int i = 51; i > 0; i--) { int j = rngBelow(i + 1); uint8_t t = deck[i]; deck[i] = deck[j]; deck[j] = t; }
  int d = 0;
  for (int col = 0; col < 7; col++)
    for (int k = 0; k <= col; k++)
      g_sol.tab[col].push(deck[d++], (k == col) ? 1 : 0);
  while (d < 52) g_sol.stock.push(deck[d++], 0);
  g_sol.selKind = 0;
  g_sol.moves = 0;
  g_sol.won = false;
  g_sol.msg = "Tap a card, then a destination";
}
bool solitaireWon() {
  int total = 0;
  for (int i = 0; i < 4; i++) total += g_sol.found[i].n;
  return total == 52;
}
void solFlipTop(int col) {
  Pile &p = g_sol.tab[col];
  if (p.n > 0 && !p.up[p.n - 1]) p.up[p.n - 1] = 1;
}
// Moving stack: first card id + size for the current selection.
bool solSelStack(uint8_t &firstId, uint8_t &size) {
  if (g_sol.selKind == 1) {
    uint8_t id, up;
    if (!g_sol.waste.top(id, up)) return false;
    firstId = id; size = 1; return true;
  }
  if (g_sol.selKind == 2) {
    Pile &p = g_sol.tab[g_sol.selCol];
    if (g_sol.selIdx >= p.n) return false;
    firstId = p.cards[g_sol.selIdx];
    size = p.n - g_sol.selIdx;
    return true;
  }
  return false;
}
// Is the selected stack a legal run (descending, alternating colours)?
bool solSelStackValid() {
  if (g_sol.selKind != 2) return true;
  Pile &p = g_sol.tab[g_sol.selCol];
  for (int i = g_sol.selIdx; i < p.n; i++) if (!p.up[i]) return false;
  for (int i = g_sol.selIdx; i + 1 < p.n; i++) {
    if (solRank(p.cards[i]) != solRank(p.cards[i + 1]) + 1) return false;
    if (solIsRed(p.cards[i]) == solIsRed(p.cards[i + 1])) return false;
  }
  return true;
}
bool solCanToTableau(uint8_t firstId, int destCol) {
  Pile &d = g_sol.tab[destCol];
  if (d.n == 0) return solRank(firstId) == 13;  // only a King on empty
  uint8_t id, up;
  if (!d.top(id, up) || !up) return false;
  return solRank(id) == solRank(firstId) + 1 && solIsRed(id) != solIsRed(firstId);
}
void solDoMoveToTableau(int destCol) {
  uint8_t firstId, size;
  if (!solSelStack(firstId, size)) return;
  // Remove from source.
  uint8_t ids[20];
  uint8_t ups[20];
  if (g_sol.selKind == 1) {
    uint8_t id, up; g_sol.waste.pop(id, up); ids[0] = id; ups[0] = up;
  } else {
    Pile &s = g_sol.tab[g_sol.selCol];
    for (int i = 0; i < size; i++) { ids[i] = s.cards[g_sol.selIdx + i]; ups[i] = s.up[g_sol.selIdx + i]; }
    s.n = g_sol.selIdx;
    solFlipTop(g_sol.selCol);
  }
  for (int i = 0; i < size; i++) g_sol.tab[destCol].push(ids[i], ups[i]);
  g_sol.selKind = 0;
  g_sol.moves++;
  g_sol.msg = "Moved";
  if (solitaireWon()) { g_sol.won = true; g_sol.msg = "You win! All foundations complete."; }
}
bool solDoMoveToFoundation(int f) {
  uint8_t firstId, size;
  if (!solSelStack(firstId, size) || size != 1) return false;
  if (solSuit(firstId) != f) return false;
  if (solRank(firstId) != (int)g_sol.found[f].n + 1) return false;
  uint8_t id, up;
  if (g_sol.selKind == 1) g_sol.waste.pop(id, up);
  else {
    Pile &s = g_sol.tab[g_sol.selCol];
    s.pop(id, up);
    solFlipTop(g_sol.selCol);
  }
  g_sol.found[f].push(firstId, 1);
  g_sol.selKind = 0;
  g_sol.moves++;
  g_sol.msg = "To foundation";
  if (solitaireWon()) { g_sol.won = true; g_sol.msg = "You win! All foundations complete."; }
  return true;
}

const int16_t SOL_CW = 64, SOL_CH = 84;
const int16_t SOL_TOP_Y = 108, SOL_TAB_Y = 210;
const int16_t SOL_STOCK_X = 12, SOL_WASTE_X = 86;
const int16_t SOL_FOUND_X[4] = {234, 308, 382, 456};
const int16_t SOL_NEW_X = 20, SOL_NEW_Y = 856, SOL_NEW_W = 160, SOL_NEW_H = 44;
int16_t solColX(int col) { return 12 + col * 74; }
int solOverlap(int col) {
  int n = g_sol.tab[col].n;
  if (n <= 1) return 26;
  int o = 586 / (n - 1);
  return o > 26 ? 26 : o;
}
int16_t solCardY(int col, int idx) { return SOL_TAB_Y + idx * solOverlap(col); }
void solDrawCard(int16_t x, int16_t y, uint8_t id, uint8_t faceUp) {
  Ui::rect(x, y, SOL_CW, SOL_CH, false);
  if (!faceUp) {  // card back: an X
    Ui::line(x + 6, y + 6, x + SOL_CW - 6, y + SOL_CH - 6);
    Ui::line(x + SOL_CW - 6, y + 6, x + 6, y + SOL_CH - 6);
    return;
  }
  // Red suits bold, black suits normal.
  Ui::text(x + 6, y + 8, solCardLabel(id), 2, solIsRed(id));
  Ui::text(x + 6, y + 34, String(solSuitChar(id)), 2, solIsRed(id));
}
void solitaireDrawBoard() {
  Ui::clear();
  Ui::statusBar(g_solTime, g_solBatt, g_solWifi);
  Ui::header("Solitaire");
  // Stock / waste.
  Ui::rect(SOL_STOCK_X, SOL_TOP_Y, SOL_CW, SOL_CH, false);
  if (g_sol.stock.n > 0) {
    Ui::line(SOL_STOCK_X + 6, SOL_TOP_Y + 6, SOL_STOCK_X + SOL_CW - 6, SOL_TOP_Y + SOL_CH - 6);
    Ui::line(SOL_STOCK_X + SOL_CW - 6, SOL_TOP_Y + 6, SOL_STOCK_X + 6, SOL_TOP_Y + SOL_CH - 6);
  } else {
    Ui::text(SOL_STOCK_X + 6, SOL_TOP_Y + 34, "Empty", 1);
  }
  Ui::text(SOL_STOCK_X + 8, SOL_TOP_Y + SOL_CH + 4, "Stock", 1);
  Ui::rect(SOL_WASTE_X, SOL_TOP_Y, SOL_CW, SOL_CH, false);
  {
    uint8_t id, up;
    if (g_sol.waste.top(id, up)) solDrawCard(SOL_WASTE_X, SOL_TOP_Y, id, up);
  }
  Ui::text(SOL_WASTE_X + 8, SOL_TOP_Y + SOL_CH + 4, "Waste", 1);
  // Foundations.
  for (int f = 0; f < 4; f++) {
    Ui::rect(SOL_FOUND_X[f], SOL_TOP_Y, SOL_CW, SOL_CH, false);
    if (g_sol.found[f].n > 0) {
      uint8_t id, up; g_sol.found[f].top(id, up);
      solDrawCard(SOL_FOUND_X[f], SOL_TOP_Y, id, 1);
    } else {
      char suitLbl[2] = {"CDHS"[f], '\0'};
      Ui::text(SOL_FOUND_X[f] + 24, SOL_TOP_Y + 34, String(suitLbl), 2);
    }
  }
  Ui::text(SOL_FOUND_X[0] + 8, SOL_TOP_Y + SOL_CH + 4, "Foundations: A to K, same suit", 1);
  // Tableau.
  for (int col = 0; col < 7; col++) {
    int16_t cx = solColX(col);
    Pile &p = g_sol.tab[col];
    if (p.n == 0) Ui::rect(cx, SOL_TAB_Y, SOL_CW, SOL_CH, false);
    for (int i = 0; i < p.n; i++) {
      int16_t cy = solCardY(col, i);
      bool selected = (g_sol.selKind == 2 && g_sol.selCol == col && i >= (int)g_sol.selIdx);
      if (selected) Ui::rect(cx - 2, cy - 2, SOL_CW + 4, SOL_CH + 4, false);
      solDrawCard(cx, cy, p.cards[i], p.up[i]);
    }
  }
  // Waste selection highlight.
  if (g_sol.selKind == 1)
    Ui::rect(SOL_WASTE_X - 2, SOL_TOP_Y - 2, SOL_CW + 4, SOL_CH + 4, false);
  Ui::textCentered(0, 812, Ui::W, g_sol.won ? "You win! All foundations complete." : g_sol.msg, 2, true);
  Ui::button(SOL_NEW_X, SOL_NEW_Y, SOL_NEW_W, SOL_NEW_H, "New Game");
  Ui::footerHint("Tap stock to draw 1. Tap a card, then a tableau or foundation.");
}

String solPileToStr(const Pile &p) {
  String s;
  for (int i = 0; i < p.n; i++) {
    if (i) s += ",";
    s += String((int)p.cards[i]) + ":" + String((int)p.up[i]);
  }
  return s;
}
bool solStrToPile(const String &s, Pile &p) {
  p.clear();
  if (s.length() == 0) return true;
  int start = 0;
  while (start < (int)s.length()) {
    int comma = s.indexOf(',', start);
    String tok = (comma < 0) ? s.substring(start) : s.substring(start, comma);
    int colon = tok.indexOf(':');
    if (colon < 0) return false;
    p.push((uint8_t)tok.substring(0, colon).toInt(), (uint8_t)tok.substring(colon + 1).toInt());
    if (comma < 0) break;
    start = comma + 1;
  }
  return true;
}

}  // namespace
}  // namespace eink

namespace eink {

// -------------------------------------------------------- solitaire API
void solitaireNewGame() {
  rngSeed(millis());
  solitaireDeal();
  solitaireSave();
  solitaireDrawBoard();
  Ui::refresh(true);
}
void solitaireDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  g_solTime = timeStr; g_solBatt = batteryPct; g_solWifi = wifiConnected;
  solitaireDrawBoard();
  refreshForMove(g_sol.moves);
}
bool solitaireTap(int16_t x, int16_t y) {
  if (inRect(x, y, SOL_NEW_X, SOL_NEW_Y, SOL_NEW_W, SOL_NEW_H)) {
    solitaireNewGame();
    return true;
  }
  // Stock: draw 1, or recycle the waste when empty.
  if (inRect(x, y, SOL_STOCK_X, SOL_TOP_Y, SOL_CW, SOL_CH)) {
    if (g_sol.stock.n > 0) {
      uint8_t id, up;
      g_sol.stock.pop(id, up);
      g_sol.waste.push(id, 1);
      g_sol.moves++;
      g_sol.msg = "Drew a card";
    } else if (g_sol.waste.n > 0) {
      uint8_t id, up;
      while (g_sol.waste.pop(id, up)) g_sol.stock.push(id, 0);
      g_sol.msg = "Stock recycled";
    } else {
      g_sol.msg = "Stock is empty";
    }
    g_sol.selKind = 0;
    solitaireSave();
    solitaireDrawBoard();
    refreshForMove(g_sol.moves);
    return true;
  }
  // Waste: select / deselect its top card.
  if (inRect(x, y, SOL_WASTE_X, SOL_TOP_Y, SOL_CW, SOL_CH)) {
    uint8_t id, up;
    if (!g_sol.waste.top(id, up)) return true;
    if (g_sol.selKind == 1) { g_sol.selKind = 0; g_sol.msg = "Tap a card, then a destination"; }
    else { g_sol.selKind = 1; g_sol.msg = "Tap a tableau or foundation"; }
    solitaireDrawBoard(); Ui::refresh(false);
    return true;
  }
  // Foundations: destination only (cards cannot be moved back out).
  for (int f = 0; f < 4; f++) {
    if (inRect(x, y, SOL_FOUND_X[f], SOL_TOP_Y, SOL_CW, SOL_CH)) {
      if (g_sol.selKind == 0) return true;
      if (!solDoMoveToFoundation(f)) g_sol.msg = "Illegal move for that foundation";
      solitaireSave();
      solitaireDrawBoard();
      refreshForMove(g_sol.moves);
      return true;
    }
  }
  // Tableau columns.
  for (int col = 0; col < 7; col++) {
    int16_t cx = solColX(col);
    if (x < cx || x >= cx + SOL_CW || y < SOL_TAB_Y) continue;
    Pile &p = g_sol.tab[col];
    int idx = -1;
    if (p.n > 0) {
      idx = (y - SOL_TAB_Y) / solOverlap(col);
      if (idx >= p.n) idx = p.n - 1;
      if (idx < 0) idx = 0;
    }
    if (g_sol.selKind == 0) {
      if (idx >= 0 && p.up[idx]) {
        g_sol.selKind = 2; g_sol.selCol = col; g_sol.selIdx = idx;
        g_sol.msg = solSelStackValid() ? "Tap a destination" : "That run cannot move";
        if (!solSelStackValid()) g_sol.selKind = 0;
      }
      solitaireDrawBoard(); Ui::refresh(false);
      return true;
    }
    // A selection exists: tapping the selected stack deselects it.
    if (g_sol.selKind == 2 && g_sol.selCol == col && idx >= (int)g_sol.selIdx) {
      g_sol.selKind = 0; g_sol.msg = "Tap a card, then a destination";
      solitaireDrawBoard(); Ui::refresh(false);
      return true;
    }
    uint8_t firstId, size;
    if (solSelStack(firstId, size) && solCanToTableau(firstId, col)) {
      solDoMoveToTableau(col);
    } else if (idx >= 0 && p.up[idx]) {
      // Illegal destination, but a face-up card was tapped: reselect it.
      g_sol.selKind = 2; g_sol.selCol = col; g_sol.selIdx = idx;
      g_sol.msg = solSelStackValid() ? "Tap a destination" : "That run cannot move";
      if (!solSelStackValid()) { g_sol.selKind = 0; g_sol.msg = "Illegal move"; }
    } else {
      g_sol.msg = "Illegal move";
    }
    solitaireSave();
    solitaireDrawBoard();
    refreshForMove(g_sol.moves);
    return true;
  }
  return false;
}
void solitaireSave() {
  String j = "{\"s\":\"" + solPileToStr(g_sol.stock) + "\"";
  j += ",\"w\":\"" + solPileToStr(g_sol.waste) + "\"";
  for (int i = 0; i < 4; i++) j += ",\"f" + String(i) + "\":\"" + solPileToStr(g_sol.found[i]) + "\"";
  for (int i = 0; i < 7; i++) j += ",\"t" + String(i) + "\":\"" + solPileToStr(g_sol.tab[i]) + "\"";
  j += ",\"moves\":" + String(g_sol.moves);
  j += ",\"won\":" + String(g_sol.won ? 1 : 0) + "}";
  Store::saveGame("solitaire", j);
}
bool solitaireLoad() {
  String j = Store::loadGame("solitaire");
  if (j.length() == 0) return false;
  SolitaireState st;
  solitaireDeal();  // sane defaults if a pile is missing/corrupt
  if (!solStrToPile(jsonStr(j, "s"), st.stock)) return false;
  if (!solStrToPile(jsonStr(j, "w"), st.waste)) return false;
  char key[4];
  for (int i = 0; i < 4; i++) { snprintf(key, sizeof(key), "f%d", i); if (!solStrToPile(jsonStr(j, key), st.found[i])) return false; }
  for (int i = 0; i < 7; i++) { snprintf(key, sizeof(key), "t%d", i); if (!solStrToPile(jsonStr(j, key), st.tab[i])) return false; }
  st.moves = (int)jsonInt(j, "moves", 0);
  st.won = jsonInt(j, "won", 0) != 0;
  st.msg = st.won ? "You win! All foundations complete." : "Tap a card, then a destination";
  st.selKind = 0;
  g_sol = st;
  return true;
}
const char *solitaireName() { return "Solitaire"; }
String solitaireStatus() {
  if (g_sol.won) return "You win!";
  int f = 0;
  for (int i = 0; i < 4; i++) f += g_sol.found[i].n;
  return "Foundations: " + String(f) + "/52";
}

// ========================================================== MINESWEEPER ====
namespace {
struct MinesState {
  bool mine[81];
  bool revealed[81];
  bool flagged[81];
  uint8_t adj[81];
  bool started = false;
  bool over = false;
  bool won = false;
  bool flagMode = false;
  int revealedCount = 0;
  int moves = 0;
  String msg = "Tap a cell to reveal";
};
MinesState g_mines;
String g_minesTime;
uint8_t g_minesBatt = 0;
bool g_minesWifi = false;

void minesReset() {
  for (int i = 0; i < 81; i++) {
    g_mines.mine[i] = false; g_mines.revealed[i] = false;
    g_mines.flagged[i] = false; g_mines.adj[i] = 0;
  }
  g_mines.started = false; g_mines.over = false; g_mines.won = false;
  g_mines.flagMode = false; g_mines.revealedCount = 0; g_mines.moves = 0;
  g_mines.msg = "Tap a cell to reveal";
}
void minesPlace(int safeSq) {
  int cells[81], n = 0;
  for (int i = 0; i < 81; i++) if (i != safeSq) cells[n++] = i;
  for (int i = n - 1; i > 0; i--) { int j = rngBelow(i + 1); int t = cells[i]; cells[i] = cells[j]; cells[j] = t; }
  for (int i = 0; i < 10; i++) g_mines.mine[cells[i]] = true;
  for (int r = 0; r < 9; r++) {
    for (int c = 0; c < 9; c++) {
      int cnt = 0;
      for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++) {
          if (dr == 0 && dc == 0) continue;
          int nr = r + dr, nc = c + dc;
          if (nr >= 0 && nr < 9 && nc >= 0 && nc < 9 && g_mines.mine[nr * 9 + nc]) cnt++;
        }
      g_mines.adj[r * 9 + c] = (uint8_t)cnt;
    }
  }
  g_mines.started = true;
}
void minesReveal(int sq) {
  // 512 slots: a cell can be pushed several times by different
  // neighbours before it is popped and marked revealed.
  int stack[512], sp = 0;
  stack[sp++] = sq;
  while (sp > 0) {
    int cur = stack[--sp];
    if (g_mines.revealed[cur] || g_mines.flagged[cur]) continue;
    g_mines.revealed[cur] = true;
    g_mines.revealedCount++;
    if (g_mines.adj[cur] == 0 && !g_mines.mine[cur]) {
      int r = cur / 9, c = cur % 9;
      for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++) {
          if (dr == 0 && dc == 0) continue;
          int nr = r + dr, nc = c + dc;
          if (nr >= 0 && nr < 9 && nc >= 0 && nc < 9) {
            int ns = nr * 9 + nc;
            if (!g_mines.revealed[ns] && !g_mines.flagged[ns]) stack[sp++] = ns;
          }
        }
    }
  }
}
int minesFlagCount() {
  int n = 0;
  for (int i = 0; i < 81; i++) if (g_mines.flagged[i]) n++;
  return n;
}
const int16_t MN_X = 54, MN_Y = 108, MN_CELL = 48;
const int16_t MN_FLAG_X = 20, MN_FLAG_Y = 600, MN_FLAG_W = 160, MN_FLAG_H = 44;
const int16_t MN_NEW_X = 200, MN_NEW_Y = 600, MN_NEW_W = 160, MN_NEW_H = 44;

void minesweeperDrawBoard() {
  Ui::clear();
  Ui::statusBar(g_minesTime, g_minesBatt, g_minesWifi);
  Ui::header("Minesweeper");
  Ui::text(20, 92, String("Mines: ") + String(10 - minesFlagCount()) + " left    Revealed: " +
           String(g_mines.revealedCount) + "/71", 2);
  for (int r = 0; r < 9; r++) {
    for (int c = 0; c < 9; c++) {
      int16_t x = MN_X + c * MN_CELL, y = MN_Y + r * MN_CELL;
      int sq = r * 9 + c;
      Ui::rect(x, y, MN_CELL, MN_CELL, false);
      if (g_mines.revealed[sq]) {
        if (g_mines.mine[sq]) {
          Ui::circle(x + MN_CELL / 2, y + MN_CELL / 2, 10, true);  // mine
        } else if (g_mines.adj[sq] > 0) {
          Ui::text(x + 17, y + 12, String((int)g_mines.adj[sq]), 2, true);
        }
        // Revealed empty cell: left blank.
      } else if (g_mines.flagged[sq]) {
        Ui::text(x + 17, y + 12, "F", 2, true);
      } else if (g_mines.over && g_mines.mine[sq]) {
        Ui::circle(x + MN_CELL / 2, y + MN_CELL / 2, 10, true);  // lose: show mines
      } else {
        Ui::circle(x + MN_CELL / 2, y + MN_CELL / 2, 3, true);  // unrevealed marker
      }
    }
  }
  Ui::textCentered(0, 560, Ui::W, g_mines.msg, 2, true);
  Ui::button(MN_FLAG_X, MN_FLAG_Y, MN_FLAG_W, MN_FLAG_H,
             g_mines.flagMode ? "Flag: ON" : "Flag: OFF", g_mines.flagMode);
  Ui::button(MN_NEW_X, MN_NEW_Y, MN_NEW_W, MN_NEW_H, "New Game");
  Ui::footerHint("Flag mode ON: taps flag/unflag. OFF: taps reveal.");
}

String minesBits(const bool *a) {
  String s;
  for (int i = 0; i < 81; i++) s += a[i] ? '1' : '0';
  return s;
}

}  // namespace

// ------------------------------------------------------ minesweeper API
void minesweeperNewGame() {
  rngSeed(millis());
  minesReset();
  minesweeperSave();
  minesweeperDrawBoard();
  Ui::refresh(true);
}
void minesweeperDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  g_minesTime = timeStr; g_minesBatt = batteryPct; g_minesWifi = wifiConnected;
  minesweeperDrawBoard();
  refreshForMove(g_mines.moves);
}
bool minesweeperTap(int16_t x, int16_t y) {
  if (inRect(x, y, MN_FLAG_X, MN_FLAG_Y, MN_FLAG_W, MN_FLAG_H)) {
    g_mines.flagMode = !g_mines.flagMode;
    g_mines.msg = g_mines.flagMode ? "Flag mode ON - tap cells to flag" : "Reveal mode - tap cells to reveal";
    minesweeperDrawBoard(); Ui::refresh(false);
    return true;
  }
  if (inRect(x, y, MN_NEW_X, MN_NEW_Y, MN_NEW_W, MN_NEW_H)) {
    minesweeperNewGame();
    return true;
  }
  if (g_mines.over) return false;
  if (!inRect(x, y, MN_X, MN_Y, 9 * MN_CELL, 9 * MN_CELL)) return false;
  int sq = ((y - MN_Y) / MN_CELL) * 9 + ((x - MN_X) / MN_CELL);
  if (g_mines.flagMode) {
    if (!g_mines.revealed[sq]) {
      g_mines.flagged[sq] = !g_mines.flagged[sq];
      g_mines.msg = g_mines.flagged[sq] ? "Flagged" : "Flag removed";
    }
    minesweeperSave();
    minesweeperDrawBoard(); Ui::refresh(false);
    return true;
  }
  if (g_mines.flagged[sq] || g_mines.revealed[sq]) return true;
  if (!g_mines.started) minesPlace(sq);  // first tap is never a mine
  g_mines.moves++;
  if (g_mines.mine[sq]) {
    g_mines.revealed[sq] = true;
    g_mines.revealedCount++;
    g_mines.over = true;
    g_mines.won = false;
    g_mines.msg = "Boom! You hit a mine.";
  } else {
    minesReveal(sq);
    if (g_mines.revealedCount == 71) {
      g_mines.over = true;
      g_mines.won = true;
      g_mines.msg = "You win! All safe cells revealed.";
    } else {
      g_mines.msg = "Tap a cell to reveal";
    }
  }
  minesweeperSave();
  minesweeperDrawBoard();
  refreshForMove(g_mines.moves);
  return true;
}
void minesweeperSave() {
  String j = "{\"mine\":\"" + minesBits(g_mines.mine) + "\"";
  j += ",\"rev\":\"" + minesBits(g_mines.revealed) + "\"";
  j += ",\"flg\":\"" + minesBits(g_mines.flagged) + "\"";
  j += ",\"started\":" + String(g_mines.started ? 1 : 0);
  j += ",\"over\":" + String(g_mines.over ? 1 : 0);
  j += ",\"won\":" + String(g_mines.won ? 1 : 0);
  j += ",\"flagMode\":" + String(g_mines.flagMode ? 1 : 0);
  j += ",\"revCount\":" + String(g_mines.revealedCount);
  j += ",\"moves\":" + String(g_mines.moves) + "}";
  Store::saveGame("minesweeper", j);
}
bool minesweeperLoad() {
  String j = Store::loadGame("minesweeper");
  if (j.length() == 0) return false;
  String mine = jsonStr(j, "mine"), rev = jsonStr(j, "rev"), flg = jsonStr(j, "flg");
  if (mine.length() != 81 || rev.length() != 81 || flg.length() != 81) return false;
  minesReset();
  for (int i = 0; i < 81; i++) {
    g_mines.mine[i] = mine[i] == '1';
    g_mines.revealed[i] = rev[i] == '1';
    g_mines.flagged[i] = flg[i] == '1';
  }
  g_mines.started = jsonInt(j, "started", 0) != 0;
  g_mines.over = jsonInt(j, "over", 0) != 0;
  g_mines.won = jsonInt(j, "won", 0) != 0;
  g_mines.flagMode = jsonInt(j, "flagMode", 0) != 0;
  g_mines.revealedCount = (int)jsonInt(j, "revCount", 0);
  g_mines.moves = (int)jsonInt(j, "moves", 0);
  // Recompute adjacency from the mine layout (not stored).
  if (g_mines.started) {
    for (int r = 0; r < 9; r++)
      for (int c = 0; c < 9; c++) {
        int cnt = 0;
        for (int dr = -1; dr <= 1; dr++)
          for (int dc = -1; dc <= 1; dc++) {
            if (dr == 0 && dc == 0) continue;
            int nr = r + dr, nc = c + dc;
            if (nr >= 0 && nr < 9 && nc >= 0 && nc < 9 && g_mines.mine[nr * 9 + nc]) cnt++;
          }
        g_mines.adj[r * 9 + c] = (uint8_t)cnt;
      }
  }
  g_mines.msg = g_mines.won ? "You win! All safe cells revealed."
              : g_mines.over ? "Boom! You hit a mine."
              : "Tap a cell to reveal";
  return true;
}
const char *minesweeperName() { return "Minesweeper"; }
String minesweeperStatus() {
  if (g_mines.won) return "You win!";
  if (g_mines.over) return "Boom! Mine hit.";
  return "Mines: " + String(10 - minesFlagCount());
}

}  // namespace eink
