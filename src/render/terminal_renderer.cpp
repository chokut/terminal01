#include "terminal_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "raylib.h"

#ifndef TERM_ASSETS_DIR
#define TERM_ASSETS_DIR "assets"
#endif

namespace term {

namespace {

constexpr uint8_t kDefaultR = 216;
constexpr uint8_t kDefaultG = 216;
constexpr uint8_t kDefaultB = 216;
constexpr uint8_t kDefaultBgR = 30;
constexpr uint8_t kDefaultBgG = 30;
constexpr uint8_t kDefaultBgB = 30;

Color rgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
  return Color{r, g, b, a};
}

bool isDefaultBg(const VTermColor& c) {
  return (c.type & VTERM_COLOR_DEFAULT_BG) != 0;
}

bool isDefaultFg(const VTermColor& c) {
  return (c.type & VTERM_COLOR_DEFAULT_FG) != 0;
}

std::string fontPath(const char* name) {
  std::string path = std::string(TERM_ASSETS_DIR) + "/fonts/" + name;
  if (FileExists(path.c_str())) return path;
  path = std::string("assets/fonts/") + name;
  if (FileExists(path.c_str())) return path;
  path = GetApplicationDirectory() + std::string("/assets/fonts/") + name;
  if (FileExists(path.c_str())) return path;
  return std::string();
}

std::vector<int> codepointList() {
  std::vector<int> cps;
  auto addRange = [&cps](int first, int last) {
    for (int cp = first; cp <= last; ++cp) cps.push_back(cp);
  };
  addRange(0x20, 0x7E);    // ASCII
  addRange(0xA0, 0x24F);   // Latin-1 + Latin Extended
  addRange(0x2500, 0x25FF);  // Box drawing + geometric shapes
  addRange(0x2600, 0x26FF);  // Misc symbols
  return cps;
}

}  // namespace

bool TerminalRenderer::init(int font_size) {
  font_size_ = font_size;
  std::vector<int> ranges = codepointList();
  int count = static_cast<int>(ranges.size());

  std::string regular = fontPath("DejaVuSansMono.ttf");
  std::string bold = fontPath("DejaVuSansMono-Bold.ttf");

  if (!regular.empty()) {
    font_ = LoadFontEx(regular.c_str(), font_size_, ranges.data(), count);
    own_font_ = font_.texture.id != 0;
  }
  if (font_.texture.id == 0) {
    font_ = GetFontDefault();
    own_font_ = false;
  }
  if (!bold.empty()) {
    bold_font_ = LoadFontEx(bold.c_str(), font_size_, ranges.data(), count);
    own_bold_font_ = bold_font_.texture.id != 0;
  }
  if (bold_font_.texture.id == 0) {
    bold_font_ = font_;
    own_bold_font_ = false;
  }

  SetTextureFilter(font_.texture, TEXTURE_FILTER_BILINEAR);
  if (bold_font_.texture.id != font_.texture.id) {
    SetTextureFilter(bold_font_.texture, TEXTURE_FILTER_BILINEAR);
  }

  Vector2 m = MeasureTextEx(font_, "M", font_size_, 0);
  cell_w_ = std::max(1, static_cast<int>(std::lround(m.x)));
  cell_h_ = std::max(1, font_.baseSize);
  fonts_ready_ = true;
  return true;
}

void TerminalRenderer::shutdown() {
  if (own_font_ && font_.texture.id != 0) UnloadFont(font_);
  if (own_bold_font_ && bold_font_.texture.id != 0) UnloadFont(bold_font_);
  font_ = {};
  bold_font_ = {};
  own_font_ = own_bold_font_ = false;
  fonts_ready_ = false;
}

int TerminalRenderer::colsForWidth(int width) const {
  return std::max(1, width / cell_w_);
}

int TerminalRenderer::rowsForHeight(int height) const {
  return std::max(1, height / cell_h_);
}

TerminalRenderer::CellSource TerminalRenderer::cellAt(
    TerminalEmulator& emu, int row, int col, int scrollback_offset) const {
  CellSource out;
  size_t sb = emu.scrollbackCount();
  long combined = static_cast<long>(sb) - static_cast<long>(scrollback_offset) +
                  static_cast<long>(row);
  if (combined < 0) return out;
  if (static_cast<size_t>(combined) < sb) {
    const auto& line = emu.scrollbackLine(static_cast<size_t>(combined));
    if (col < static_cast<int>(line.cells.size())) {
      out.cell = line.cells[col];
      out.valid = true;
    } else {
      out.cell.width = 1;
      out.valid = true;
    }
    return out;
  }
  int screen_row = static_cast<int>(static_cast<size_t>(combined) - sb);
  VTermScreenCell cell{};
  if (emu.getCell(screen_row, col, cell)) {
    out.cell = cell;
    out.valid = true;
  } else {
    out.cell.width = 1;
    out.valid = true;
  }
  return out;
}

bool TerminalRenderer::inSelection(const Selection& sel, int row, int col) const {
  if (!sel.active) return false;
  if (row < sel.first_row() || row > sel.last_row()) return false;
  if (row == sel.first_row() && col < sel.first_col()) return false;
  if (row == sel.last_row() && col > sel.last_col()) return false;
  return true;
}

