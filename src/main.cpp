#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "raylib.h"

#include "core/input_encoder.hpp"
#include "core/terminal_emulator.hpp"
#include "platform/pty_process.hpp"
#include "render/terminal_renderer.hpp"

namespace {

FILE* g_log = nullptr;

void logOpen() {
  std::string path = std::string(GetApplicationDirectory()) + "/ssh_term.log";
  g_log = std::fopen(path.c_str(), "a");
}

void logClose() {
  if (g_log) {
    std::fclose(g_log);
    g_log = nullptr;
  }
}

void logLine(const char* fmt, ...) {
  if (!g_log) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fputc('\n', g_log);
  std::fflush(g_log);
}

struct Options {
  std::string host;
  std::string user;
  std::string port;
  std::string identity;
  bool local = false;
  int font_size = 18;
};

void printUsage(const char* argv0) {
  std::fprintf(stderr,
               "Usage: %s [user@]host [-p port] [-i identity] [--local] "
               "[--font-size N]\n"
               "  --local      run the local shell instead of ssh\n",
               argv0);
}

bool parseArgs(int argc, char** argv, Options& opt) {
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--local") {
      opt.local = true;
    } else if (arg == "--font-size" && i + 1 < argc) {
      opt.font_size = std::atoi(argv[++i]);
    } else if (arg == "-p" && i + 1 < argc) {
      opt.port = argv[++i];
    } else if (arg == "-i" && i + 1 < argc) {
      opt.identity = argv[++i];
    } else if (arg == "-h" || arg == "--help") {
      printUsage(argv[0]);
      return false;
    } else if (!arg.empty() && arg[0] == '-') {
      std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
      printUsage(argv[0]);
      return false;
    } else if (opt.host.empty()) {
      std::string target = arg;
      size_t at = target.rfind('@');
      if (at != std::string::npos) {
        opt.user = target.substr(0, at);
        opt.host = target.substr(at + 1);
      } else {
        opt.host = target;
      }
    }
  }
  return true;
}

