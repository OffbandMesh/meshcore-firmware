#pragma once

#include <stddef.h>
#include <stdint.h>
#include "UIScreen.h"

// #2838: an on-screen keyboard driven by a 5-way joystick, for boards with a screen and
// no keyboard (the Wio Tracker L1 family). This is the model only: the layout, the
// cursor and the pages. The renderer and the thread screen use it (#2847). Header-only,
// so it is unit-tested natively.
//
// The grid is 4 rows of 10 cells. Rows 0-2 hold characters and change with the page;
// row 3 holds the keys that do things, the same on every page:
//
//   cell  0      1     2..6    7      8     9
//         Shift  Sym   Space   Bksp   Send  Back
//
// Space covers five cells. The cursor keeps its column, so moving up from anywhere on
// Space lands above where it went down, and left or right step over Space in one move.
// Entering Space sideways lands on its nearest cell: column 2 from Sym, column 6 from
// Backspace.
//
// Every edge wraps: right from the last key comes back to the first on that row, and
// down from row 3 comes back to row 0.
//
// Shift is one-shot: it puts the next letter in upper case, then the page goes back to
// lower case. Shift again before a letter cancels it. Sym switches between the symbol
// page and lower case. Shift on the symbol page goes to upper case.
namespace gridkbd {

constexpr int kRows = 4;
constexpr int kCols = 10;
constexpr int kActionRow = 3;

enum class Page : uint8_t { Lower, Upper, Symbols };

enum class Cell : uint8_t { Char, Shift, Sym, Space, Backspace, Send, Back };

// What a press asks the caller to do. Key carries a UI key for the compose line, which
// the caller hands on as keyboard input (keynav::KeySource::Keyboard).
enum class Kind : uint8_t { None, Key, Send, Close };

struct Press {
  Kind kind;
  uint8_t key;   // meaningful only for Kind::Key
};

// Rows 0-2 of each page. Printable ASCII only (#2838 §2: no non-ASCII).
inline const char* pageRow(Page p, int row) {
  static const char* const kLower[3] = {"abcdefghij", "klmnopqrst", "uvwxyz.,?!"};
  static const char* const kUpper[3] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ.,?!"};
  static const char* const kSyms[3] = {"1234567890", "@#$%&*-+=/", "()':;\"_~<>"};
  if (row < 0 || row >= kActionRow) return nullptr;
  if (p == Page::Upper) return kUpper[row];
  if (p == Page::Symbols) return kSyms[row];
  return kLower[row];
}

// What the cell at (row, col) is, on any page.
inline Cell cellAt(int row, int col) {
  if (row != kActionRow) return Cell::Char;
  if (col == 0) return Cell::Shift;
  if (col == 1) return Cell::Sym;
  if (col >= 2 && col <= 6) return Cell::Space;
  if (col == 7) return Cell::Backspace;
  if (col == 8) return Cell::Send;
  return Cell::Back;
}

class Keyboard {
  Page _page = Page::Lower;
  int _row = 0;
  int _col = 0;

public:
  // Lower case, cursor on the first letter.
  void reset() {
    _page = Page::Lower;
    _row = 0;
    _col = 0;
  }

  Page page() const { return _page; }
  int row() const { return _row; }
  int col() const { return _col; }
  Cell current() const { return cellAt(_row, _col); }

  // The character under the cursor on the current page, or 0 on the action row.
  char currentChar() const {
    const char* r = pageRow(_page, _row);
    return r != nullptr ? r[_col] : 0;
  }

  // Move the cursor one step for KEY_UP, KEY_DOWN, KEY_LEFT or KEY_RIGHT; any other
  // key is ignored. Every edge wraps.
  void move(uint8_t key) {
    switch (key) {
      case KEY_UP:    _row = (_row + kRows - 1) % kRows; break;
      case KEY_DOWN:  _row = (_row + 1) % kRows; break;
      case KEY_LEFT:  _col = step(-1); break;
      case KEY_RIGHT: _col = step(1); break;
      default: break;
    }
  }

  // Press the key under the cursor. `line_len` is the compose line's length now: Send
  // with an empty line does nothing.
  Press press(size_t line_len) {
    switch (current()) {
      case Cell::Char: {
        const char c = currentChar();
        if (_page == Page::Upper) _page = Page::Lower;   // Shift is one-shot
        return {Kind::Key, (uint8_t)c};
      }
      case Cell::Shift:
        _page = _page == Page::Upper ? Page::Lower : Page::Upper;
        return {Kind::None, 0};
      case Cell::Sym:
        _page = _page == Page::Symbols ? Page::Lower : Page::Symbols;
        return {Kind::None, 0};
      case Cell::Space:     return {Kind::Key, (uint8_t)' '};
      case Cell::Backspace: return {Kind::Key, (uint8_t)KEY_BACKSPACE};
      case Cell::Send:      return line_len > 0 ? Press{Kind::Send, 0} : Press{Kind::None, 0};
      case Cell::Back:      return {Kind::Close, 0};
    }
    return {Kind::None, 0};
  }

private:
  // The column one key along in `dir`, wrapping. On a character row that is the next
  // cell; on the action row it skips the rest of a key that spans cells (Space).
  int step(int dir) const {
    const Cell from = cellAt(_row, _col);
    int c = _col;
    do {
      c = (c + dir + kCols) % kCols;
    } while (_row == kActionRow && cellAt(_row, c) == from && c != _col);
    return c;
  }
};

}  // namespace gridkbd