void TerminalRenderer::drawBackground(const CellSource& src, int row, int col,
                                      const Selection& sel, bool is_cursor,
                                      bool cursor_on) {
  if (!src.valid) return;
  const VTermScreenCell& cell = src.cell;
  bool reverse = cell.attrs.reverse;
  bool default_bg = isDefaultBg(cell.bg);
  bool default_fg = isDefaultFg(cell.fg);

  uint8_t br = kDefaultBgR, bg = kDefaultBgG, bb = kDefaultBgB;
  if (!default_bg) {
    TerminalEmulator::colorToRgb(cell.bg, false, br, bg, bb);
  }
  uint8_t fr = kDefaultR, fg = kDefaultG, fb = kDefaultB;
  if (!default_fg) {
    TerminalEmulator::colorToRgb(cell.fg, true, fr, fg, fb);
  }
  if (reverse) {
    std::swap(br, fr);
    std::swap(bg, fg);
    std::swap(bb, fb);
  }

  bool selected = inSelection(sel, row, col);
  if (selected) {
    br = static_cast<uint8_t>(br * 0.35 + 38 * 0.65);
    bg = static_cast<uint8_t>(bg * 0.35 + 79 * 0.65);
    bb = static_cast<uint8_t>(bb * 0.35 + 120 * 0.65);
  }

  bool draw_bg = !default_bg || selected || is_cursor;
  if (draw_bg) {
    if (is_cursor && cursor_on) {
      // Cursor block uses the foreground colour; glyph is drawn inverted.
      DrawRectangle(col * cell_w_, row * cell_h_, cell_w_ * (cell.width == 2 ? 2 : 1),
                    cell_h_, rgb(fr, fg, fb));
    } else {
      DrawRectangle(col * cell_w_, row * cell_h_,
                    cell_w_ * (cell.width == 2 ? 2 : 1), cell_h_,
                    rgb(br, bg, bb));
    }
  }
}

void TerminalRenderer::drawGlyph(const CellSource& src, int row, int col,
                                 bool is_cursor, bool cursor_on) {
  if (!src.valid) return;
  const VTermScreenCell& cell = src.cell;
  if (cell.attrs.conceal) return;
  if (cell.chars[0] == 0xFFFFFFFFu || cell.chars[0] == 0) return;

  bool reverse = cell.attrs.reverse;
  bool default_bg = isDefaultBg(cell.bg);
  bool default_fg = isDefaultFg(cell.fg);
  uint8_t fr = kDefaultR, fg = kDefaultG, fb = kDefaultB;
  if (!default_fg) TerminalEmulator::colorToRgb(cell.fg, true, fr, fg, fb);
  uint8_t br = kDefaultBgR, bg = kDefaultBgG, bb = kDefaultBgB;
  if (!default_bg) TerminalEmulator::colorToRgb(cell.bg, false, br, bg, bb);
  if (reverse) {
    std::swap(fr, br);
    std::swap(fg, bg);
    std::swap(fb, bb);
  }
  if (is_cursor && cursor_on) {
    // Invert against the cursor block.
    std::swap(fr, br);
    std::swap(fg, bg);
    std::swap(fb, bb);
  }

  const Font& f = cell.attrs.bold ? bold_font_ : font_;
  int y = row * cell_h_ + std::max(0, (cell_h_ - font_size_) / 2);
  int x = col * cell_w_;
  for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i] != 0xFFFFFFFFu &&
       cell.chars[i] != 0; ++i) {
    DrawTextCodepoint(f, cell.chars[i], Vector2{static_cast<float>(x),
                                                static_cast<float>(y)},
                      font_size_, rgb(fr, fg, fb));
  }
  if (cell.attrs.underline != VTERM_UNDERLINE_OFF) {
    DrawRectangle(x, row * cell_h_ + cell_h_ - 2, cell_w_, 1, rgb(fr, fg, fb));
  }
  if (cell.attrs.strike) {
    DrawRectangle(x, row * cell_h_ + cell_h_ / 2, cell_w_, 1, rgb(fr, fg, fb));
  }
}

void TerminalRenderer::render(TerminalEmulator& emu, int scrollback_offset,
                              const Selection& selection, bool cursor_visible,
                              double now) {
  if (!fonts_ready_) return;

  const int width = GetScreenWidth();
  const int height = GetScreenHeight();
  const int cols = colsForWidth(width);
  const int rows = rowsForHeight(height);

  DrawRectangle(0, 0, width, height, rgb(kDefaultBgR, kDefaultBgG, kDefaultBgB));

  VTermPos cursor_pos{};
  vterm_state_get_cursorpos(vterm_obtain_state(emu.vterm()), &cursor_pos);
  const bool cursor_on = cursor_visible && scrollback_offset == 0;
  const bool blink_on = std::fmod(now, 1.0) < 0.55;

  // Pass 1: backgrounds (including selection and cursor block).
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols;) {
      CellSource src = cellAt(emu, row, col, scrollback_offset);
      bool is_cursor = cursor_on && blink_on && row == cursor_pos.row &&
                       col == cursor_pos.col;
      drawBackground(src, row, col, selection, is_cursor, cursor_on && blink_on);
      int step = (src.valid && src.cell.width == 2) ? 2 : 1;
      col += step;
    }
  }

  // Pass 2: glyphs.
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols;) {
      CellSource src = cellAt(emu, row, col, scrollback_offset);
      bool is_cursor = cursor_on && blink_on && row == cursor_pos.row &&
                       col == cursor_pos.col;
      if (src.valid && src.cell.width != 0) {
        drawGlyph(src, row, col, is_cursor, cursor_on && blink_on);
      }
      int step = (src.valid && src.cell.width == 2) ? 2 : 1;
      col += step;
    }
  }

  // Non-blinking cursor shapes (underline / bar) are always visible.
  if (cursor_on && !blink_on) {
    // Draw a faint outline so the caret remains locatable while blinking off.
    DrawRectangleLinesEx(Rectangle{static_cast<float>(cursor_pos.col * cell_w_),
                                   static_cast<float>(cursor_pos.row * cell_h_),
                                   static_cast<float>(cell_w_),
                                   static_cast<float>(cell_h_)},
                         1.0f, Color{80, 80, 80, 120});
  }
}

}  // namespace term