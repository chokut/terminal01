#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace term {

// Platform-agnostic child-process + pseudo-terminal abstraction.
// Implementations live in pty_linux.cpp / pty_windows.cpp and are the only
// translation units allowed to include <unistd.h> or <windows.h>.
class IPtyProcess {
 public:
  virtual ~IPtyProcess() = default;

  virtual bool spawn(const std::vector<std::string>& args, uint16_t cols,
                     uint16_t rows) = 0;
  virtual ptrdiff_t read(uint8_t* buffer, size_t max_bytes) = 0;
  virtual ptrdiff_t write(const uint8_t* data, size_t bytes) = 0;
  virtual void resize(uint16_t cols, uint16_t rows) = 0;
  virtual bool is_alive() const = 0;
};

// Factory implemented by the platform layer.
IPtyProcess* createPtyProcess();

// Default interactive shell for the host platform ($SHELL / %COMSPEC%).
const char* defaultShell();

}  // namespace term