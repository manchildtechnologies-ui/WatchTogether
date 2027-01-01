/* Watch Together - what the screens and the controller code share. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <string>

namespace wt
{
constexpr int pic_cols = 6, pic_rows = 3, pic_page = pic_cols * pic_rows; // pictures at a time
constexpr int key_rows = 5, key_cols = 10;
inline constexpr const char *text_keys[4] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm.?!"};
inline constexpr const char *code_keys[4] = {"0123456789", "ABCDEFGHJK", "MNPQRSTVWX", "YZ        "};
inline constexpr const char *quick_chat[] = {"LOL",           "Wow!",      "Pause please", "Ready!",
                                             "Be right back", "Next one?", "I love this"};
constexpr int quick_count = sizeof quick_chat / sizeof quick_chat[0];
inline constexpr const char *caps_keys[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM.?!"};
inline constexpr const char *symbol_keys[4] = {"1234567890", "@#$%&*-+()", "_\":;/\\|~=^", ",<>[]{}`.?"};
std::string dashed(const std::string &code); // for a code still being typed
} // namespace wt
