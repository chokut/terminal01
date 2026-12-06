#include "input_encoder.hpp"

#include <cstdio>
#include <cstring>

#include "raylib.h"

namespace term {

namespace {

VTermModifier modifiers(bool ctrl, bool alt, bool shift) {
  VTermModifier m = VTERM_MOD_NONE;
  if (shift) m = static_cast<VTermModifier>(m | VTERM_MOD_SHIFT);
  if (alt) m = static_cast<VTermModifier>(m | VTERM_MOD_ALT);
  if (ctrl) m = static_cast<VTermModifier>(m | VTERM_MOD_CTRL);
  return m;
}

VTermKey toVTermKey(int key) {
  switch (key) {
    case KEY_ENTER:
    case KEY_KP_ENTER:
      return VTERM_KEY_ENTER;
    case KEY_ESCAPE:
      return VTERM_KEY_ESCAPE;
    case KEY_BACKSPACE:
      return VTERM_KEY_BACKSPACE;
    case KEY_TAB:
      return VTERM_KEY_TAB;
    case KEY_UP:
      return VTERM_KEY_UP;
    case KEY_DOWN:
      return VTERM_KEY_DOWN;
    case KEY_LEFT:
      return VTERM_KEY_LEFT;
    case KEY_RIGHT:
      return VTERM_KEY_RIGHT;
    case KEY_HOME:
      return VTERM_KEY_HOME;
    case KEY_END:
      return VTERM_KEY_END;
    case KEY_PAGE_UP:
      return VTERM_KEY_PAGEUP;
    case KEY_PAGE_DOWN:
      return VTERM_KEY_PAGEDOWN;
    case KEY_INSERT:
      return VTERM_KEY_INS;
    case KEY_DELETE:
      return VTERM_KEY_DEL;
    case KEY_F1:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(1));
    case KEY_F2:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(2));
    case KEY_F3:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(3));
    case KEY_F4:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(4));
    case KEY_F5:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(5));
    case KEY_F6:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(6));
    case KEY_F7:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(7));
    case KEY_F8:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(8));
    case KEY_F9:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(9));
    case KEY_F10:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(10));
    case KEY_F11:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(11));
    case KEY_F12:
      return static_cast<VTermKey>(VTERM_KEY_FUNCTION(12));
    case KEY_KP_0:
      return VTERM_KEY_KP_0;
    case KEY_KP_1:
      return VTERM_KEY_KP_1;
    case KEY_KP_2:
      return VTERM_KEY_KP_2;
    case KEY_KP_3:
      return VTERM_KEY_KP_3;
    case KEY_KP_4:
      return VTERM_KEY_KP_4;
    case KEY_KP_5:
      return VTERM_KEY_KP_5;
    case KEY_KP_6:
      return VTERM_KEY_KP_6;
    case KEY_KP_7:
      return VTERM_KEY_KP_7;
    case KEY_KP_8:
      return VTERM_KEY_KP_8;
    case KEY_KP_9:
      return VTERM_KEY_KP_9;
    case KEY_KP_DECIMAL:
      return VTERM_KEY_KP_PERIOD;
    case KEY_KP_DIVIDE:
      return VTERM_KEY_KP_DIVIDE;
    case KEY_KP_MULTIPLY:
      return VTERM_KEY_KP_MULT;
    case KEY_KP_SUBTRACT:
      return VTERM_KEY_KP_MINUS;
    case KEY_KP_ADD:
      return VTERM_KEY_KP_PLUS;
    default:
      return VTERM_KEY_NONE;
  }
}

bool isLetterKey(int key) { return key >= KEY_A && key <= KEY_Z; }

}  // namespace

uint32_t InputEncoder::ctrlCode(int raylib_key) {
  if (isLetterKey(raylib_key)) return static_cast<uint32_t>(raylib_key - KEY_A + 1);
  switch (raylib_key) {
    case KEY_SPACE:
      return 0x00;
    case KEY_ENTER:
    case KEY_KP_ENTER:
      return 0x0D;
    case KEY_TAB:
      return 0x09;
    case KEY_BACKSPACE:
      return 0x7F;
    case KEY_ESCAPE:
      return 0x1B;
    case KEY_LEFT_BRACKET:
      return 0x1B;
    case KEY_BACKSLASH:
      return 0x1C;
    case KEY_RIGHT_BRACKET:
      return 0x1D;
    case KEY_GRAVE:
      return 0x1E;
    case KEY_MINUS:
      return 0x1F;
    case KEY_SLASH:
      return 0x7F;
    default:
      return 0;
  }
}

void InputEncoder::feedChar(uint32_t codepoint) {
  if (!vt_ || codepoint == 0) return;
  vterm_keyboard_unichar(vt_, codepoint, VTERM_MOD_NONE);
}

