#include "game/code_match.h"

#include <algorithm>
#include <array>
#include <cstddef>

bool codeMatches(std::span<const std::uint8_t, 16> live,
                 std::span<const std::uint8_t, 16> expected) noexcept {
  constexpr std::size_t kIndexLoad = 6;  // mov eax, [rip+disp32]
  const auto same = [&](std::size_t from, std::size_t to) {
    return std::equal(live.begin() + static_cast<std::ptrdiff_t>(from),
                      live.begin() + static_cast<std::ptrdiff_t>(to),
                      expected.begin() + static_cast<std::ptrdiff_t>(from));
  };
  const auto threadLoad = [](std::span<const std::uint8_t, 16> code, std::size_t at) {
    return at + 3 <= code.size() && code[at] == 0x65 &&
           (code[at + 1] == 0x48 || code[at + 1] == 0x4C) && code[at + 2] == 0x8B;
  };

  // Exact match is always accepted.
  if (same(0, expected.size())) return true;

  // Locate a TLS index load + gs:[0x58] load in the expected prologue.
  std::size_t at = 0;
  while (at < expected.size() && !(expected[at] == 0x8B && threadLoad(expected, at + kIndexLoad))) {
    ++at;
  }
  if (at == expected.size()) return false;
  if (!same(0, at)) return false;

  // Loader may patch the TLS sequence into a short jump (0xEB) or direct TLS load / call stub.
  if (live[at] == 0xEB || threadLoad(live, at)) return true;

  constexpr std::array<std::uint8_t, kIndexLoad> kZero{0xB8, 0, 0, 0, 0, 0x90};
  const std::size_t load = at + kIndexLoad;
  if (!same(at, load) && !std::equal(kZero.begin(), kZero.end(),
                                     live.begin() + static_cast<std::ptrdiff_t>(at))) {
    return false;
  }
  return (load < live.size() && live[load] == 0xE8) || same(load, live.size());
}
