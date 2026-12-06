#pragma once

#include <cstdint>

#include "raylib.h"

#include "terminal_emulator.hpp"

namespace term {

// Mouse text selection in screen coordinates (inclusive cell range).
struct Selection {
  bool active = false;
  int anchor_row = 0;
  int anchor_col = 0;
  int focus_row = 0;
  int focus_col = 0;

  int first_row() const { return anchor_row < focus_row ? anchor_row : focus_row; }
  int last_row() const { return anchor_row < focus_row ? focus_row : anchor_row; }
  int first_col() const {
    if (anchor_row != focus_row)
      return anchor_row < focus_row ? anchor_col : focus_col;
    return anchor_col < focus_col ? anchor_col : focus_col;
  }
  int last_col() const {
    if (anchor_row != focus_row)
      return anchor_row < focus_row ? focus_col : anchor_col;
    return anchor_col > focus_col ? anchor_col : focus_col;
  }
};

// raylib-based grid renderer: two-pass (background then glyphs) with cursor,
// selection highlight, wide-character handling and scrollback support.
class TerminalRenderer {
 public:
  bool init(int font_size = 18);
  void shutdown();

  int cellWidth() const { return cell_w_; }
  int cellHeight() const { return cell_h_; }
  int colsForWidth(int width) const;
  int rowsForHeight(int height) const;

  // scrollback_offset: number of lines scrolled up from the live screen.
  void render(TerminalEmulator& emu, int scrollback_offset,
              const Selection& selection, bool cursor_visible, double now);

 private:
  struct CellSource {
    bool valid = false;
    VTermScreenCell cell{};
  };

  CellSource cellAt(TerminalEmulator& emu, int row, int col,
                    int scrollback_offset) const;
  bool inSelection(const Selection& sel, int row, int col) const;
  void drawBackground(const CellSource& src, int row, int col,
                      const Selection& sel, bool is_cursor, bool cursor_on);
  void drawGlyph(const CellSource& src, int row, int col, bool is_cursor,
                 bool cursor_on);

  Font font_{};
  Font bold_font_{};
  bool own_font_ = false;
  bool own_bold_font_ = false;
  bool fonts_ready_ = false;
  int font_size_ = 18;
  int cell_w_ = 9;
  int cell_h_ = 18;
};

}  // namespace term