void InputEncoder::feedKey(int raylib_key, bool ctrl, bool alt, bool shift) {
  if (!vt_) return;

  // Enter is always carriage return; never CRLF or LF.
  if (raylib_key == KEY_ENTER || raylib_key == KEY_KP_ENTER) {
    // Always carriage return, regardless of modifiers.
    vterm_keyboard_key(vt_, VTERM_KEY_ENTER, VTERM_MOD_NONE);
    return;
  }
  // xterm sends DEL (0x7f) for Backspace.
  if (raylib_key == KEY_BACKSPACE) {
    vterm_keyboard_key(vt_, VTERM_KEY_BACKSPACE, VTERM_MOD_NONE);
    return;
  }
  if (ctrl && !alt) {
    uint32_t code = ctrlCode(raylib_key);
    if (code != 0) {
      vterm_keyboard_unichar(vt_, code, VTERM_MOD_NONE);
      return;
    }
  }
  emitKey(raylib_key, ctrl, alt, shift);
}

void InputEncoder::emitKey(int key, bool ctrl, bool alt, bool shift) {
  VTermKey vk = toVTermKey(key);
  if (vk == VTERM_KEY_NONE) return;
  vterm_keyboard_key(vt_, vk, modifiers(ctrl, alt, shift));
}

void InputEncoder::feedPaste(const std::string& utf8) {
  if (!vt_ || utf8.empty()) return;
  // Bracketed paste is enabled by the shell; send the text as-is.
  vterm_keyboard_start_paste(vt_);
  for (size_t i = 0; i < utf8.size();) {
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    uint32_t cp = 0;
    size_t len = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
      cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F);
      len = 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
      cp = ((c & 0x0F) << 12) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(utf8[i + 2]) & 0x3F);
      len = 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
      cp = ((c & 0x07) << 18) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(utf8[i + 3]) & 0x3F);
      len = 4;
    }
    if (cp) vterm_keyboard_unichar(vt_, cp, VTERM_MOD_NONE);
    i += len;
  }
  vterm_keyboard_end_paste(vt_);
}

bool InputEncoder::poll() {
  if (!vt_) return false;

  const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
  const bool alt = IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT);
  const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);

  auto handleKey = [&](int key) {
    if (ctrl && shift && key == KEY_V && paste_handler_) {
      const char* clip = GetClipboardText();
      if (clip) paste_handler_(clip);
      return;
    }
    if (shift && key == KEY_INSERT && paste_handler_) {
      const char* clip = GetClipboardText();
      if (clip) paste_handler_(clip);
      return;
    }
    feedKey(key, ctrl, alt, shift);
  };

  // Printable characters. When Ctrl is held the character is a control
  // sequence, not text, so it is skipped here.
  int cp;
  while ((cp = GetCharPressed()) > 0) {
    ++char_count_;
    if (ctrl) continue;
    if (alt) {
      vterm_keyboard_unichar(vt_, 0x1B, VTERM_MOD_NONE);
      vterm_keyboard_unichar(vt_, static_cast<uint32_t>(cp), VTERM_MOD_NONE);
    } else {
      vterm_keyboard_unichar(vt_, static_cast<uint32_t>(cp),
                             shift ? VTERM_MOD_SHIFT : VTERM_MOD_NONE);
    }
  }

  // Edge-triggered keys are drained from raylib's event queue so that very
  // short taps (press+release between two frames) are never lost.
  int key;
  while ((key = GetKeyPressed()) != 0) {
    last_key_ = key;
    handleKey(key);
  }

  // Held keys repeat through the OS; libvterm receives the repeat events.
  static const int keys[] = {
      KEY_ENTER,   KEY_KP_ENTER, KEY_BACKSPACE, KEY_TAB,     KEY_ESCAPE,
      KEY_UP,      KEY_DOWN,     KEY_LEFT,      KEY_RIGHT,   KEY_HOME,
      KEY_END,     KEY_PAGE_UP,  KEY_PAGE_DOWN, KEY_INSERT,  KEY_DELETE,
      KEY_F1,      KEY_F2,       KEY_F3,        KEY_F4,        KEY_F5,
      KEY_F6,      KEY_F7,       KEY_F8,        KEY_F9,        KEY_F10,
      KEY_F11,     KEY_F12,      KEY_KP_0,      KEY_KP_1,      KEY_KP_2,
      KEY_KP_3,    KEY_KP_4,     KEY_KP_5,      KEY_KP_6,      KEY_KP_7,
      KEY_KP_8,    KEY_KP_9,     KEY_KP_DECIMAL, KEY_KP_DIVIDE, KEY_KP_MULTIPLY,
      KEY_KP_SUBTRACT, KEY_KP_ADD,
  };
  for (int k : keys) {
    if (IsKeyPressedRepeat(k)) {
      last_key_ = k;
      handleKey(k);
    }
  }

  return false;
}

}  // namespace term
