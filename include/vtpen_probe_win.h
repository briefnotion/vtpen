// vtpen probe, the easy way on Windows: asks the terminal and reads the answer.
//
//   vtpen::Capabilities c = vtpen::probe_terminal();   // uses stdin and stdout
//   if (c.usable()) { ... }
//
// The same as vtpen_probe_posix.h, for the Windows console (Windows 10 or later,
// best in Windows Terminal). While it waits, the console input is put in
// virtual-terminal mode, so the terminal's answers arrive as characters, and the
// output is made to understand escape codes; both are put back afterwards. Keys
// typed during that moment are read along with the answers: they are dropped unless
// you pass `typed`, which then receives them (in order) to hand on to the program.
// If the input is a pipe rather than the console, it is read as it comes.
//
// The file descriptors are the C runtime's (0 and 1 are stdin and stdout), as on Unix.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>

#include <algorithm>
#include <chrono>
#include <string>

#include "vtpen_probe.h"

#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

namespace vtpen {

namespace probe_win_detail {

inline void append_utf8(std::string& out, unsigned cp) {
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// The characters in a batch of console input records (key presses only), as UTF-8.
// `high` keeps the first half of a surrogate pair that was cut off at the end of a batch.
inline void records_to_utf8(const INPUT_RECORD* rec, DWORD count, std::string& out, wchar_t& high) {
  for (DWORD i = 0; i < count; i++) {
    if (rec[i].EventType != KEY_EVENT) continue;
    const KEY_EVENT_RECORD& k = rec[i].Event.KeyEvent;
    if (!k.bKeyDown) continue;
    const wchar_t ch = k.uChar.UnicodeChar;
    if (ch == 0) continue;
    for (WORD r = 0; r < std::max<WORD>(k.wRepeatCount, 1); r++) {
      if (ch >= 0xD800 && ch < 0xDC00) { high = ch; continue; }
      if (ch >= 0xDC00 && ch < 0xE000) {
        if (high) append_utf8(out, 0x10000u + ((static_cast<unsigned>(high) - 0xD800u) << 10) + (static_cast<unsigned>(ch) - 0xDC00u));
        high = 0;
        continue;
      }
      high = 0;
      append_utf8(out, static_cast<unsigned>(ch));
    }
  }
}

}  // namespace probe_win_detail

inline Capabilities probe_terminal(int in_fd = 0, int out_fd = 1, int timeout_ms = 1000, bool cursor_test = false, std::string* typed = nullptr) {
  const HANDLE hin = reinterpret_cast<HANDLE>(_get_osfhandle(in_fd));
  const HANDLE hout = reinterpret_cast<HANDLE>(_get_osfhandle(out_fd));
  if (hin == INVALID_HANDLE_VALUE || hout == INVALID_HANDLE_VALUE) return Capabilities{};

  DWORD in_saved = 0, out_saved = 0;
  const bool in_console = GetConsoleMode(hin, &in_saved) != 0;
  const bool out_console = GetConsoleMode(hout, &out_saved) != 0;
  if (in_console) SetConsoleMode(hin, ENABLE_VIRTUAL_TERMINAL_INPUT);      // raw: no line editing, no echo, no Ctrl-C handling
  if (out_console) SetConsoleMode(hout, out_saved | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);

  std::string reply;
  const std::string q = Probe::questions(cursor_test);
  bool sent = true;
  for (size_t done = 0; done < q.size();) {
    DWORD n = 0;
    if (!WriteFile(hout, q.data() + done, static_cast<DWORD>(q.size() - done), &n, nullptr) || n == 0) { sent = false; break; }
    done += n;
  }

  if (sent) {
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeout_ms));
    constexpr size_t LIMIT = 64 * 1024;          // never keep more than this
    wchar_t high = 0;
    while (reply.size() < LIMIT && !Probe::complete(reply)) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
      if (left <= 0) break;
      if (in_console) {
        if (WaitForSingleObject(hin, static_cast<DWORD>(left)) != WAIT_OBJECT_0) break;
        INPUT_RECORD rec[256];
        DWORD got = 0;
        if (!ReadConsoleInputW(hin, rec, 256, &got)) break;
        probe_win_detail::records_to_utf8(rec, got, reply, high);
      } else {                                   // a pipe or a file: read what is there, without blocking past the deadline
        DWORD avail = 0;
        if (!PeekNamedPipe(hin, nullptr, 0, nullptr, &avail, nullptr)) {
          if (GetFileType(hin) != FILE_TYPE_DISK) break;      // closed, or an error
          avail = 1024;
        }
        if (avail == 0) { Sleep(5); continue; }
        char buf[1024];
        DWORD n = 0;
        if (!ReadFile(hin, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) || n == 0) break;
        reply.append(buf, n);
      }
    }
  }

  if (in_console) SetConsoleMode(hin, in_saved);
  if (out_console) SetConsoleMode(hout, out_saved);
  if (typed) *typed = Probe::typed(reply, cursor_test);
  return Probe::parse(reply);
}

}  // namespace vtpen
