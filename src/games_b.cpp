// games_b.cpp — Games B: 2048, Blackjack, Trail West, Pixel Pet, Poker.
// Turn-based, tap-only, e-ink friendly. All drawing via Ui:: only.
// Saves via Store::saveGame / Store::loadGame; full refresh every 4th move.

#include "games_b.h"

#include "config.h"
#include "store.h"
#include "types.h"
#include "ui.h"

namespace eink {
namespace {

// ------------------------------------------------------------------ helpers
bool hit(int16_t x, int16_t y, int16_t bx, int16_t by, int16_t bw, int16_t bh) {
  return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Tiny deterministic PRNG (xorshift32), seeded from millis() on first use.
uint32_t gRngState = 0;
static uint32_t rngNext() {
  if (gRngState == 0) {
    gRngState = (uint32_t)millis();
    if (gRngState == 0) gRngState = 0x9E3779B9u;
  }
  uint32_t x = gRngState;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  gRngState = x;
  return x;
}
int rngRange(int n) { return n <= 0 ? 0 : (int)(rngNext() % (uint32_t)n); }

// Full-refresh bookkeeping: returns true on every 4th counted move.
bool fourthMove(uint8_t &moves) {
  moves++;
  return (moves % FULL_REFRESH_EVERY_N_TURNS) == 0;
}

// ------------------------------------------------------------ tiny JSON I/O
// Hand-rolled: no ArduinoJson dependency. Values are flat ints, bools and
// strings, plus int arrays written as [1,2,3].
int jsonInt(const String &j, const char *key, int def) {
  String pat = String("\"") + key + "\":";
  int i = j.indexOf(pat);
  if (i < 0) return def;
  int s = i + pat.length();
  int e = s;
  while (e < (int)j.length() && (isDigit(j[e]) || j[e] == '-')) e++;
  if (e == s) return def;
  return j.substring(s, e).toInt();
}

bool jsonBool(const String &j, const char *key, bool def) {
  String pat = String("\"") + key + "\":";
  int i = j.indexOf(pat);
  if (i < 0) return def;
  return j.substring(i + pat.length(), i + pat.length() + 4) == "true";
}

String jsonStr(const String &j, const char *key, const String &def) {
  String pat = String("\"") + key + "\":\"";
  int i = j.indexOf(pat);
  if (i < 0) return def;
  int s = i + pat.length();
  int e = j.indexOf('"', s);
  if (e < 0) return def;
  return j.substring(s, e);
}

// Parse "[a,b,c]" into out[0..n). Missing entries keep def.
void jsonIntList(const String &j, const char *key, int *out, int n, int def) {
  for (int i = 0; i < n; i++) out[i] = def;
  String pat = String("\"") + key + "\":[";
  int i = j.indexOf(pat);
  if (i < 0) return;
  int s = i + pat.length();
  int e = j.indexOf(']', s);
  if (e < 0) return;
  String body = j.substring(s, e);
  int idx = 0;
  int pos = 0;
  while (idx < n && pos < (int)body.length()) {
    int c = body.indexOf(',', pos);
    String tok = (c < 0) ? body.substring(pos) : body.substring(pos, c);
    tok.trim();
    if (tok.length() > 0) out[idx++] = tok.toInt();
    if (c < 0) break;
    pos = c + 1;
  }
}

String jsonIntListStr(const int *vals, int n) {
  String s = "[";
  for (int i = 0; i < n; i++) {
    if (i) s += ",";
    s += String(vals[i]);
  }
  s += "]";
  return s;
}

String escJson(const String &s) {
  String out;
  for (int i = 0; i < (int)s.length(); i++) {
    char c = s[i];
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += " ";
    else out += c;
  }
  return out;
}

// -------------------------------------------------------------- card helpers
// A card is 0..51: rank = c % 13 (0 = Ace, 1 = 2, ..., 10 = J, 11 = Q, 12 = K),
// suit = c / 13 (0 = S, 1 = H, 2 = D, 3 = C). Displayed as "A-S", "10-H".
const char SUIT_CHARS[4] = {'S', 'H', 'D', 'C'};
String cardStr(int c) {
  if (c < 0 || c > 51) return "??";
  int r = c % 13;
  String s;
  if (r == 0) s = "A";
  else if (r == 10) s = "J";
  else if (r == 11) s = "Q";
  else if (r == 12) s = "K";
  else s = String(r + 1);
  s += "-";
  s += SUIT_CHARS[c / 13];
  return s;
}

// Blackjack / poker rank value: Ace = 11 (soft), face = 10, else face value.
int cardRankValue(int c) {
  int r = c % 13;
  if (r == 0) return 11;
  if (r >= 10) return 10;
  return r + 1;
}

// Best blackjack total for a hand (aces count 11 unless that busts).
int blackjackValue(const int *cards, int n) {
  int total = 0, aces = 0;
  for (int i = 0; i < n; i++) {
    total += cardRankValue(cards[i]);
    if (cards[i] % 13 == 0) aces++;
  }
  while (total > 21 && aces > 0) {
    total -= 10;
    aces--;
  }
  return total;
}

void shuffleDeck(int *deck, int n) {
  for (int i = 0; i < n; i++) deck[i] = i;
  for (int i = n - 1; i > 0; i--) {
    int j = rngRange(i + 1);
    int t = deck[i];
    deck[i] = deck[j];
    deck[j] = t;
  }
}

}  // namespace

// ==================================================================== 2048
// Layout: grid 4x4, cell 102 + 6 gap = 426 wide, x = 57, y = 140.
// Arrow buttons below the grid; New Game at the bottom.
namespace {
const int16_t G2048_GRID_X = 57;
const int16_t G2048_GRID_Y = 140;
const int16_t G2048_CELL = 102;
const int16_t G2048_GAP = 6;

struct State2048 {
  int board[16] = {};
  int score = 0;
  int moves = 0;
  bool won = false;
  bool over = false;
  bool fullRefresh = false;
  bool init = false;
};
State2048 g2048;

void spawn2048() {
  int empty[16], n = 0;
  for (int i = 0; i < 16; i++)
    if (g2048.board[i] == 0) empty[n++] = i;
  if (n == 0) return;
  int cell = empty[rngRange(n)];
  g2048.board[cell] = (rngRange(10) == 0) ? 4 : 2;  // 10% four, else two
}

bool canMove2048() {
  for (int i = 0; i < 16; i++)
    if (g2048.board[i] == 0) return true;
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++) {
      int v = g2048.board[r * 4 + c];
      if (c < 3 && g2048.board[r * 4 + c + 1] == v) return true;
      if (r < 3 && g2048.board[(r + 1) * 4 + c] == v) return true;
    }
  return false;
}

// Slide in one direction. dir: 0 up, 1 down, 2 left, 3 right.
bool slide2048(int dir) {
  bool moved = false;
  for (int line = 0; line < 4; line++) {
    int vals[4], n = 0;
    for (int k = 0; k < 4; k++) {
      int r, c;
      if (dir == 0) { r = k; c = line; }
      else if (dir == 1) { r = 3 - k; c = line; }
      else if (dir == 2) { r = line; c = k; }
      else { r = line; c = 3 - k; }
      int v = g2048.board[r * 4 + c];
      if (v != 0) vals[n++] = v;
    }
    int merged[4] = {0, 0, 0, 0};
    int m = 0;
    for (int i = 0; i < n; i++) {
      if (i + 1 < n && vals[i] == vals[i + 1]) {
        merged[m++] = vals[i] * 2;
        g2048.score += vals[i] * 2;
        if (vals[i] * 2 == 2048) g2048.won = true;
        i++;
      } else {
        merged[m++] = vals[i];
      }
    }
    for (int k = 0; k < 4; k++) {
      int r, c;
      if (dir == 0) { r = k; c = line; }
      else if (dir == 1) { r = 3 - k; c = line; }
      else if (dir == 2) { r = line; c = k; }
      else { r = line; c = 3 - k; }
      if (g2048.board[r * 4 + c] != merged[k]) moved = true;
      g2048.board[r * 4 + c] = merged[k];
    }
  }
  return moved;
}

void afterMove2048() {
  spawn2048();
  if (!canMove2048()) g2048.over = true;
  g2048.moves++;
  g2048.fullRefresh = (g2048.moves % FULL_REFRESH_EVERY_N_TURNS) == 0;
  game2048Save();
}

void ensure2048() {
  if (!g2048.init) {
    if (!game2048Load()) game2048NewGame();
  }
}
}  // namespace

void game2048NewGame() {
  for (int i = 0; i < 16; i++) g2048.board[i] = 0;
  g2048.score = 0;
  g2048.moves = 0;
  g2048.won = false;
  g2048.over = false;
  g2048.fullRefresh = true;
  g2048.init = true;
  spawn2048();
  spawn2048();
  game2048Save();
}

void game2048Draw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensure2048();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("2048");
  Ui::text(20, 96, "Score: " + String(g2048.score), 2, true);
  Ui::text(300, 96, "Moves: " + String(g2048.moves), 2);
  if (g2048.won) Ui::textCentered(0, 122, Ui::W, "You made 2048!", 2, true);
  if (g2048.over) Ui::textCentered(0, 122, Ui::W, "No moves left - Game Over", 2, true);
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      int16_t x = G2048_GRID_X + c * (G2048_CELL + G2048_GAP);
      int16_t y = G2048_GRID_Y + r * (G2048_CELL + G2048_GAP);
      int v = g2048.board[r * 4 + c];
      Ui::rect(x, y, G2048_CELL, G2048_CELL, v != 0);
      if (v != 0) {
        // Filled tiles draw in inverse: label centred in the cell.
        Ui::textCentered(x, y + 36, G2048_CELL, String(v), v >= 1024 ? 2 : 3, true);
      }
    }
  }
  Ui::button(220, 600, 100, 56, "Up");
  Ui::button(110, 668, 100, 56, "Left");
  Ui::button(220, 668, 100, 56, "Down");
  Ui::button(330, 668, 100, 56, "Right");
  Ui::button(170, 760, 200, 56, "New Game");
  Ui::footerHint("Slide tiles, merge to 2048. Tap an arrow to move.");
  bool full = g2048.fullRefresh;
  g2048.fullRefresh = false;
  Ui::refresh(full);
}

