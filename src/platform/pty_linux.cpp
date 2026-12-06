#include "pty_process.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace term {

namespace {

class PtyLinux final : public IPtyProcess {
 public:
  ~PtyLinux() override { closeAll(); }

  bool spawn(const std::vector<std::string>& args, uint16_t cols,
             uint16_t rows) override {
    if (master_fd_ >= 0 || args.empty()) return false;

    struct winsize ws {};
    ws.ws_col = cols;
    ws.ws_row = rows;

    int slave = -1;
    if (openpty(&master_fd_, &slave, nullptr, nullptr, &ws) < 0) return false;

    pid_ = fork();
    if (pid_ < 0) {
      close(master_fd_);
      master_fd_ = -1;
      close(slave);
      return false;
    }
    if (pid_ == 0) {
      // Child: become session leader and attach the controlling terminal.
      close(master_fd_);
      setsid();
      ioctl(slave, TIOCSCTTY, 0);
      dup2(slave, STDIN_FILENO);
      dup2(slave, STDOUT_FILENO);
      dup2(slave, STDERR_FILENO);
      if (slave > STDERR_FILENO) close(slave);

      setenv("TERM", "xterm-256color", 1);
      setenv("COLORTERM", "truecolor", 1);

      std::vector<char*> argv;
      argv.reserve(args.size() + 1);
      for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }

    // Parent.
    close(slave);
    int flags = fcntl(master_fd_, F_GETFL, 0);
    if (flags >= 0) fcntl(master_fd_, F_SETFL, flags | O_NONBLOCK);
    alive_ = true;
    return true;
  }

  ptrdiff_t read(uint8_t* buffer, size_t max_bytes) override {
    if (master_fd_ < 0 || max_bytes == 0) return -1;
    size_t total = 0;
    while (total < max_bytes) {
      ssize_t n = ::read(master_fd_, buffer + total, max_bytes - total);
      if (n > 0) {
        total += static_cast<size_t>(n);
        continue;
      }
      if (n == 0) break;  // EOF
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) break;
      return total > 0 ? static_cast<ptrdiff_t>(total) : -1;
    }
    return static_cast<ptrdiff_t>(total);
  }

  ptrdiff_t write(const uint8_t* data, size_t bytes) override {
    if (master_fd_ < 0 || bytes == 0) return -1;
    size_t total = 0;
    while (total < bytes) {
      ssize_t n = ::write(master_fd_, data + total, bytes - total);
      if (n > 0) {
        total += static_cast<size_t>(n);
        continue;
      }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
      break;
    }
    return static_cast<ptrdiff_t>(total);
  }

  void resize(uint16_t cols, uint16_t rows) override {
    if (master_fd_ < 0) return;
    struct winsize ws {};
    ws.ws_col = cols;
    ws.ws_row = rows;
    ioctl(master_fd_, TIOCSWINSZ, &ws);
  }

  bool is_alive() const override {
    if (!alive_) return false;
    int status = 0;
    pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == pid_) {
      alive_ = false;
      return false;
    }
    if (r < 0 && errno != EINTR) {
      alive_ = false;
      return false;
    }
    return true;
  }

 private:
  void closeAll() {
    if (alive_ && pid_ > 0) {
      kill(pid_, SIGHUP);
      for (int i = 0; i < 50; ++i) {
        int status = 0;
        if (waitpid(pid_, &status, WNOHANG) == pid_) break;
        usleep(10000);
      }
      if (alive_) {
        kill(pid_, SIGKILL);
        waitpid(pid_, nullptr, 0);
      }
      alive_ = false;
    }
    if (master_fd_ >= 0) {
      close(master_fd_);
      master_fd_ = -1;
    }
  }

  int master_fd_ = -1;
  pid_t pid_ = -1;
  mutable bool alive_ = false;
};

}  // namespace

IPtyProcess* createPtyProcess() { return new PtyLinux(); }

const char* defaultShell() {
  const char* shell = std::getenv("SHELL");
  return (shell && *shell) ? shell : "/bin/sh";
}

}  // namespace term