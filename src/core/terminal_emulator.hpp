#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "vterm.h"

namespace term {

// One saved screen line (scrollback). Cells are stored with their original
// width so wide characters survive a terminal resize.
struct ScrollbackLine {
  std::vector<VTermScreenCell> cells;
};

// RAII wrapper around libvterm. Owns the VTerm/VTermScreen pair, installs the
// screen callbacks and maintains a bounded scrollback ring buffer.
class TerminalEmulator {
 public:
  TerminalEmulator(uint16_t cols, uint16_t rows,
                   size_t max_scrollback = 10000);
  ~TerminalEmulator();

  TerminalEmulator(const TerminalEmulator&) = delete;
  TerminalEmulator& operator=(const TerminalEmulator&) = delete;

  bool valid() const { return vt_ != nullptr; }

  void setSize(uint16_t cols, uint16_t rows);
  uint16_t cols() const { return cols_; }
  uint16_t rows() const { return rows_; }

  // Feed raw PTY bytes into the parser and flush pending screen updates.
  void feed(const uint8_t* data, size_t bytes);

  // Keyboard output produced by libvterm (UTF-8 escape sequences) is sent
  // here, normally wired to IPtyProcess::write().
  void setOutputSink(std::function<void(const char*, size_t)> sink);

  VTerm* vterm() const { return vt_; }
  VTermScreen* screen() const { return screen_; }

  // Fills `out` with the cell at (row, col). Returns false when out of range.
  bool getCell(int row, int col, VTermScreenCell& out) const;

  size_t scrollbackCount() const { return scrollback_.size(); }
  const ScrollbackLine& scrollbackLine(size_t index) const {
    return scrollback_[index];
  }
  void clearScrollback() { scrollback_.clear(); }

  // Extract plain UTF-8 text for the given inclusive cell range. Coordinates
  // may be in screen space only (selection is clamped to the visible screen).
  std::string textRange(int first_row, int first_col, int last_row,
                        int last_col) const;

  bool takeBell() {
    bool b = bell_;
    bell_ = false;
    return b;
  }

  // libvterm screen callbacks (public so the static table can reference them).
  static int onDamage(VTermRect rect, void* user);
  static int onMoveRect(VTermRect dest, VTermRect src, void* user);
  static int onMoveCursor(VTermPos pos, VTermPos oldpos, int visible,
                          void* user);
  static int onSetTermProp(VTermProp prop, VTermValue* val, void* user);
  static int onBell(void* user);
  static int onSbPushLine(int cols, const VTermScreenCell* cells, void* user);
  static int onSbPopLine(int cols, VTermScreenCell* cells, void* user);

  // Screen colours, exposed for the renderer.
  static void colorToRgb(const VTermColor& color, bool default_fg,
                         uint8_t& r, uint8_t& g, uint8_t& b);

 private:
  void pushLine(int cols, const VTermScreenCell* cells);
  static void appendUtf8(std::string& out, uint32_t cp);

  VTerm* vt_ = nullptr;
  VTermScreen* screen_ = nullptr;
  uint16_t cols_ = 0;
  uint16_t rows_ = 0;
  size_t max_scrollback_ = 0;
  std::deque<ScrollbackLine> scrollback_;
  std::function<void(const char*, size_t)> output_sink_;
  bool bell_ = false;
  bool initialized_ = false;
};

}  // namespace term