bool game2048Tap(int16_t x, int16_t y) {
  ensure2048();
  if (hit(x, y, 170, 760, 200, 56)) {
    game2048NewGame();
    return true;
  }
  if (g2048.over) return false;
  int dir = -1;
  if (hit(x, y, 220, 600, 100, 56)) dir = 0;
  else if (hit(x, y, 220, 668, 100, 56)) dir = 1;
  else if (hit(x, y, 110, 668, 100, 56)) dir = 2;
  else if (hit(x, y, 330, 668, 100, 56)) dir = 3;
  if (dir < 0) return false;
  if (slide2048(dir)) afterMove2048();
  return true;
}

void game2048Save() {
  String j = "{\"score\":" + String(g2048.score) +
             ",\"moves\":" + String(g2048.moves) +
             ",\"won\":" + String(g2048.won ? "true" : "false") +
             ",\"over\":" + String(g2048.over ? "true" : "false") +
             ",\"board\":" + jsonIntListStr(g2048.board, 16) + "}";
  Store::saveGame(game2048Name(), j);
}

bool game2048Load() {
  String j = Store::loadGame(game2048Name());
  if (j.length() == 0) return false;
  jsonIntList(j, "board", g2048.board, 16, 0);
  g2048.score = jsonInt(j, "score", 0);
  g2048.moves = jsonInt(j, "moves", 0);
  g2048.won = jsonBool(j, "won", false);
  g2048.over = jsonBool(j, "over", false);
  g2048.fullRefresh = false;
  g2048.init = true;
  return true;
}

const char *game2048Name() { return "2048"; }

String game2048Status() {
  return "Score " + String(g2048.score) + ", " + String(g2048.moves) + " moves";
}

// =============================================================== Blackjack
// Player vs dealer. Chips start at 100 and persist across rounds.
// Bet in steps of 5. Blackjack pays 3:2. Dealer stands on 17.
namespace {
enum BjPhase { BJ_BET = 0, BJ_PLAY = 1, BJ_DONE = 2 };

struct StateBlackjack {
  int chips = 100;
  int bet = 10;
  int player[11] = {};
  int nPlayer = 0;
  int dealer[11] = {};
  int nDealer = 0;
  int deck[52] = {};
  int deckPos = 0;
  int phase = BJ_BET;
  uint8_t moves = 0;
  bool fullRefresh = false;
  bool init = false;
  String message = "Place your bet, then Deal.";
};
StateBlackjack gBj;

int bjDrawCard(int *hand, int &n) {
  if (gBj.deckPos >= 52 || n >= 11) return -1;
  hand[n++] = gBj.deck[gBj.deckPos++];
  return hand[n - 1];
}

void bjFinishRound() {
  gBj.phase = BJ_DONE;
  gBj.fullRefresh = fourthMove(gBj.moves);
  blackjackSave();
}

void bjDealerPlay() {
  while (blackjackValue(gBj.dealer, gBj.nDealer) < 17) {
    bjDrawCard(gBj.dealer, gBj.nDealer);
  }
  int pv = blackjackValue(gBj.player, gBj.nPlayer);
  int dv = blackjackValue(gBj.dealer, gBj.nDealer);
  if (dv > 21) {
    gBj.chips += gBj.bet;
    gBj.message = "Dealer busts (" + String(dv) + "). You win +" + String(gBj.bet) + "!";
  } else if (dv > pv) {
    gBj.chips -= gBj.bet;
    gBj.message = "Dealer " + String(dv) + " beats your " + String(pv) + ". You lose -" + String(gBj.bet) + ".";
  } else if (dv < pv) {
    gBj.chips += gBj.bet;
    gBj.message = "You " + String(pv) + " beat dealer " + String(dv) + ". You win +" + String(gBj.bet) + "!";
  } else {
    gBj.message = "Push at " + String(pv) + ". Bet returned.";
  }
  if (gBj.chips <= 0) {
    gBj.chips = 100;
    gBj.message += " Out of chips - reset to 100.";
  }
  bjFinishRound();
}

void bjDeal() {
  if (gBj.bet > gBj.chips) gBj.bet = gBj.chips;
  if (gBj.bet < 5) gBj.bet = 5;
  shuffleDeck(gBj.deck, 52);
  gBj.deckPos = 0;
  gBj.nPlayer = 0;
  gBj.nDealer = 0;
  bjDrawCard(gBj.player, gBj.nPlayer);
  bjDrawCard(gBj.dealer, gBj.nDealer);
  bjDrawCard(gBj.player, gBj.nPlayer);
  bjDrawCard(gBj.dealer, gBj.nDealer);
  gBj.phase = BJ_PLAY;
  int pv = blackjackValue(gBj.player, gBj.nPlayer);
  int dv = blackjackValue(gBj.dealer, gBj.nDealer);
  if (pv == 21) {
    if (dv == 21) {
      gBj.message = "Both have blackjack. Push.";
    } else {
      gBj.chips += gBj.bet + gBj.bet / 2;  // blackjack pays 3:2
      gBj.message = "Blackjack! You win +" + String(gBj.bet + gBj.bet / 2) + "!";
    }
    if (gBj.chips <= 0) gBj.chips = 100;
    bjFinishRound();
  } else {
    gBj.message = "Hit, Stand, or Double.";
    gBj.fullRefresh = fourthMove(gBj.moves);
    blackjackSave();
  }
}

void bjDrawHand(int16_t x, int16_t y, const int *cards, int n, bool hideSecond) {
  for (int i = 0; i < n; i++) {
    String label = (hideSecond && i == 1) ? "??" : cardStr(cards[i]);
    Ui::rect(x + i * 84, y, 76, 104);
    Ui::textCentered(x + i * 84, y + 38, 76, label, 2, true);
  }
}

void ensureBj() {
  if (!gBj.init) {
    if (!blackjackLoad()) blackjackNewGame();
  }
}
}  // namespace

void blackjackNewGame() {
  gBj.chips = 100;
  gBj.bet = 10;
  gBj.nPlayer = 0;
  gBj.nDealer = 0;
  gBj.deckPos = 0;
  gBj.phase = BJ_BET;
  gBj.moves = 0;
  gBj.fullRefresh = true;
  gBj.init = true;
  gBj.message = "Place your bet, then Deal.";
  blackjackSave();
}

void blackjackDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensureBj();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Blackjack");
  Ui::text(20, 96, "Chips: " + String(gBj.chips), 2, true);
  Ui::text(300, 96, "Bet: " + String(gBj.bet), 2, true);
  bool hideHole = (gBj.phase == BJ_PLAY);
  Ui::text(20, 140, "Dealer", 2, true);
  bjDrawHand(20, 168, gBj.dealer, gBj.nDealer, hideHole);
  int dv = (gBj.nDealer > 0)
               ? (hideHole ? cardRankValue(gBj.dealer[0]) : blackjackValue(gBj.dealer, gBj.nDealer))
               : 0;
  Ui::text(400, 200, "Total: " + (hideHole ? String(dv) + " + ?" : String(dv)), 2);
  Ui::text(20, 300, "You", 2, true);
  bjDrawHand(20, 328, gBj.player, gBj.nPlayer, false);
  int pv = (gBj.nPlayer > 0) ? blackjackValue(gBj.player, gBj.nPlayer) : 0;
  Ui::text(400, 360, "Total: " + String(pv), 2);
  Ui::textWrapped(20, 470, 500, gBj.message, 2, 30);
  Ui::button(60, 580, 120, 56, "Hit", gBj.phase == BJ_PLAY);
  Ui::button(210, 580, 120, 56, "Stand", gBj.phase == BJ_PLAY);
  Ui::button(360, 580, 120, 56, "Double", gBj.phase == BJ_PLAY);
  Ui::button(60, 656, 120, 56, "Bet -");
  Ui::button(210, 656, 120, 56, "Bet +");
  Ui::button(360, 656, 120, 56, "Deal");
  Ui::button(170, 740, 200, 56, "New Game (100)");
  Ui::footerHint("Dealer stands on 17. Blackjack pays 3:2.");
  bool full = gBj.fullRefresh;
  gBj.fullRefresh = false;
  Ui::refresh(full);
}

