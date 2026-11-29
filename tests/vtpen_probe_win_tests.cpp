// Tests for vtpen_probe_win.h: the console's key records turned into text, and the probe
// against a pretend terminal on a thread, over pipes. Windows only. Build and run: m.bat test

#include <fcntl.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>

#include "vtpen_probe_win.h"

using namespace vtpen;
using Clock = std::chrono::steady_clock;

static int failures = 0;
#define CHECK(cond)                                                       \
  do {                                                                    \
    if (!(cond)) {                                                        \
      printf("FAIL line %d: %s\n", __LINE__, #cond);                      \
      failures++;                                                         \
    }                                                                     \
  } while (0)

static const std::string E = "\x1b";
static const std::string WT_NO_CPR = E + "[>0;10;1c" + E + "[8;40;110t" + E + "[4;800;1100t" + E + "[6;20;10t" + E + "[?61;4;6c";

static INPUT_RECORD key(wchar_t ch, bool down = true, WORD repeat = 1) {
  INPUT_RECORD r{};
  r.EventType = KEY_EVENT;
  r.Event.KeyEvent.bKeyDown = down ? TRUE : FALSE;
  r.Event.KeyEvent.wRepeatCount = repeat;
  r.Event.KeyEvent.uChar.UnicodeChar = ch;
  return r;
}

static void test_records() {
  using probe_win_detail::records_to_utf8;
  {  // plain characters, key-ups and other events ignored, repeat counts
    INPUT_RECORD r[6] = {key(L'a'), key(L'a', false), key(L'b', true, 3), key(0), key(0x1b), {}};
    r[5].EventType = FOCUS_EVENT;
    std::string out;
    wchar_t high = 0;
    records_to_utf8(r, 6, out, high);
    CHECK(out == "abbb\x1b");
  }
  {  // UTF-8, and a surrogate pair cut between two batches
    INPUT_RECORD a[2] = {key(0x00e9), key(0xD83D)};
    INPUT_RECORD b[1] = {key(0xDE00)};
    std::string out;
    wchar_t high = 0;
    records_to_utf8(a, 2, out, high);
    records_to_utf8(b, 1, out, high);
    CHECK(out == "\xc3\xa9\xf0\x9f\x98\x80");
  }
  {  // a lone low surrogate is dropped
    INPUT_RECORD a[2] = {key(0xDE00), key(L'x')};
    std::string out;
    wchar_t high = 0;
    records_to_utf8(a, 2, out, high);
    CHECK(out == "x");
  }
}

// Reads what the program writes until the last question (ESC [ c) has arrived.
static std::string read_questions(HANDLE h, int timeout_ms = 3000) {
  std::string got;
  const auto end = Clock::now() + std::chrono::milliseconds(timeout_ms);
  while (Clock::now() < end) {
    char b[512];
    DWORD n = 0;
    if (!ReadFile(h, b, sizeof b, &n, nullptr) || n == 0) break;
    got.append(b, n);
    if (got.size() >= 3 && got.compare(got.size() - 3, 3, "\x1b[c") == 0) break;
  }
  return got;
}

static void put(HANDLE h, const std::string& s) {
  DWORD n = 0;
  WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &n, nullptr);
}

// Runs the probe against a pretend terminal on pipes; `behave` gets the pipe it writes to and what it was asked.
static Capabilities probe_over_pipes(const std::function<void(HANDLE to_prog, const std::string& asked)>& behave, int timeout_ms,
                                     std::string* typed = nullptr, long long* probe_ms = nullptr) {
  HANDLE to_r, to_w, from_r, from_w;
  if (!CreatePipe(&to_r, &to_w, nullptr, 0) || !CreatePipe(&from_r, &from_w, nullptr, 0)) { printf("pipe failed\n"); exit(1); }
  const int in_fd = _open_osfhandle(reinterpret_cast<intptr_t>(to_r), _O_RDONLY | _O_BINARY);
  const int out_fd = _open_osfhandle(reinterpret_cast<intptr_t>(from_w), _O_WRONLY | _O_BINARY);
  std::thread fake([&] {
    const std::string asked = read_questions(from_r);
    behave(to_w, asked);
  });
  const auto t0 = Clock::now();
  Capabilities c = probe_terminal(in_fd, out_fd, timeout_ms, false, typed);
  if (probe_ms) *probe_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
  _close(out_fd);           // the pretend terminal's read ends
  fake.join();
  _close(in_fd);
  CloseHandle(to_w);
  CloseHandle(from_r);
  return c;
}

static void test_pipes() {
  {  // a terminal like Windows Terminal: Sixel, the cell size from the answers
    long long ms = 0;
    const Capabilities c = probe_over_pipes([](HANDLE to, const std::string& asked) {
      CHECK(asked.size() >= 3 && asked.compare(asked.size() - 3, 3, "\x1b[c") == 0);
      put(to, WT_NO_CPR);
    }, 2000, nullptr, &ms);
    CHECK(c.answered && c.usable());
    CHECK(c.cell_w == 10 && c.cell_h == 20);
    CHECK(ms < 1500);       // it stops at the last answer, not at the time limit
  }
  {  // the answers in pieces, with keys typed in between
    std::string typed;
    const Capabilities c = probe_over_pipes([](HANDLE to, const std::string&) {
      put(to, "hi");
      put(to, WT_NO_CPR.substr(0, 7));
      Sleep(30);
      put(to, WT_NO_CPR.substr(7));
    }, 2000, &typed);
    CHECK(c.answered && c.usable());
    CHECK(typed == "hi");
  }
  {  // no answer at all: it gives up when the time is up
    long long ms = 0;
    const Capabilities c = probe_over_pipes([](HANDLE, const std::string&) {}, 200, nullptr, &ms);
    CHECK(!c.usable());
    CHECK(ms >= 150 && ms < 1500);
  }
}

int main() {
  test_records();
  test_pipes();
  if (failures) { printf("%d FAILED\n", failures); return 1; }
  printf("vtpen_probe_win_tests: all passed\n");
  return 0;
}
