#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "vterm.h"

namespace term {

// Translates raylib keyboard/mouse events into VT byte sequences.
//
// Printable text is drained from GetCharPressed(); control and navigation keys
// use IsKeyPressed()/IsKeyPressedRepeat() and are handed to libvterm so the
// exact xterm sequence (including DECCKM cursor mode) is produced.
class InputEncoder {
 public:
  explicit InputEncoder(VTerm* vt) : vt_(vt) {}

  // Called once per frame. Returns true when clipboard paste was requested.
  bool poll();

  void setPasteHandler(std::function<void(const std::string&)> handler) {
    paste_handler_ = std::move(handler);
  }

  // Diagnostics: last key code seen and number of printable chars drained.
  int lastKey() const { return last_key_; }
  int charCount() const { return char_count_; }

  // Direct feeds (used by tests / paste).
  void feedChar(uint32_t codepoint);
  void feedKey(int raylib_key, bool ctrl, bool alt, bool shift);
  void feedPaste(const std::string& utf8);

 private:
  void emitKey(int key, bool ctrl, bool alt, bool shift);
  static uint32_t ctrlCode(int raylib_key);

  VTerm* vt_;
  std::function<void(const std::string&)> paste_handler_;
  int last_key_ = 0;
  int char_count_ = 0;
};

}  // namespace term