bool blackjackTap(int16_t x, int16_t y) {
  ensureBj();
  if (hit(x, y, 170, 740, 200, 56)) {
    blackjackNewGame();
    return true;
  }
  if (hit(x, y, 60, 656, 120, 56) && gBj.phase == BJ_BET) {
    gBj.bet = clampInt(gBj.bet - 5, 5, gBj.chips < 5 ? 5 : gBj.chips);
    blackjackSave();
    return true;
  }
  if (hit(x, y, 210, 656, 120, 56) && gBj.phase == BJ_BET) {
    gBj.bet = clampInt(gBj.bet + 5, 5, gBj.chips < 5 ? 5 : gBj.chips);
    blackjackSave();
    return true;
  }
  if (hit(x, y, 360, 656, 120, 56) && gBj.phase != BJ_PLAY) {
    bjDeal();
    return true;
  }
  if (gBj.phase != BJ_PLAY) return false;
  if (hit(x, y, 60, 580, 120, 56)) {
    bjDrawCard(gBj.player, gBj.nPlayer);
    int pv = blackjackValue(gBj.player, gBj.nPlayer);
    if (pv > 21) {
      gBj.chips -= gBj.bet;
      gBj.message = "Bust (" + String(pv) + "). You lose -" + String(gBj.bet) + ".";
      if (gBj.chips <= 0) {
        gBj.chips = 100;
        gBj.message += " Out of chips - reset to 100.";
      }
      bjFinishRound();
    } else if (pv == 21) {
      gBj.message = "21! Dealer plays...";
      bjDealerPlay();
    } else {
      gBj.message = "Total " + String(pv) + ". Hit or Stand.";
      gBj.fullRefresh = fourthMove(gBj.moves);
      blackjackSave();
    }
    return true;
  }
  if (hit(x, y, 210, 580, 120, 56)) {
    bjDealerPlay();
    return true;
  }
  if (hit(x, y, 360, 580, 120, 56)) {
    if (gBj.chips < gBj.bet * 2) {
      gBj.message = "Not enough chips to Double.";
      blackjackSave();
      return true;
    }
    gBj.bet *= 2;
    bjDrawCard(gBj.player, gBj.nPlayer);
    int pv = blackjackValue(gBj.player, gBj.nPlayer);
    if (pv > 21) {
      gBj.chips -= gBj.bet;
      gBj.message = "Double down bust (" + String(pv) + "). You lose -" + String(gBj.bet) + ".";
      if (gBj.chips <= 0) {
        gBj.chips = 100;
        gBj.message += " Out of chips - reset to 100.";
      }
      bjFinishRound();
    } else {
      bjDealerPlay();
    }
    return true;
  }
  return false;
}

void blackjackSave() {
  String j = "{\"chips\":" + String(gBj.chips) +
             ",\"bet\":" + String(gBj.bet) +
             ",\"phase\":" + String(gBj.phase) +
             ",\"moves\":" + String((int)gBj.moves) +
             ",\"deckPos\":" + String(gBj.deckPos) +
             ",\"player\":" + jsonIntListStr(gBj.player, gBj.nPlayer) +
             ",\"dealer\":" + jsonIntListStr(gBj.dealer, gBj.nDealer) +
             ",\"deck\":" + jsonIntListStr(gBj.deck, 52) +
             ",\"msg\":\"" + escJson(gBj.message) + "\"}";
  Store::saveGame(blackjackName(), j);
}

bool blackjackLoad() {
  String j = Store::loadGame(blackjackName());
  if (j.length() == 0) return false;
  gBj.chips = jsonInt(j, "chips", 100);
  gBj.bet = jsonInt(j, "bet", 10);
  gBj.phase = jsonInt(j, "phase", BJ_BET);
  gBj.moves = (uint8_t)jsonInt(j, "moves", 0);
  gBj.deckPos = jsonInt(j, "deckPos", 0);
  // Hand lengths come from the stored arrays: count entries before ']'.
  // Re-derive by parsing the list lengths via a temp copy.
  int tmp[52];
  jsonIntList(j, "player", tmp, 11, -1);
  gBj.nPlayer = 0;
  for (int i = 0; i < 11 && tmp[i] >= 0; i++) gBj.player[gBj.nPlayer++] = tmp[i];
  jsonIntList(j, "dealer", tmp, 11, -1);
  gBj.nDealer = 0;
  for (int i = 0; i < 11 && tmp[i] >= 0; i++) gBj.dealer[gBj.nDealer++] = tmp[i];
  jsonIntList(j, "deck", gBj.deck, 52, 0);
  gBj.message = jsonStr(j, "msg", "Place your bet, then Deal.");
  if (gBj.phase == BJ_PLAY && gBj.nPlayer == 0) gBj.phase = BJ_BET;
  gBj.fullRefresh = false;
  gBj.init = true;
  return true;
}

const char *blackjackName() { return "Blackjack"; }

String blackjackStatus() {
  return "Chips " + String(gBj.chips) + ", bet " + String(gBj.bet);
}

// ============================================================== Trail West
// Mini Oregon Trail: buy supplies with $400, then travel 2000 miles to
// Oregon. Rivers at 300 / 800 / 1300 / 1700 miles. Random events on the trail.
namespace {
enum TrailPhase { TRAIL_SHOP = 0, TRAIL_TRAVEL = 1, TRAIL_RIVER = 2, TRAIL_WON = 3, TRAIL_LOST = 4 };

const int TRAIL_GOAL_MILES = 2000;
const int TRAIL_RIVERS[4] = {300, 800, 1300, 1700};
const int TRAIL_RIVER_COUNT = 4;

struct StateTrail {
  int money = 400;
  int oxen = 0;
  int food = 0;      // lbs
  int bullets = 0;
  int parts = 0;
  int miles = 0;
  int health = 100;
  int day = 0;       // days since Mar 1, 1848
  int phase = TRAIL_SHOP;
  int nextRiver = 0;
  int riverDepth = 0;  // feet, while at a river
  int cartOxen = 0;
  int cartFood = 0;    // units of 50 lbs
  int cartBullets = 0; // units of 10
  int cartParts = 0;
  uint8_t moves = 0;
  bool fullRefresh = false;
  bool init = false;
  String message = "Buy supplies for the trail west.";
};
StateTrail gTrail;

int trailCartCost() {
  return gTrail.cartOxen * 40 + gTrail.cartFood * 10 + gTrail.cartBullets * 2 +
         gTrail.cartParts * 10;
}

String trailDateStr() {
  // Mar 1, 1848 + day offset; 1848 is a leap year but Feb is never reached.
  static const int MONTH_LEN[8] = {31, 30, 31, 30, 31, 31, 30, 31};
  static const char *MONTH_NAME[8] = {"Mar", "Apr", "May", "Jun",
                                      "Jul", "Aug", "Sep", "Oct"};
  int d = gTrail.day;
  int m = 0;
  while (m < 7 && d >= MONTH_LEN[m]) {
    d -= MONTH_LEN[m];
    m++;
  }
  return String(MONTH_NAME[m]) + " " + String(d + 1) + ", 1848";
}

void trailCheckEnd() {
  if (gTrail.miles >= TRAIL_GOAL_MILES) {
    gTrail.phase = TRAIL_WON;
    gTrail.message = "You made it to Oregon! The Willamette Valley at last.";
    return;
  }
  if (gTrail.health <= 0) {
    gTrail.health = 0;
    gTrail.phase = TRAIL_LOST;
    gTrail.message = "Your party has died on the trail. The journey ends here.";
    return;
  }
  if (gTrail.food <= 0 && gTrail.money < 10) {
    gTrail.phase = TRAIL_LOST;
    gTrail.message = "Out of food and out of money. The journey ends here.";
  }
}

void trailEvent() {
  int roll = rngRange(100);
  if (roll < 55) return;  // most days are uneventful
  int kind = rngRange(5);
  if (kind == 0) {
    gTrail.health = clampInt(gTrail.health - 15, 0, 100);
    gTrail.message = "Fever strikes the party. Health -15.";
  } else if (kind == 1) {
    if (gTrail.parts > 0) {
      gTrail.parts--;
      gTrail.message = "A wagon wheel breaks. You use a spare part to fix it.";
    } else {
      gTrail.health = clampInt(gTrail.health - 15, 0, 100);
      gTrail.message = "A wagon wheel breaks and you have no spare part. Health -15.";
    }
  } else if (kind == 2) {
    gTrail.food = clampInt(gTrail.food - 20, 0, 10000);
    gTrail.message = "A storm soaks the supplies. Food -20 lbs.";
  } else if (kind == 3) {
    if (gTrail.oxen > 2) {
      gTrail.oxen--;
      gTrail.message = "An ox wanders off in the night. Oxen -1.";
    } else {
      gTrail.health = clampInt(gTrail.health - 10, 0, 100);
      gTrail.message = "An ox goes lame. You walk beside the wagon. Health -10.";
    }
  } else {
    gTrail.food += 30;
    gTrail.message = "You find wild berries and game. Food +30 lbs.";
  }
}

void trailAfterAction() {
  trailCheckEnd();
  gTrail.fullRefresh = fourthMove(gTrail.moves);
  trailWestSave();
}

void ensureTrail() {
  if (!gTrail.init) {
    if (!trailWestLoad()) trailWestNewGame();
  }
}
}  // namespace

void trailWestNewGame() {
  gTrail.money = 400;
  gTrail.oxen = 0;
  gTrail.food = 0;
  gTrail.bullets = 0;
  gTrail.parts = 0;
  gTrail.miles = 0;
  gTrail.health = 100;
  gTrail.day = 0;
  gTrail.phase = TRAIL_SHOP;
  gTrail.nextRiver = 0;
  gTrail.riverDepth = 0;
  gTrail.cartOxen = 0;
  gTrail.cartFood = 0;
  gTrail.cartBullets = 0;
  gTrail.cartParts = 0;
  gTrail.moves = 0;
  gTrail.fullRefresh = true;
  gTrail.init = true;
  gTrail.message = "Buy supplies for the trail west.";
  trailWestSave();
}

void trailWestDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensureTrail();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Trail West");
  Ui::text(20, 96, "Miles: " + String(gTrail.miles) + " / " + String(TRAIL_GOAL_MILES), 2, true);
  Ui::text(300, 96, trailDateStr(), 2);
  Ui::text(20, 130, "Food: " + String(gTrail.food) + " lbs", 2);
  Ui::text(300, 130, "Health: " + String(gTrail.health), 2);
  Ui::text(20, 164, "Money: $" + String(gTrail.money), 2);
  Ui::text(300, 164, "Oxen: " + String(gTrail.oxen) + "  Bullets: " + String(gTrail.bullets) + "  Parts: " + String(gTrail.parts), 2);
  Ui::progressBar(20, 200, 500, 18, (float)gTrail.miles / TRAIL_GOAL_MILES);
  int msgLines = Ui::textWrapped(20, 236, 500, gTrail.message, 2, 30);
  (void)msgLines;

  if (gTrail.phase == TRAIL_SHOP) {
    int16_t y = 360;
    Ui::text(20, y, "Outfitting - $400 to spend", 2, true);
    // Rows: label, [-] count [+]. Prices: ox $40, food 50 lbs $10,
    // bullets x10 $2, spare part $10.
    struct ShopRow { const char *label; int *cart; int16_t ry; };
    // Drawn manually so tap zones match exactly.
    Ui::text(20, 410, "Oxen $40 ea", 2);
    Ui::button(260, 400, 60, 44, "-");
    Ui::textCentered(320, 410, 60, String(gTrail.cartOxen), 2, true);
    Ui::button(380, 400, 60, 44, "+");
    Ui::text(20, 470, "Food 50 lbs $10", 2);
    Ui::button(260, 460, 60, 44, "-");
    Ui::textCentered(320, 470, 60, String(gTrail.cartFood), 2, true);
    Ui::button(380, 460, 60, 44, "+");
    Ui::text(20, 530, "Bullets x10 $2", 2);
    Ui::button(260, 520, 60, 44, "-");
    Ui::textCentered(320, 530, 60, String(gTrail.cartBullets), 2, true);
    Ui::button(380, 520, 60, 44, "+");
    Ui::text(20, 590, "Spare parts $10", 2);
    Ui::button(260, 580, 60, 44, "-");
    Ui::textCentered(320, 590, 60, String(gTrail.cartParts), 2, true);
    Ui::button(380, 580, 60, 44, "+");
    Ui::text(20, 650, "Cart total: $" + String(trailCartCost()) + "  (you have $" + String(gTrail.money) + ")", 2, true);
    Ui::button(60, 700, 200, 56, "Buy");
    Ui::button(280, 700, 200, 56, "Start Journey");
    Ui::footerHint("Need at least 2 oxen and food to start.");
  } else if (gTrail.phase == TRAIL_RIVER) {
    Ui::text(20, 360, "River crossing!", 3, true);
    Ui::textWrapped(20, 410, 500, "The river is " + String(gTrail.riverDepth) + " feet deep. Ford it, caulk the wagon and float across, or wait a day for the water to drop.", 2, 30);
    Ui::button(60, 560, 200, 56, "Ford");
    Ui::button(280, 560, 200, 56, "Caulk & Float");
    Ui::button(170, 640, 200, 56, "Wait a Day");
    Ui::footerHint("Deep water is risky. Waiting lowers the river.");
  } else if (gTrail.phase == TRAIL_WON || gTrail.phase == TRAIL_LOST) {
    Ui::textCentered(0, 420, Ui::W, gTrail.phase == TRAIL_WON ? "You reached Oregon!" : "Journey over.", 3, true);
    Ui::button(170, 560, 200, 56, "New Journey");
  } else {
    Ui::button(60, 560, 200, 56, "Travel");
    Ui::button(280, 560, 200, 56, "Hunt");
    Ui::button(60, 640, 200, 56, "Rest");
    Ui::button(280, 640, 200, 56, "New Journey");
    Ui::footerHint("Travel eats food. Hunt needs a bullet. Rest restores health.");
  }
  bool full = gTrail.fullRefresh;
  gTrail.fullRefresh = false;
  Ui::refresh(full);
}

bool trailWestTap(int16_t x, int16_t y) {
  ensureTrail();
  if (gTrail.phase == TRAIL_SHOP) {
    // +/- rows: oxen y400, food y460, bullets y520, parts y580; - at x260, + at x380.
    int *carts[4] = {&gTrail.cartOxen, &gTrail.cartFood, &gTrail.cartBullets, &gTrail.cartParts};
    int16_t rows[4] = {400, 460, 520, 580};
    for (int i = 0; i < 4; i++) {
      if (hit(x, y, 260, rows[i], 60, 44)) {
        *carts[i] = clampInt(*carts[i] - 1, 0, 99);
        trailWestSave();
        return true;
      }
      if (hit(x, y, 380, rows[i], 60, 44)) {
        *carts[i] = clampInt(*carts[i] + 1, 0, 99);
        trailWestSave();
        return true;
      }
    }
    if (hit(x, y, 60, 700, 200, 56)) {
      int cost = trailCartCost();
      if (cost == 0) {
        gTrail.message = "Your cart is empty.";
      } else if (cost > gTrail.money) {
        gTrail.message = "Not enough money for that cart ($" + String(cost) + ").";
      } else {
        gTrail.money -= cost;
        gTrail.oxen += gTrail.cartOxen;
        gTrail.food += gTrail.cartFood * 50;
        gTrail.bullets += gTrail.cartBullets * 10;
        gTrail.parts += gTrail.cartParts;
        gTrail.cartOxen = gTrail.cartFood = gTrail.cartBullets = gTrail.cartParts = 0;
        gTrail.message = "Supplies bought. Ready when you are.";
      }
      trailWestSave();
      return true;
    }
    if (hit(x, y, 280, 700, 200, 56)) {
      if (gTrail.oxen < 2) {
        gTrail.message = "You need at least 2 oxen to pull the wagon.";
      } else if (gTrail.food < 50) {
        gTrail.message = "Buy at least 50 lbs of food first.";
      } else {
        gTrail.phase = TRAIL_TRAVEL;
        gTrail.message = "You set out from Independence, Missouri. Oregon is 2000 miles away.";
        gTrail.fullRefresh = fourthMove(gTrail.moves);
      }
      trailWestSave();
      return true;
    }
    return false;
  }

  if (gTrail.phase == TRAIL_RIVER) {
    if (hit(x, y, 60, 560, 200, 56)) {  // Ford
      if (gTrail.riverDepth <= 3 || rngRange(100) < 50) {
        gTrail.miles += 10;
        gTrail.nextRiver++;
        gTrail.phase = TRAIL_TRAVEL;
        gTrail.message = "You ford the river safely and press on.";
      } else {
        gTrail.food = clampInt(gTrail.food - 30, 0, 10000);
        gTrail.health = clampInt(gTrail.health - 10, 0, 100);
        gTrail.miles += 10;
        gTrail.nextRiver++;
        gTrail.phase = TRAIL_TRAVEL;
        gTrail.message = "The current swamps the wagon! Food -30, Health -10, but you cross.";
      }
      trailAfterAction();
      return true;
    }
    if (hit(x, y, 280, 560, 200, 56)) {  // Caulk & float
      if (rngRange(100) < 80) {
        gTrail.miles += 10;
        gTrail.nextRiver++;
        gTrail.phase = TRAIL_TRAVEL;
        gTrail.message = "You caulk the wagon and float across safely.";
      } else {
        gTrail.food = clampInt(gTrail.food - 20, 0, 10000);
        gTrail.miles += 10;
        gTrail.nextRiver++;
        gTrail.phase = TRAIL_TRAVEL;
        gTrail.message = "The wagon leaks mid-river. Food -20, but you make it across.";
      }
      trailAfterAction();
      return true;
    }
    if (hit(x, y, 170, 640, 200, 56)) {  // Wait a day
      gTrail.day += 1;
      gTrail.food = clampInt(gTrail.food - 10, 0, 10000);
      gTrail.riverDepth = clampInt(gTrail.riverDepth - 1, 1, 5);
      gTrail.message = "You wait a day. The river drops to " + String(gTrail.riverDepth) + " feet. Food -10.";
      trailAfterAction();
      return true;
    }
    return false;
  }

  if (gTrail.phase == TRAIL_WON || gTrail.phase == TRAIL_LOST) {
    if (hit(x, y, 170, 560, 200, 56)) {
      trailWestNewGame();
      return true;
    }
    return false;
  }

  // TRAIL_TRAVEL
  if (hit(x, y, 60, 560, 200, 56)) {  // Travel
    if (gTrail.oxen < 2) {
      gTrail.message = "You have fewer than 2 oxen left. You cannot move the wagon.";
      trailWestSave();
      return true;
    }
    int miles = 80 + rngRange(61);
    gTrail.miles += miles;
    gTrail.day += 4 + rngRange(3);
    gTrail.food = clampInt(gTrail.food - (15 + rngRange(11)), 0, 10000);
    gTrail.health = clampInt(gTrail.health + (rngRange(5) - 2), 0, 100);
    gTrail.message = "You travel " + String(miles) + " miles.";
    trailEvent();
    if (gTrail.phase == TRAIL_TRAVEL && gTrail.nextRiver < TRAIL_RIVER_COUNT &&
        gTrail.miles >= TRAIL_RIVERS[gTrail.nextRiver]) {
      gTrail.phase = TRAIL_RIVER;
      gTrail.riverDepth = 1 + rngRange(5);
      gTrail.message += " A river blocks the trail!";
    }
    trailAfterAction();
    return true;
  }
  if (hit(x, y, 280, 560, 200, 56)) {  // Hunt
    if (gTrail.bullets <= 0) {
      gTrail.message = "No bullets left. You cannot hunt.";
    } else {
      gTrail.bullets--;
      int gained = 40 + rngRange(41);
      gTrail.food += gained;
      gTrail.day += 1;
      gTrail.message = "You hunt and bring back " + String(gained) + " lbs of meat.";
    }
    trailAfterAction();
    return true;
  }
  if (hit(x, y, 60, 640, 200, 56)) {  // Rest
    gTrail.health = clampInt(gTrail.health + 12, 0, 100);
    gTrail.food = clampInt(gTrail.food - 10, 0, 10000);
    gTrail.day += 1;
    gTrail.message = "You rest a day. Health +12, Food -10.";
    trailAfterAction();
    return true;
  }
  if (hit(x, y, 280, 640, 200, 56)) {  // New Journey
    trailWestNewGame();
    return true;
  }
  return false;
}

