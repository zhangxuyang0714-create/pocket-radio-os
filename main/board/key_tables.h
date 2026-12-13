#pragma once

#include "board/tca8418_keys.h"

namespace keys {

inline constexpr char kBase[kRows][kCols] = {
    {'`', '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 0},
    {0, 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\\'},
    {0, 0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', 0},
    {0, 0, 0, 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', ' '},
};

inline constexpr char kShifted[kRows][kCols] = {
    {'~', '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 0},
    {0, 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '|'},
    {0, 0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', 0},
    {0, 0, 0, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', ' '},
};

inline char lookup_base_char(int row, int col) {
  if (row < 0 || row >= kRows || col < 0 || col >= kCols) return 0;
  return kBase[row][col];
}

inline char lookup_shifted_char(int row, int col) {
  if (row < 0 || row >= kRows || col < 0 || col >= kCols) return 0;
  return kShifted[row][col];
}

}  // namespace keys