std::vector<std::string> buildArgs(const Options& opt) {
  std::vector<std::string> args;
  if (opt.local || opt.host.empty()) {
    args.push_back(term::defaultShell());
    return args;
  }
  args.push_back("ssh");
  if (!opt.port.empty()) {
    args.push_back("-p");
    args.push_back(opt.port);
  }
  if (!opt.identity.empty()) {
    args.push_back("-i");
    args.push_back(opt.identity);
  }
  std::string target;
  if (!opt.user.empty()) {
    target += opt.user;
    target += '@';
  }
  target += opt.host;
  args.push_back(target);
  return args;
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  if (!parseArgs(argc, argv, opt)) return 1;

  SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
  InitWindow(1280, 800, "ssh_term");
  SetExitKey(KEY_NULL);
  SetWindowFocused();
  logOpen();
  logLine("start");
  SetWindowMinSize(320, 240);

  logLine("renderer init font_size=%d", opt.font_size);
  term::TerminalRenderer renderer;
  if (!renderer.init(opt.font_size)) {
    std::fprintf(stderr, "Failed to initialise renderer/font\n");
    CloseWindow();
    return 1;
  }

  const int cols = renderer.colsForWidth(GetScreenWidth());
  const int rows = renderer.rowsForHeight(GetScreenHeight());
  logLine("grid %dx%d cell=%dx%d", cols, rows, renderer.cellWidth(),
          renderer.cellHeight());

  term::TerminalEmulator emu(static_cast<uint16_t>(cols),
                             static_cast<uint16_t>(rows),
                             TERM_SCROLLBACK_LINES);
  if (!emu.valid()) {
    std::fprintf(stderr, "Failed to create terminal emulator\n");
    renderer.shutdown();
    CloseWindow();
    return 1;
  }

  term::IPtyProcess* pty = term::createPtyProcess();
  std::vector<std::string> args = buildArgs(opt);
  std::string argline;
  for (const auto& a : args) argline += (argline.empty() ? "" : " ") + a;
  logLine("spawn: %s", argline.c_str());
  if (!pty->spawn(args, static_cast<uint16_t>(cols),
                  static_cast<uint16_t>(rows))) {
    logLine("spawn FAILED");
    std::fprintf(stderr, "Failed to spawn child process\n");
    delete pty;
    renderer.shutdown();
    CloseWindow();
    return 1;
  }

  emu.setOutputSink([pty](const char* data, size_t len) {
    pty->write(reinterpret_cast<const uint8_t*>(data), len);
  });

  term::InputEncoder encoder(emu.vterm());
  encoder.setPasteHandler([&encoder](const std::string& text) {
    encoder.feedPaste(text);
  });

  term::Selection selection;
  bool mouse_down = false;
  int scrollback_offset = 0;
  bool cursor_visible = true;
  double bell_time = -1.0;
  uint8_t read_buf[32768];
  int idle_reads = 0;
  int frame = 0;

  while (!WindowShouldClose()) {
    // ---- PTY -> parser -------------------------------------------------
    ptrdiff_t got = pty->read(read_buf, sizeof(read_buf));
    if (got > 0) {
      emu.feed(read_buf, static_cast<size_t>(got));
    }
    if (frame < 5 || frame % 60 == 0) {
      logLine("frame %d got=%td alive=%d close=%d sb=%zu", frame, got,
              pty->is_alive() ? 1 : 0, WindowShouldClose() ? 1 : 0,
              emu.scrollbackCount());
    }

    // ---- resize --------------------------------------------------------
    int new_cols = renderer.colsForWidth(GetScreenWidth());
    int new_rows = renderer.rowsForHeight(GetScreenHeight());
    if (new_cols != emu.cols() || new_rows != emu.rows()) {
      emu.setSize(static_cast<uint16_t>(new_cols),
                  static_cast<uint16_t>(new_rows));
      pty->resize(static_cast<uint16_t>(new_cols),
                  static_cast<uint16_t>(new_rows));
      selection.active = false;
    }

    // ---- keyboard ------------------------------------------------------
    encoder.poll();
    if (frame < 5 || frame % 60 == 0) {
      logLine("input key=%d chars=%d focused=%d", encoder.lastKey(),
              encoder.charCount(), IsWindowFocused() ? 1 : 0);
    }

    // ---- scrollback ----------------------------------------------------
    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) {
      int max_offset = static_cast<int>(emu.scrollbackCount());
      scrollback_offset -= static_cast<int>(wheel) * 3;
      scrollback_offset = std::max(0, std::min(max_offset, scrollback_offset));
    }
    if (IsKeyPressed(KEY_HOME) && IsKeyDown(KEY_LEFT_SHIFT)) {
      scrollback_offset = static_cast<int>(emu.scrollbackCount());
    }

    // ---- mouse selection ----------------------------------------------
    Vector2 mouse = GetMousePosition();
    int mcol = static_cast<int>(mouse.x) / renderer.cellWidth();
    int mrow = static_cast<int>(mouse.y) / renderer.cellHeight();
    mcol = std::max(0, std::min(emu.cols() - 1, mcol));
    mrow = std::max(0, std::min(emu.rows() - 1, mrow));

    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
      mouse_down = true;
      selection.active = true;
      selection.anchor_row = selection.focus_row = mrow;
      selection.anchor_col = selection.focus_col = mcol;
      scrollback_offset = 0;
    } else if (mouse_down && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
      selection.focus_row = mrow;
      selection.focus_col = mcol;
    } else if (mouse_down && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
      mouse_down = false;
      selection.focus_row = mrow;
      selection.focus_col = mcol;
      std::string text = emu.textRange(selection.first_row(),
                                       selection.first_col(),
                                       selection.last_row(),
                                       selection.last_col());
      if (!text.empty()) SetClipboardText(text.c_str());
    }

    if (emu.takeBell()) bell_time = GetTime();

    // ---- draw ----------------------------------------------------------
    cursor_visible = std::fmod(GetTime(), 1.0) < 0.55;
    BeginDrawing();
    ClearBackground(Color{30, 30, 30, 255});
    renderer.render(emu, scrollback_offset, selection, cursor_visible,
                    GetTime());
    if (bell_time > 0.0 && GetTime() - bell_time < 0.12) {
      DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(),
                    Color{255, 255, 255, 40});
    }
    EndDrawing();

    if (!pty->is_alive()) {
      idle_reads = (got <= 0) ? idle_reads + 1 : 0;
      if (idle_reads > 8) {
        logLine("break: child exited idle=%d", idle_reads);
        break;
      }
    } else {
      idle_reads = 0;
    }
    ++frame;
  }

  logLine("exit");
  delete pty;
  renderer.shutdown();
  logClose();
  CloseWindow();
  return 0;
}