void trailWestSave() {
  String j = "{\"money\":" + String(gTrail.money) +
             ",\"oxen\":" + String(gTrail.oxen) +
             ",\"food\":" + String(gTrail.food) +
             ",\"bullets\":" + String(gTrail.bullets) +
             ",\"parts\":" + String(gTrail.parts) +
             ",\"miles\":" + String(gTrail.miles) +
             ",\"health\":" + String(gTrail.health) +
             ",\"day\":" + String(gTrail.day) +
             ",\"phase\":" + String(gTrail.phase) +
             ",\"nextRiver\":" + String(gTrail.nextRiver) +
             ",\"riverDepth\":" + String(gTrail.riverDepth) +
             ",\"cartOxen\":" + String(gTrail.cartOxen) +
             ",\"cartFood\":" + String(gTrail.cartFood) +
             ",\"cartBullets\":" + String(gTrail.cartBullets) +
             ",\"cartParts\":" + String(gTrail.cartParts) +
             ",\"moves\":" + String((int)gTrail.moves) +
             ",\"msg\":\"" + escJson(gTrail.message) + "\"}";
  Store::saveGame(trailWestName(), j);
}

bool trailWestLoad() {
  String j = Store::loadGame(trailWestName());
  if (j.length() == 0) return false;
  gTrail.money = jsonInt(j, "money", 400);
  gTrail.oxen = jsonInt(j, "oxen", 0);
  gTrail.food = jsonInt(j, "food", 0);
  gTrail.bullets = jsonInt(j, "bullets", 0);
  gTrail.parts = jsonInt(j, "parts", 0);
  gTrail.miles = jsonInt(j, "miles", 0);
  gTrail.health = jsonInt(j, "health", 100);
  gTrail.day = jsonInt(j, "day", 0);
  gTrail.phase = jsonInt(j, "phase", TRAIL_SHOP);
  gTrail.nextRiver = jsonInt(j, "nextRiver", 0);
  gTrail.riverDepth = jsonInt(j, "riverDepth", 0);
  gTrail.cartOxen = jsonInt(j, "cartOxen", 0);
  gTrail.cartFood = jsonInt(j, "cartFood", 0);
  gTrail.cartBullets = jsonInt(j, "cartBullets", 0);
  gTrail.cartParts = jsonInt(j, "cartParts", 0);
  gTrail.moves = (uint8_t)jsonInt(j, "moves", 0);
  gTrail.message = jsonStr(j, "msg", "Buy supplies for the trail west.");
  gTrail.fullRefresh = false;
  gTrail.init = true;
  return true;
}

const char *trailWestName() { return "Trail West"; }

String trailWestStatus() {
  return String(gTrail.miles) + " / 2000 mi, food " + String(gTrail.food) +
         " lbs, health " + String(gTrail.health);
}

// =============================================================== Pixel Pet
// Tamagotchi-style pet. Hunger is a need level: 0 = full, 100 = starving
// (Feed lowers it). Happiness / Health / Energy are 0-100, higher is
// better, and drift down over time via pixelPetTick(elapsedMinutes).
// Stage: 0 baby (day 0-2), 1 child (day 3-6), 2 adult (day 7+).
namespace {
const uint32_t PET_FEED_COOLDOWN_MIN = 10;

struct StatePet {
  int hunger = 30;      // 0 full .. 100 starving
  int happiness = 80;
  int health = 90;
  int energy = 80;
  uint32_t totalMinutes = 0;
  uint32_t lastFeedMinute = 0;
  bool sleeping = false;
  bool init = false;
  uint8_t moves = 0;
  bool fullRefresh = false;
  String message = "A tiny egg hatches... meet your pet!";
  String name = "Pip";
};
StatePet gPet;

int petAgeDays() { return (int)(gPet.totalMinutes / 1440); }
int petStage() {
  int d = petAgeDays();
  return d >= 7 ? 2 : (d >= 3 ? 1 : 0);
}
const char *petStageName() {
  int s = petStage();
  return s == 2 ? "Adult" : (s == 1 ? "Child" : "Baby");
}
bool petSick() { return gPet.health <= 0; }

void petDrawCreature(int16_t cx, int16_t cy, int scale) {
  // Pixel blob built from rects: body, ears, feet, eyes, mouth.
  int w = 46 * scale;
  int h = 36 * scale;
  int16_t x0 = cx - w / 2;
  int16_t y0 = cy - h / 2;
  // Ears
  Ui::rect(x0 + 6 * scale, y0 - 8 * scale, 10 * scale, 10 * scale, true);
  Ui::rect(x0 + w - 16 * scale, y0 - 8 * scale, 10 * scale, 10 * scale, true);
  // Body is an OUTLINE (not filled) so the black eyes and mouth drawn
  // inside it stay visible on the white interior. Ears/feet are solid.
  Ui::rect(x0, y0, w, h, false);
  Ui::rect(x0 + 4 * scale, y0 - 4 * scale, w - 8 * scale, h + 8 * scale, false);
  // Feet
  Ui::rect(x0 + 6 * scale, y0 + h + 2 * scale, 12 * scale, 6 * scale, true);
  Ui::rect(x0 + w - 18 * scale, y0 + h + 2 * scale, 12 * scale, 6 * scale, true);
  if (gPet.sleeping) {
    // Closed eyes: horizontal lines.
    Ui::text(cx - 30 * scale, cy - 26 * scale, "Z z z", 2, true);
    Ui::rect(cx - 22 * scale, cy - 6 * scale, 12 * scale, 3 * scale);
    Ui::rect(cx + 10 * scale, cy - 6 * scale, 12 * scale, 3 * scale);
  } else if (petSick()) {
    // X eyes
    Ui::line(cx - 22 * scale, cy - 12 * scale, cx - 10 * scale, cy);
    Ui::line(cx - 10 * scale, cy - 12 * scale, cx - 22 * scale, cy);
    Ui::line(cx + 10 * scale, cy - 12 * scale, cx + 22 * scale, cy);
    Ui::line(cx + 22 * scale, cy - 12 * scale, cx + 10 * scale, cy);
  } else {
    // Open eyes
    Ui::rect(cx - 22 * scale, cy - 12 * scale, 10 * scale, 12 * scale, true);
    Ui::rect(cx + 12 * scale, cy - 12 * scale, 10 * scale, 12 * scale, true);
  }
  // Mouth: baby = small line, child = smile arc (two lines), adult = big smile.
  int stage = petStage();
  if (stage == 0) {
    Ui::rect(cx - 4 * scale, cy + 10 * scale, 8 * scale, 3 * scale);
  } else if (stage == 1) {
    Ui::line(cx - 10 * scale, cy + 8 * scale, cx, cy + 14 * scale);
    Ui::line(cx, cy + 14 * scale, cx + 10 * scale, cy + 8 * scale);
  } else {
    Ui::line(cx - 14 * scale, cy + 6 * scale, cx - 4 * scale, cy + 14 * scale);
    Ui::line(cx - 4 * scale, cy + 14 * scale, cx + 6 * scale, cy + 14 * scale);
    Ui::line(cx + 6 * scale, cy + 14 * scale, cx + 14 * scale, cy + 6 * scale);
  }
}

void petStatRow(int16_t y, const char *label, int value) {
  Ui::text(20, y, label, 2, true);
  // Hunger bar shows the hunger level itself (full bar = starving);
  // the other bars show the stat level (full bar = good).
  Ui::progressBar(170, y, 250, 20, clampInt(value, 0, 100) / 100.0f);
  Ui::text(440, y, String(value), 2);
}

void ensurePet() {
  if (!gPet.init) {
    if (!pixelPetLoad()) pixelPetNewGame();
  }
}
}  // namespace

void pixelPetNewGame() {
  gPet.hunger = 30;
  gPet.happiness = 80;
  gPet.health = 90;
  gPet.energy = 80;
  gPet.totalMinutes = 0;
  gPet.lastFeedMinute = 0;
  gPet.sleeping = false;
  gPet.moves = 0;
  gPet.fullRefresh = true;
  gPet.init = true;
  gPet.message = "A tiny egg hatches... meet your pet!";
  gPet.name = "Pip";
  pixelPetSave();
}

void pixelPetDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensurePet();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Pixel Pet");
  Ui::textCentered(0, 96, Ui::W, gPet.name + " - " + String(petStageName()) + ", Day " + String(petAgeDays()), 2, true);
  int scale = petStage() + 1;  // baby 1, child 2, adult 3
  petDrawCreature(270, 250, scale);
  if (gPet.sleeping) Ui::textCentered(0, 330, Ui::W, "Zzz... sleeping", 2, true);
  if (petSick()) Ui::textCentered(0, 330, Ui::W, "Sick - Clean + Rest!", 2, true);
  petStatRow(400, "Hunger", gPet.hunger);
  petStatRow(440, "Happy", gPet.happiness);
  petStatRow(480, "Health", gPet.health);
  petStatRow(520, "Energy", gPet.energy);
  Ui::text(20, 560, "Hunger 0 = full, 100 = starving.", 1);
  Ui::textWrapped(20, 600, 500, gPet.message, 2, 30);
  Ui::button(60, 700, 200, 56, "Feed");
  Ui::button(280, 700, 200, 56, "Play");
  Ui::button(60, 776, 200, 56, "Clean");
  Ui::button(280, 776, 200, 56, gPet.sleeping ? "Wake Up" : "Sleep");
  Ui::footerHint("Stats drift down over time. Check in often!");
  bool full = gPet.fullRefresh;
  gPet.fullRefresh = false;
  Ui::refresh(full);
}

bool pixelPetTap(int16_t x, int16_t y) {
  ensurePet();
  if (hit(x, y, 60, 700, 200, 56)) {  // Feed
    if (gPet.sleeping) {
      gPet.message = "Shh... your pet is asleep.";
    } else if (gPet.totalMinutes - gPet.lastFeedMinute < PET_FEED_COOLDOWN_MIN &&
               gPet.totalMinutes >= gPet.lastFeedMinute) {
      gPet.message = "Not hungry yet - wait a little before feeding again.";
    } else {
      gPet.lastFeedMinute = gPet.totalMinutes;
      gPet.hunger = clampInt(gPet.hunger - 20, 0, 100);
      gPet.happiness = clampInt(gPet.happiness + 5, 0, 100);
      gPet.message = "Nom nom! Hunger -20.";
      gPet.fullRefresh = fourthMove(gPet.moves);
    }
    pixelPetSave();
    return true;
  }
  if (hit(x, y, 280, 700, 200, 56)) {  // Play
    if (gPet.sleeping) {
      gPet.message = "Shh... your pet is asleep.";
    } else if (gPet.energy <= 0) {
      gPet.message = "Too tired to play. Let your pet sleep.";
    } else {
      gPet.happiness = clampInt(gPet.happiness + 15, 0, 100);
      gPet.energy = clampInt(gPet.energy - 10, 0, 100);
      gPet.hunger = clampInt(gPet.hunger + 5, 0, 100);
      gPet.message = "You play together! Happiness +15, Energy -10.";
      gPet.fullRefresh = fourthMove(gPet.moves);
    }
    pixelPetSave();
    return true;
  }
  if (hit(x, y, 60, 776, 200, 56)) {  // Clean
    gPet.health = clampInt(gPet.health + 10, 0, 100);
    gPet.happiness = clampInt(gPet.happiness + 5, 0, 100);
    gPet.message = "Squeaky clean! Health +10.";
    gPet.fullRefresh = fourthMove(gPet.moves);
    pixelPetSave();
    return true;
  }
  if (hit(x, y, 280, 776, 200, 56)) {  // Sleep / Wake
    gPet.sleeping = !gPet.sleeping;
    gPet.message = gPet.sleeping ? "Your pet curls up and falls asleep. Zzz..."
                                 : "Your pet wakes up, stretched and ready!";
    gPet.fullRefresh = fourthMove(gPet.moves);
    pixelPetSave();
    return true;
  }
  return false;
}

void pixelPetTick(uint32_t elapsedMinutes) {
  ensurePet();
  if (elapsedMinutes == 0) return;
  uint32_t m = elapsedMinutes;
  gPet.totalMinutes += m;
  if (gPet.sleeping) {
    gPet.energy = clampInt(gPet.energy + (int)(2 * m), 0, 100);
    gPet.hunger = clampInt(gPet.hunger + (int)(m / 2), 0, 100);
    gPet.happiness = clampInt(gPet.happiness - (int)(m / 4), 0, 100);
    if (gPet.hunger < 80) gPet.health = clampInt(gPet.health + (int)(m / 4), 0, 100);
  } else {
    gPet.hunger = clampInt(gPet.hunger + (int)m, 0, 100);
    gPet.happiness = clampInt(gPet.happiness - (int)(m / 2), 0, 100);
    gPet.energy = clampInt(gPet.energy - (int)(m / 2), 0, 100);
  }
  // Health consequences of neglect (awake or asleep).
  if (gPet.hunger >= 90) gPet.health = clampInt(gPet.health - (int)m, 0, 100);
  if (gPet.happiness <= 0) gPet.health = clampInt(gPet.health - (int)(m / 2), 0, 100);
  if (gPet.energy <= 0 && !gPet.sleeping) gPet.health = clampInt(gPet.health - (int)(m / 2), 0, 100);
  if (!gPet.sleeping && gPet.hunger < 50 && gPet.happiness > 30 && gPet.health > 0)
    gPet.health = clampInt(gPet.health + (int)(m / 4), 0, 100);
  if (petSick()) gPet.message = "Your pet is sick! Clean it and let it rest.";
  pixelPetSave();
}

void pixelPetSave() {
  String j = "{\"hunger\":" + String(gPet.hunger) +
             ",\"happiness\":" + String(gPet.happiness) +
             ",\"health\":" + String(gPet.health) +
             ",\"energy\":" + String(gPet.energy) +
             ",\"totalMinutes\":" + String((unsigned long)gPet.totalMinutes) +
             ",\"lastFeedMinute\":" + String((unsigned long)gPet.lastFeedMinute) +
             ",\"sleeping\":" + String(gPet.sleeping ? "true" : "false") +
             ",\"moves\":" + String((int)gPet.moves) +
             ",\"msg\":\"" + escJson(gPet.message) + "\"}";
  Store::saveGame(pixelPetName(), j);
}

bool pixelPetLoad() {
  String j = Store::loadGame(pixelPetName());
  if (j.length() == 0) return false;
  gPet.hunger = jsonInt(j, "hunger", 30);
  gPet.happiness = jsonInt(j, "happiness", 80);
  gPet.health = jsonInt(j, "health", 90);
  gPet.energy = jsonInt(j, "energy", 80);
  gPet.totalMinutes = (uint32_t)jsonInt(j, "totalMinutes", 0);
  gPet.lastFeedMinute = (uint32_t)jsonInt(j, "lastFeedMinute", 0);
  gPet.sleeping = jsonBool(j, "sleeping", false);
  gPet.moves = (uint8_t)jsonInt(j, "moves", 0);
  gPet.message = jsonStr(j, "msg", "A tiny egg hatches... meet your pet!");
  gPet.fullRefresh = false;
  gPet.init = true;
  return true;
}

const char *pixelPetName() { return "Pixel Pet"; }

String pixelPetStatus() {
  return gPet.name + ", day " + String(petAgeDays()) + " (" + String(petStageName()) +
         "), happy " + String(gPet.happiness) + ", health " + String(gPet.health);
}

