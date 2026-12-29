#include <gtest/gtest.h>
#include <string.h>
#include <helpers/ui/GridKeyboard.h>
#include <helpers/ui/MsgCompose.h>

using gridkbd::Cell;
using gridkbd::Keyboard;
using gridkbd::Kind;
using gridkbd::Page;
using gridkbd::Press;

namespace {

// Put the cursor at (row, col) from a reset keyboard, the way a user would get there:
// along the top row, where every move is one cell, then down, which keeps the column.
// (Along the action row a move steps over the whole of Space.)
void walkTo(Keyboard& k, int row, int col) {
  k.reset();
  for (int c = 0; c < col; c++) k.move(KEY_RIGHT);
  for (int r = 0; r < row; r++) k.move(KEY_DOWN);
}

// Press what is under the cursor and, if it is a key, hand it to the line.
template <size_t N>
Press pressInto(Keyboard& k, compose::Composer<N>& line) {
  const Press p = k.press(line.length());
  if (p.kind == Kind::Key) line.apply(p.key);
  return p;
}

}  // namespace

// ---- layout (data, so these hold against the stub too) -------------------------

TEST(GridKeyboardLayout, EveryCharacterIsPrintableAscii) {
  for (Page p : {Page::Lower, Page::Upper, Page::Symbols}) {
    for (int r = 0; r < gridkbd::kActionRow; r++) {
      const char* row = gridkbd::pageRow(p, r);
      ASSERT_NE(nullptr, row);
      ASSERT_EQ((size_t)gridkbd::kCols, strlen(row)) << int(p) << "/" << r;
      for (int c = 0; c < gridkbd::kCols; c++)
        EXPECT_TRUE(row[c] >= 0x20 && row[c] <= 0x7E) << int(p) << "/" << r << "/" << c;
    }
  }
}

TEST(GridKeyboardLayout, ActionRowHasEveryActionOnce) {
  int seen[7] = {0};
  Cell prev = Cell::Char;
  for (int c = 0; c < gridkbd::kCols; c++) {
    const Cell cell = gridkbd::cellAt(gridkbd::kActionRow, c);
    EXPECT_NE(Cell::Char, cell) << c;
    if (cell != prev) seen[(int)cell]++;
    prev = cell;
  }
  for (Cell cell : {Cell::Shift, Cell::Sym, Cell::Space, Cell::Backspace, Cell::Send, Cell::Back})
    EXPECT_EQ(1, seen[(int)cell]) << int(cell);
}

TEST(GridKeyboardLayout, ResetIsLowerCaseOnTheFirstLetter) {
  Keyboard k;
  k.reset();
  EXPECT_EQ(Page::Lower, k.page());
  EXPECT_EQ('a', k.currentChar());
}

// ---- moving ----------------------------------------------------------------------

TEST(GridKeyboardMove, ArrowsMoveOneCell) {
  Keyboard k;
  k.reset();
  k.move(KEY_RIGHT);
  EXPECT_EQ('b', k.currentChar());
  k.move(KEY_DOWN);
  EXPECT_EQ('l', k.currentChar());
  k.move(KEY_LEFT);
  EXPECT_EQ('k', k.currentChar());
  k.move(KEY_UP);
  EXPECT_EQ('a', k.currentChar());
}

TEST(GridKeyboardMove, LeftAndRightWrapOnARow) {
  Keyboard k;
  k.reset();
  k.move(KEY_LEFT);
  EXPECT_EQ('j', k.currentChar());
  k.move(KEY_RIGHT);
  EXPECT_EQ('a', k.currentChar());
}

TEST(GridKeyboardMove, UpAndDownWrapThroughTheActionRow) {
  Keyboard k;
  k.reset();
  k.move(KEY_UP);
  EXPECT_EQ(gridkbd::kActionRow, k.row());
  EXPECT_EQ(Cell::Shift, k.current());
  k.move(KEY_DOWN);
  EXPECT_EQ(0, k.row());
  EXPECT_EQ('a', k.currentChar());
}

TEST(GridKeyboardMove, SpaceIsOneStepAcrossAndKeepsTheColumn) {
  Keyboard k;
  walkTo(k, 2, 5);   // 'z'
  ASSERT_EQ('z', k.currentChar());
  k.move(KEY_DOWN);
  EXPECT_EQ(Cell::Space, k.current());
  k.move(KEY_UP);
  EXPECT_EQ('z', k.currentChar());   // came back to the column it went down from
  k.move(KEY_DOWN);
  k.move(KEY_RIGHT);
  EXPECT_EQ(Cell::Backspace, k.current());   // past the rest of Space in one move
  k.move(KEY_LEFT);
  EXPECT_EQ(Cell::Space, k.current());
  k.move(KEY_LEFT);
  EXPECT_EQ(Cell::Sym, k.current());          // and back past it in one move
}

TEST(GridKeyboardMove, EnteringSpaceSideways) {
  // From Sym, right lands on Space's first cell; up from there is the column above it.
  Keyboard k;
  walkTo(k, 3, 1);
  k.move(KEY_RIGHT);
  EXPECT_EQ(Cell::Space, k.current());
  EXPECT_EQ(2, k.col());
  k.move(KEY_UP);
  EXPECT_EQ('w', k.currentChar());
  // From Backspace, left lands on Space's last cell.
  walkTo(k, 3, 7);
  k.move(KEY_LEFT);
  EXPECT_EQ(Cell::Space, k.current());
  EXPECT_EQ(6, k.col());
  k.move(KEY_UP);
  EXPECT_EQ('.', k.currentChar());
}

