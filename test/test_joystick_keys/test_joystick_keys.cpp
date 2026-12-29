#include <gtest/gtest.h>
#include <helpers/ui/JoystickKeys.h>
#include <helpers/ui/KeyNav.h>

using joystick::Input;
using joystick::keyFor;

// #2838 finding 2: the L1 loop read only press, left, right and a Menu triple click.

TEST(JoystickKeys, UpAndDownAreTheArrowKeys) {
  EXPECT_EQ((uint8_t)KEY_UP, keyFor(Input::Up));
  EXPECT_EQ((uint8_t)KEY_DOWN, keyFor(Input::Down));
}

TEST(JoystickKeys, LeftAndRightAreUnchanged) {
  EXPECT_EQ((uint8_t)KEY_LEFT, keyFor(Input::Left));
  EXPECT_EQ((uint8_t)KEY_RIGHT, keyFor(Input::Right));
}

TEST(JoystickKeys, PressIsEnter) {
  EXPECT_EQ((uint8_t)KEY_ENTER, keyFor(Input::Press));
}

TEST(JoystickKeys, MenuClickIsBack) {
  // Finding 12: a single click is new. It must be the key the screens already leave on.
  EXPECT_EQ((uint8_t)KEY_CANCEL, keyFor(Input::MenuClick));
  EXPECT_TRUE(keynav::backsOut(keyFor(Input::MenuClick)));
}

TEST(JoystickKeys, MenuTripleKeepsItsJob) {
  EXPECT_EQ((uint8_t)KEY_SELECT, keyFor(Input::MenuTriple));
}

TEST(JoystickKeys, NoControlSendsAPrintable) {
  // Negative: a joystick control must never be able to type, whatever the source rule.
  for (Input in : {Input::Up, Input::Down, Input::Left, Input::Right, Input::Press,
                   Input::MenuClick, Input::MenuTriple}) {
    const uint8_t k = keyFor(in);
    EXPECT_FALSE(k >= 0x20 && k <= 0x7E) << int(in);
  }
}

TEST(JoystickKeys, NoTwoControlsShareAKey) {
  const Input all[] = {Input::Up, Input::Down, Input::Left, Input::Right, Input::Press,
                       Input::MenuClick, Input::MenuTriple};
  for (size_t i = 0; i < 7; i++)
    for (size_t j = i + 1; j < 7; j++)
      EXPECT_NE(keyFor(all[i]), keyFor(all[j])) << int(all[i]) << " vs " << int(all[j]);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