// ==================================================================== Poker
// Texas Hold'em vs 1 computer opponent. Blinds 5/10, 1000 chips each.
// Streets: 0 pre-flop, 1 flop, 2 turn, 3 river, 4 showdown.
// Simplified betting: the player acts, the CPU responds; when bets are
// matched the next street is dealt. CPU may raise, sending action back.
namespace {
const char *POKER_HAND_NAMES[9] = {
    "High Card", "Pair", "Two Pair", "Three of a Kind", "Straight",
    "Flush", "Full House", "Four of a Kind", "Straight Flush"};

// Score one 5-card hand: category in bits 20+, then tiebreak ranks
// (4 bits each, best first). Higher score wins.
uint32_t eval5(const int *cards) {
  int rank[5], suit[5];
  int cnt[15] = {0};
  for (int i = 0; i < 5; i++) {
    int r = cards[i] % 13;
    rank[i] = (r == 0) ? 14 : r + 1;  // Ace = 14
    suit[i] = cards[i] / 13;
    cnt[rank[i]]++;
  }
  bool flush = true;
  for (int i = 1; i < 5; i++)
    if (suit[i] != suit[0]) flush = false;
  // Distinct ranks, descending.
  int distinct[5], nd = 0;
  for (int r = 14; r >= 2; r--)
    if (cnt[r] > 0) distinct[nd++] = r;
  int straightHigh = 0;
  if (nd == 5) {
    if (distinct[0] - distinct[4] == 4) straightHigh = distinct[0];
    // Wheel: A-2-3-4-5.
    else if (distinct[0] == 14 && distinct[1] == 5 && distinct[4] == 2) straightHigh = 5;
  }
  int fours = 0, trips = 0, pairs = 0;
  for (int r = 14; r >= 2; r--) {
    if (cnt[r] == 4) fours = r;
    else if (cnt[r] == 3) trips = r;
    else if (cnt[r] == 2) pairs++;
  }
  int cat = 0;
  if (straightHigh && flush) cat = 8;
  else if (fours) cat = 7;
  else if (trips && pairs) cat = 6;
  else if (flush) cat = 5;
  else if (straightHigh) cat = 4;
  else if (trips) cat = 3;
  else if (pairs == 2) cat = 2;
  else if (pairs == 1) cat = 1;
  else cat = 0;
  // Tiebreak ranks: groups by (count desc, rank desc), expanded.
  int tb[5] = {0, 0, 0, 0, 0};
  if (cat == 8 || cat == 4) {
    tb[0] = straightHigh;
  } else {
    int n = 0;
    for (int c = 4; c >= 1; c--) {
      for (int r = 14; r >= 2; r--) {
        if (cnt[r] == c) {
          for (int k = 0; k < c && n < 5; k++) tb[n++] = r;
        }
      }
    }
  }
  uint32_t score = ((uint32_t)cat << 20);
  score |= ((uint32_t)tb[0] << 16) | ((uint32_t)tb[1] << 12) |
           ((uint32_t)tb[2] << 8) | ((uint32_t)tb[3] << 4) | (uint32_t)tb[4];
  return score;
}

// Best 5-of-7 score.
uint32_t eval7(const int *cards7) {
  uint32_t best = 0;
  int five[5];
  for (int a = 0; a < 3; a++)
    for (int b = a + 1; b < 4; b++)
      for (int c = b + 1; c < 5; c++)
        for (int d = c + 1; d < 6; d++)
          for (int e = d + 1; e < 7; e++) {
            five[0] = cards7[a];
            five[1] = cards7[b];
            five[2] = cards7[c];
            five[3] = cards7[d];
            five[4] = cards7[e];
            uint32_t s = eval5(five);
            if (s > best) best = s;
          }
  return best;
}

struct StatePoker {
  int pChips = 1000;
  int cChips = 1000;
  int pot = 0;
  int pBet = 0;   // this street's bet by the player
  int cBet = 0;   // this street's bet by the CPU
  int toCall = 0; // what the player must add to call
  int betSize = 10;
  int street = 0; // 0 pre-flop, 1 flop, 2 turn, 3 river, 4 showdown
  int deck[52] = {};
  int deckPos = 0;
  int pCards[2] = {0, 0};
  int cCards[2] = {0, 0};
  int comm[5] = {0, 0, 0, 0, 0};
  int nComm = 0;
  bool handOver = false;
  int winner = 0;  // 0 none, 1 player, 2 CPU, 3 split
  uint8_t moves = 0;
  bool fullRefresh = false;
  bool init = false;
  String message = "Blinds 5/10. Tap Deal to start.";
  String pHandName = "";
  String cHandName = "";
};
StatePoker gPoker;

void pokerShowdown() {
  int p7[7], c7[7];
  for (int i = 0; i < 2; i++) {
    p7[i] = gPoker.pCards[i];
    c7[i] = gPoker.cCards[i];
  }
  for (int i = 0; i < gPoker.nComm; i++) {
    p7[2 + i] = gPoker.comm[i];
    c7[2 + i] = gPoker.comm[i];
  }
  uint32_t ps = eval7(p7);
  uint32_t cs = eval7(c7);
  gPoker.pHandName = POKER_HAND_NAMES[ps >> 20];
  gPoker.cHandName = POKER_HAND_NAMES[cs >> 20];
  gPoker.street = 4;
  gPoker.handOver = true;
  if (ps > cs) {
    gPoker.pChips += gPoker.pot;
    gPoker.winner = 1;
    gPoker.message = "You win " + String(gPoker.pot) + " with " + gPoker.pHandName +
                     " vs CPU " + gPoker.cHandName + ".";
  } else if (cs > ps) {
    gPoker.cChips += gPoker.pot;
    gPoker.winner = 2;
    gPoker.message = "CPU wins " + String(gPoker.pot) + " with " + gPoker.cHandName +
                     " vs your " + gPoker.pHandName + ".";
  } else {
    gPoker.pChips += gPoker.pot / 2;
    gPoker.cChips += gPoker.pot - gPoker.pot / 2;
    gPoker.winner = 3;
    gPoker.message = "Split pot! Both have " + gPoker.pHandName + ".";
  }
  gPoker.pot = 0;
  gPoker.fullRefresh = fourthMove(gPoker.moves);
  pokerSave();
}

void pokerAdvanceStreet() {
  gPoker.pBet = 0;
  gPoker.cBet = 0;
  gPoker.toCall = 0;
  if (gPoker.street == 0) {
    for (int i = 0; i < 3; i++) gPoker.comm[gPoker.nComm++] = gPoker.deck[gPoker.deckPos++];
    gPoker.street = 1;
    gPoker.message = "Flop dealt. Check, Bet, or Fold.";
  } else if (gPoker.street == 1) {
    gPoker.comm[gPoker.nComm++] = gPoker.deck[gPoker.deckPos++];
    gPoker.street = 2;
    gPoker.message = "Turn dealt. Check, Bet, or Fold.";
  } else if (gPoker.street == 2) {
    gPoker.comm[gPoker.nComm++] = gPoker.deck[gPoker.deckPos++];
    gPoker.street = 3;
    gPoker.message = "River dealt. Check, Bet, or Fold.";
  } else {
    pokerShowdown();
    return;
  }
  // All-in on either side: run the board out to showdown.
  if (gPoker.pChips == 0 || gPoker.cChips == 0) {
    while (gPoker.street < 3 && !gPoker.handOver) pokerAdvanceStreet();
    if (gPoker.street == 3 && !gPoker.handOver) pokerShowdown();
    return;
  }
  gPoker.fullRefresh = fourthMove(gPoker.moves);
  pokerSave();
}

// CPU strength 0..8: hand category when 5+ cards are known, else a
// hole-card heuristic (pair = 3, high Ace/King = 2, else 1).
int pokerCpuStrength() {
  if (gPoker.nComm + 2 >= 5) {
    int c7[7];
    for (int i = 0; i < 2; i++) c7[i] = gPoker.cCards[i];
    for (int i = 0; i < gPoker.nComm; i++) c7[2 + i] = gPoker.comm[i];
    // eval7 needs 7 cards; pad with the undealt deck top (only used to
    // fill the array — instead evaluate the known cards as a 5-card hand
    // when fewer than 7 are known by falling through to eval5 on the
    // first five known cards).
    if (gPoker.nComm + 2 == 7) return (int)(eval7(c7) >> 20);
    int five[5];
    for (int i = 0; i < 5; i++) five[i] = c7[i];
    return (int)(eval5(five) >> 20);
  }
  int r0 = gPoker.cCards[0] % 13, r1 = gPoker.cCards[1] % 13;
  if (r0 == r1) return 3;
  int hi = (r0 == 0 || r1 == 0) ? 14 : (r0 > r1 ? r0 + 1 : r1 + 1);
  return hi >= 12 ? 2 : 1;
}

// CPU responds to the player's bet. cpuToCall is what the CPU must add
// to match. Returns true if the hand continues (bets matched or the CPU
// raised back); false if the CPU folded (player wins the pot).
bool pokerCpuRespond(int cpuToCall) {
  int strength = pokerCpuStrength();
  bool wantRaise = false;
  bool wantCall = false;
  if (strength >= 6) {
    wantCall = true;
    wantRaise = rngRange(100) < 40;
  } else if (strength >= 3) {
    wantCall = cpuToCall <= 50 || rngRange(100) < 50;
  } else if (strength == 2) {
    wantCall = cpuToCall <= 20;
  } else {
    wantCall = cpuToCall <= 10;
  }
  if (!wantCall) {
    gPoker.pChips += gPoker.pot;
    gPoker.pot = 0;
    gPoker.handOver = true;
    gPoker.winner = 1;
    gPoker.message = "CPU folds. You win the pot.";
    gPoker.fullRefresh = fourthMove(gPoker.moves);
    pokerSave();
    return false;
  }
  if (cpuToCall > gPoker.cChips) {  // CPU all-in call with what it has
    gPoker.pot += gPoker.cChips;
    gPoker.cBet += gPoker.cChips;
    gPoker.cChips = 0;
    gPoker.message = "CPU calls all-in.";
    pokerAdvanceStreet();
    return true;
  }
  gPoker.cChips -= cpuToCall;
  gPoker.pot += cpuToCall;
  gPoker.cBet += cpuToCall;
  if (wantRaise && gPoker.cChips > 20) {
    int raise = 20;
    if (raise > gPoker.cChips) raise = gPoker.cChips;
    gPoker.cChips -= raise;
    gPoker.pot += raise;
    gPoker.cBet += raise;
    gPoker.toCall = raise;
    gPoker.message = "CPU raises " + String(raise) + ". Call " + String(raise) + " or Fold.";
    gPoker.fullRefresh = fourthMove(gPoker.moves);
    pokerSave();
    return true;
  }
  gPoker.message = "CPU calls.";
  pokerAdvanceStreet();
  return true;
}

void pokerNewHand() {
  if (gPoker.pChips <= 0 || gPoker.cChips <= 0) {
    gPoker.pChips = 1000;
    gPoker.cChips = 1000;
    gPoker.message = "Chips reset to 1000 each. ";
  } else {
    gPoker.message = "";
  }
  shuffleDeck(gPoker.deck, 52);
  gPoker.deckPos = 0;
  gPoker.pCards[0] = gPoker.deck[gPoker.deckPos++];
  gPoker.cCards[0] = gPoker.deck[gPoker.deckPos++];
  gPoker.pCards[1] = gPoker.deck[gPoker.deckPos++];
  gPoker.cCards[1] = gPoker.deck[gPoker.deckPos++];
  gPoker.nComm = 0;
  gPoker.pot = 0;
  gPoker.pBet = 0;
  gPoker.cBet = 0;
  gPoker.street = 0;
  gPoker.handOver = false;
  gPoker.winner = 0;
  gPoker.pHandName = "";
  gPoker.cHandName = "";
  // Blinds: player 5 (small), CPU 10 (big). Player acts first, must
  // call 5 to match the big blind.
  int sb = gPoker.pChips < 5 ? gPoker.pChips : 5;
  int bb = gPoker.cChips < 10 ? gPoker.cChips : 10;
  gPoker.pChips -= sb;
  gPoker.cChips -= bb;
  gPoker.pot = sb + bb;
  gPoker.pBet = sb;
  gPoker.cBet = bb;
  gPoker.toCall = bb - sb;
  gPoker.message += "Blinds posted. Call " + String(gPoker.toCall) + ", Raise, or Fold.";
  gPoker.fullRefresh = fourthMove(gPoker.moves);
  pokerSave();
}

void pokerDrawCards(int16_t x, int16_t y, const int *cards, int n, bool hidden) {
  for (int i = 0; i < n; i++) {
    String label = hidden ? "??" : cardStr(cards[i]);
    Ui::rect(x + i * 84, y, 76, 104);
    Ui::textCentered(x + i * 84, y + 38, 76, label, 2, true);
  }
}

void ensurePoker() {
  if (!gPoker.init) {
    if (!pokerLoad()) pokerNewGame();
  }
}
}  // namespace