TEST(GridKeyboardMove, TheActionRowWrapsKeyByKey) {
  Keyboard k;
  walkTo(k, 3, 0);
  const Cell order[] = {Cell::Sym, Cell::Space, Cell::Backspace, Cell::Send, Cell::Back, Cell::Shift};
  for (Cell want : order) {
    k.move(KEY_RIGHT);
    EXPECT_EQ(want, k.current());
  }
}

TEST(GridKeyboardMove, OtherKeysDoNotMove) {
  Keyboard k;
  walkTo(k, 1, 3);
  const int r = k.row(), c = k.col();
  for (uint8_t key : {(uint8_t)KEY_ENTER, (uint8_t)KEY_CANCEL, (uint8_t)KEY_NEXT,
                      (uint8_t)KEY_PREV, (uint8_t)'a', (uint8_t)0}) {
    k.move(key);
    EXPECT_EQ(r, k.row()) << int(key);
    EXPECT_EQ(c, k.col()) << int(key);
  }
}

// ---- pressing --------------------------------------------------------------------

TEST(GridKeyboardPress, ALetterIsAKey) {
  Keyboard k;
  walkTo(k, 0, 2);
  const Press p = k.press(0);
  EXPECT_EQ(Kind::Key, p.kind);
  EXPECT_EQ((uint8_t)'c', p.key);
}

TEST(GridKeyboardPress, SpaceIsASpace) {
  Keyboard k;
  walkTo(k, 3, 3);
  const Press p = k.press(0);
  EXPECT_EQ(Kind::Key, p.kind);
  EXPECT_EQ((uint8_t)' ', p.key);
}

TEST(GridKeyboardPress, ShiftIsOneShot) {
  Keyboard k;
  walkTo(k, 3, 0);
  EXPECT_EQ(Kind::None, k.press(0).kind);
  EXPECT_EQ(Page::Upper, k.page());
  k.move(KEY_DOWN);   // row 0, column 0
  const Press p = k.press(0);
  EXPECT_EQ(Kind::Key, p.kind);
  EXPECT_EQ((uint8_t)'A', p.key);
  EXPECT_EQ(Page::Lower, k.page());   // back to lower case after one letter
  EXPECT_EQ((uint8_t)'a', k.press(1).key);
}

TEST(GridKeyboardPress, ShiftTwiceCancels) {
  Keyboard k;
  walkTo(k, 3, 0);
  k.press(0);
  k.press(0);
  EXPECT_EQ(Page::Lower, k.page());
}

TEST(GridKeyboardPress, ShiftOnTheSymbolPageGoesToUpperCase) {
  Keyboard k;
  walkTo(k, 3, 1);
  k.press(0);                         // Sym
  ASSERT_EQ(Page::Symbols, k.page());
  k.move(KEY_LEFT);                   // Shift
  k.press(0);
  EXPECT_EQ(Page::Upper, k.page());
}

TEST(GridKeyboardPress, SymTogglesTheSymbolPage) {
  Keyboard k;
  walkTo(k, 3, 1);
  EXPECT_EQ(Kind::None, k.press(0).kind);
  EXPECT_EQ(Page::Symbols, k.page());
  k.move(KEY_DOWN);   // row 0, column 1
  EXPECT_EQ((uint8_t)'2', k.press(0).key);
  EXPECT_EQ(Page::Symbols, k.page());   // the symbol page stays until Sym again
  k.move(KEY_UP);     // back to Sym
  k.press(1);
  EXPECT_EQ(Page::Lower, k.page());
}

TEST(GridKeyboardPress, BackspaceDeletes) {
  Keyboard k;
  compose::Composer<16> line;
  line.start(16);
  walkTo(k, 0, 0);
  pressInto(k, line);
  pressInto(k, line);
  ASSERT_STREQ("aa", line.text());
  walkTo(k, 3, 7);
  const Press p = pressInto(k, line);
  EXPECT_EQ(Kind::Key, p.kind);
  EXPECT_EQ((uint8_t)KEY_BACKSPACE, p.key);
  EXPECT_STREQ("a", line.text());
}

TEST(GridKeyboardPress, TypingStopsAtTheBudget) {
  Keyboard k;
  compose::Composer<16> line;
  line.start(3);
  walkTo(k, 0, 1);   // 'b'
  for (int i = 0; i < 5; i++) pressInto(k, line);
  EXPECT_STREQ("bbb", line.text());
  EXPECT_EQ(0, line.remaining());
  walkTo(k, 3, 7);   // Backspace still works at the budget
  pressInto(k, line);
  EXPECT_STREQ("bb", line.text());
}

TEST(GridKeyboardPress, SendWithTextSends) {
  Keyboard k;
  walkTo(k, 3, 8);
  EXPECT_EQ(Kind::Send, k.press(4).kind);
}

TEST(GridKeyboardPress, SendWithAnEmptyLineDoesNothing) {
  // Negative, #2838 §8: an empty line never sends.
  Keyboard k;
  walkTo(k, 3, 8);
  const Press p = k.press(0);
  EXPECT_NE(Kind::Send, p.kind);
  EXPECT_EQ(Kind::None, p.kind);
}

TEST(GridKeyboardPress, BackClosesAndLeavesTheLineAlone) {
  Keyboard k;
  compose::Composer<16> line;
  line.start(16);
  walkTo(k, 0, 0);
  pressInto(k, line);
  walkTo(k, 3, 9);
  const Press p = pressInto(k, line);
  EXPECT_EQ(Kind::Close, p.kind);
  EXPECT_STREQ("a", line.text());   // the draft is kept
}

TEST(GridKeyboardPress, ShiftAndSymNeverReachTheLine) {
  // Negative: the page keys change the keyboard, never the text.
  Keyboard k;
  compose::Composer<16> line;
  line.start(16);
  walkTo(k, 3, 0);
  pressInto(k, line);
  walkTo(k, 3, 1);
  pressInto(k, line);
  EXPECT_EQ(0u, line.length());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
