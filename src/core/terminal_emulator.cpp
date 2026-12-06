#include "terminal_emulator.hpp"

#include <algorithm>
#include <cstring>

namespace term {

namespace {

constexpr VTermScreenCallbacks kCallbacks = {
    .damage = TerminalEmulator::onDamage,
    .moverect = TerminalEmulator::onMoveRect,
    .movecursor = TerminalEmulator::onMoveCursor,
    .settermprop = TerminalEmulator::onSetTermProp,
    .bell = TerminalEmulator::onBell,
    .sb_pushline = TerminalEmulator::onSbPushLine,
    .sb_popline = TerminalEmulator::onSbPopLine,
};

}  // namespace

TerminalEmulator::TerminalEmulator(uint16_t cols, uint16_t rows,
                                   size_t max_scrollback)
    : cols_(cols), rows_(rows), max_scrollback_(max_scrollback) {
  vt_ = vterm_new(rows, cols);
  if (!vt_) return;
  vterm_set_utf8(vt_, 1);
  VTermValue cursor_shape{};
  cursor_shape.number = VTERM_PROP_CURSORSHAPE_BLOCK;
  vterm_state_set_termprop(vterm_obtain_state(vt_), VTERM_PROP_CURSORSHAPE,
                           &cursor_shape);
  screen_ = vterm_obtain_screen(vt_);
  vterm_screen_set_callbacks(screen_, &kCallbacks, this);
  vterm_screen_reset(screen_, 1);
  initialized_ = true;
}

TerminalEmulator::~TerminalEmulator() {
  if (vt_) vterm_free(vt_);
}

void TerminalEmulator::setOutputSink(
    std::function<void(const char*, size_t)> sink) {
  output_sink_ = std::move(sink);
  if (!vt_) return;
  vterm_output_set_callback(vt_, [](const char* s, size_t len, void* user) {
    auto* self = static_cast<TerminalEmulator*>(user);
    if (self->output_sink_) self->output_sink_(s, len);
  }, this);
}

void TerminalEmulator::setSize(uint16_t cols, uint16_t rows) {
  if (!vt_ || (cols == cols_ && rows == rows_)) return;
  cols_ = cols;
  rows_ = rows;
  vterm_set_size(vt_, rows, cols);
}

void TerminalEmulator::feed(const uint8_t* data, size_t bytes) {
  if (!vt_ || !data || bytes == 0) return;
  vterm_input_write(vt_, reinterpret_cast<const char*>(data), bytes);
}

bool TerminalEmulator::getCell(int row, int col, VTermScreenCell& out) const {
  if (!screen_ || row < 0 || col < 0 || row >= rows_ || col >= cols_) {
    return false;
  }
  return vterm_screen_get_cell(screen_, VTermPos{row, col}, &out) == 1;
}

int TerminalEmulator::onDamage(VTermRect, void*) { return 1; }

int TerminalEmulator::onMoveRect(VTermRect, VTermRect, void*) {
  return 1;
}

int TerminalEmulator::onMoveCursor(VTermPos, VTermPos, int, void*) {
  return 1;
}

int TerminalEmulator::onSetTermProp(VTermProp, VTermValue*, void*) {
  return 1;
}

int TerminalEmulator::onBell(void* user) {
  static_cast<TerminalEmulator*>(user)->bell_ = true;
  return 1;
}

int TerminalEmulator::onSbPushLine(int cols, const VTermScreenCell* cells,
                                   void* user) {
  static_cast<TerminalEmulator*>(user)->pushLine(cols, cells);
  return 1;
}

int TerminalEmulator::onSbPopLine(int, VTermScreenCell*, void*) { return 0; }

void TerminalEmulator::pushLine(int cols, const VTermScreenCell* cells) {
  ScrollbackLine line;
  line.cells.assign(cells, cells + cols);
  scrollback_.push_back(std::move(line));
  while (scrollback_.size() > max_scrollback_) scrollback_.pop_front();
}

void TerminalEmulator::appendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string TerminalEmulator::textRange(int first_row, int first_col,
                                        int last_row, int last_col) const {
  std::string out;
  if (!screen_) return out;
  if (first_row > last_row) {
    std::swap(first_row, last_row);
    std::swap(first_col, last_col);
  }
  first_row = std::max(first_row, 0);
  last_row = std::min(last_row, rows_ - 1);
  for (int row = first_row; row <= last_row; ++row) {
    int begin = (row == first_row) ? std::max(first_col, 0) : 0;
    int end = (row == last_row) ? std::min(last_col, cols_ - 1) : cols_ - 1;
    for (int col = begin; col <= end; ++col) {
      VTermScreenCell cell{};
      if (!getCell(row, col, cell)) continue;
      // Empty cells (including the continuation of a wide glyph) use the
      // invalid-codepoint sentinel.
      if (cell.chars[0] == 0xFFFFFFFFu || cell.chars[0] == 0) continue;
      for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL &&
           cell.chars[i] != 0xFFFFFFFFu && cell.chars[i] != 0; ++i) {
        appendUtf8(out, cell.chars[i]);
      }
      if (cell.width == 2 && col + 1 <= end) col++;
    }
    if (row != last_row) out.push_back('\n');
  }
  return out;
}

void TerminalEmulator::colorToRgb(const VTermColor& color, bool default_fg,
                                  uint8_t& r, uint8_t& g, uint8_t& b) {
  if (color.type & VTERM_COLOR_DEFAULT_MASK) {
    if (default_fg) {
      r = 216;
      g = 216;
      b = 216;
    } else {
      r = 30;
      g = 30;
      b = 30;
    }
    return;
  }
  if (!VTERM_COLOR_IS_INDEXED(&color)) {
    r = color.rgb.red;
    g = color.rgb.green;
    b = color.rgb.blue;
    return;
  }
  if (VTERM_COLOR_IS_INDEXED(&color)) {
    uint8_t idx = color.indexed.idx;
    if (idx < 16) {
      static const uint8_t base[16][3] = {
          {0, 0, 0},       {205, 0, 0},     {0, 205, 0},     {205, 205, 0},
          {0, 0, 238},     {205, 0, 205},   {0, 205, 205},   {229, 229, 229},
          {127, 127, 127}, {255, 0, 0},     {0, 255, 0},     {255, 255, 0},
          {92, 92, 255},   {255, 0, 255},   {0, 255, 255},   {255, 255, 255}};
      r = base[idx][0];
      g = base[idx][1];
      b = base[idx][2];
      return;
    }
    if (idx >= 232) {
      uint8_t v = static_cast<uint8_t>(8 + (idx - 232) * 10);
      r = g = b = v;
      return;
    }
    idx -= 16;
    static const uint8_t levels[6] = {0, 95, 135, 175, 215, 255};
    r = levels[(idx / 36) % 6];
    g = levels[(idx / 6) % 6];
    b = levels[idx % 6];
    return;
  }
}

}  // namespace term