void pokerNewGame() {
  gPoker.pChips = 1000;
  gPoker.cChips = 1000;
  gPoker.pot = 0;
  gPoker.pBet = 0;
  gPoker.cBet = 0;
  gPoker.toCall = 0;
  gPoker.betSize = 10;
  gPoker.street = 0;
  gPoker.deckPos = 0;
  gPoker.nComm = 0;
  gPoker.handOver = true;  // no hand in progress until Deal
  gPoker.winner = 0;
  gPoker.moves = 0;
  gPoker.fullRefresh = true;
  gPoker.init = true;
  gPoker.message = "Blinds 5/10. Tap Deal to start.";
  gPoker.pHandName = "";
  gPoker.cHandName = "";
  pokerSave();
}

void pokerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensurePoker();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Poker - Texas Hold'em");
  Ui::text(20, 96, "You: " + String(gPoker.pChips), 2, true);
  Ui::text(200, 96, "CPU: " + String(gPoker.cChips), 2, true);
  Ui::text(380, 96, "Pot: " + String(gPoker.pot), 2, true);
  Ui::text(20, 130, "CPU", 2, true);
  bool showCpu = gPoker.handOver && gPoker.street == 4;
  pokerDrawCards(20, 158, gPoker.cCards, 2, !showCpu && !gPoker.handOver);
  if (gPoker.handOver && gPoker.street == 4)
    Ui::text(200, 190, gPoker.cHandName, 2);
  Ui::text(20, 280, "Community", 2, true);
  pokerDrawCards(20, 308, gPoker.comm, gPoker.nComm, false);
  Ui::text(20, 430, "You", 2, true);
  pokerDrawCards(20, 458, gPoker.pCards, 2, gPoker.handOver && gPoker.street != 4 && gPoker.nComm == 0 && gPoker.pot == 0);
  if (gPoker.handOver && gPoker.street == 4)
    Ui::text(200, 490, gPoker.pHandName, 2);
  Ui::textWrapped(20, 580, 500, gPoker.message, 2, 30);
  Ui::text(20, 640, "Bet size: " + String(gPoker.betSize), 2, true);
  String callLabel = gPoker.toCall > 0 ? "Call " + String(gPoker.toCall) : "Check";
  String betLabel = gPoker.toCall > 0 ? "Raise" : "Bet";
  Ui::button(60, 680, 140, 56, callLabel, !gPoker.handOver);
  Ui::button(210, 680, 110, 56, "Bet +", !gPoker.handOver);
  Ui::button(330, 680, 150, 56, betLabel, !gPoker.handOver);
  Ui::button(60, 756, 200, 56, "Fold", !gPoker.handOver);
  Ui::button(280, 756, 200, 56, gPoker.handOver ? "Deal" : "Next", gPoker.handOver);
  Ui::footerHint("Blinds 5/10. Best 5-card hand wins the pot.");
  bool full = gPoker.fullRefresh;
  gPoker.fullRefresh = false;
  Ui::refresh(full);
}

bool pokerTap(int16_t x, int16_t y) {
  ensurePoker();
  // Deal / Next: starts a new hand when the previous one is over.
  if (hit(x, y, 280, 756, 200, 56) && gPoker.handOver) {
    pokerNewHand();
    return true;
  }
  if (gPoker.handOver) return false;
  if (hit(x, y, 210, 680, 110, 56)) {  // Bet + cycles the bet size
    gPoker.betSize = (gPoker.betSize == 10) ? 20 : (gPoker.betSize == 20) ? 50 : (gPoker.betSize == 50) ? 100 : 10;
    pokerSave();
    return true;
  }
  if (hit(x, y, 60, 680, 140, 56)) {  // Check / Call
    if (gPoker.toCall == 0) {
      // Player checks: CPU may raise with a strong hand, else checks.
      if (pokerCpuStrength() >= 6 && gPoker.cChips > 20 && rngRange(100) < 25) {
        int raise = 20;
        if (raise > gPoker.cChips) raise = gPoker.cChips;
        gPoker.cChips -= raise;
        gPoker.pot += raise;
        gPoker.cBet += raise;
        gPoker.toCall = raise;
        gPoker.message = "CPU bets " + String(raise) + ". Call " + String(raise) + " or Fold.";
        gPoker.fullRefresh = fourthMove(gPoker.moves);
        pokerSave();
      } else {
        gPoker.message = "CPU checks.";
        pokerAdvanceStreet();
      }
    } else {
      int amt = gPoker.toCall;
      if (amt > gPoker.pChips) amt = gPoker.pChips;  // all-in call
      gPoker.pChips -= amt;
      gPoker.pot += amt;
      gPoker.pBet += amt;
      gPoker.toCall = 0;
      gPoker.message = "You call.";
      pokerAdvanceStreet();
    }
    return true;
  }
  if (hit(x, y, 330, 680, 150, 56)) {  // Bet / Raise
    int amt = gPoker.toCall + gPoker.betSize;
    if (amt > gPoker.pChips) amt = gPoker.pChips;  // all-in
    if (amt <= 0) return false;
    gPoker.pChips -= amt;
    gPoker.pot += amt;
    gPoker.pBet += amt;
    gPoker.toCall = 0;
    pokerCpuRespond(gPoker.pBet - gPoker.cBet);
    return true;
  }
  if (hit(x, y, 60, 756, 200, 56)) {  // Fold
    gPoker.cChips += gPoker.pot;
    gPoker.pot = 0;
    gPoker.handOver = true;
    gPoker.winner = 2;
    gPoker.message = "You fold. CPU wins the pot.";
    gPoker.fullRefresh = fourthMove(gPoker.moves);
    pokerSave();
    return true;
  }
  return false;
}

void pokerSave() {
  String j = "{\"pChips\":" + String(gPoker.pChips) +
             ",\"cChips\":" + String(gPoker.cChips) +
             ",\"pot\":" + String(gPoker.pot) +
             ",\"pBet\":" + String(gPoker.pBet) +
             ",\"cBet\":" + String(gPoker.cBet) +
             ",\"toCall\":" + String(gPoker.toCall) +
             ",\"betSize\":" + String(gPoker.betSize) +
             ",\"street\":" + String(gPoker.street) +
             ",\"deckPos\":" + String(gPoker.deckPos) +
             ",\"nComm\":" + String(gPoker.nComm) +
             ",\"handOver\":" + String(gPoker.handOver ? "true" : "false") +
             ",\"winner\":" + String(gPoker.winner) +
             ",\"moves\":" + String((int)gPoker.moves) +
             ",\"pCards\":" + jsonIntListStr(gPoker.pCards, 2) +
             ",\"cCards\":" + jsonIntListStr(gPoker.cCards, 2) +
             ",\"comm\":" + jsonIntListStr(gPoker.comm, 5) +
             ",\"deck\":" + jsonIntListStr(gPoker.deck, 52) +
             ",\"pHand\":\"" + escJson(gPoker.pHandName) + "\"" +
             ",\"cHand\":\"" + escJson(gPoker.cHandName) + "\"" +
             ",\"msg\":\"" + escJson(gPoker.message) + "\"}";
  Store::saveGame(pokerName(), j);
}

bool pokerLoad() {
  String j = Store::loadGame(pokerName());
  if (j.length() == 0) return false;
  gPoker.pChips = jsonInt(j, "pChips", 1000);
  gPoker.cChips = jsonInt(j, "cChips", 1000);
  gPoker.pot = jsonInt(j, "pot", 0);
  gPoker.pBet = jsonInt(j, "pBet", 0);
  gPoker.cBet = jsonInt(j, "cBet", 0);
  gPoker.toCall = jsonInt(j, "toCall", 0);
  gPoker.betSize = jsonInt(j, "betSize", 10);
  gPoker.street = jsonInt(j, "street", 0);
  gPoker.deckPos = jsonInt(j, "deckPos", 0);
  gPoker.nComm = jsonInt(j, "nComm", 0);
  gPoker.handOver = jsonBool(j, "handOver", true);
  gPoker.winner = jsonInt(j, "winner", 0);
  gPoker.moves = (uint8_t)jsonInt(j, "moves", 0);
  jsonIntList(j, "pCards", gPoker.pCards, 2, 0);
  jsonIntList(j, "cCards", gPoker.cCards, 2, 0);
  jsonIntList(j, "comm", gPoker.comm, 5, 0);
  jsonIntList(j, "deck", gPoker.deck, 52, 0);
  gPoker.pHandName = jsonStr(j, "pHand", "");
  gPoker.cHandName = jsonStr(j, "cHand", "");
  gPoker.message = jsonStr(j, "msg", "Blinds 5/10. Tap Deal to start.");
  gPoker.fullRefresh = false;
  gPoker.init = true;
  return true;
}

const char *pokerName() { return "Poker"; }

String pokerStatus() {
  return "Chips " + String(gPoker.pChips) + ", pot " + String(gPoker.pot);
}

}  // namespace eink
