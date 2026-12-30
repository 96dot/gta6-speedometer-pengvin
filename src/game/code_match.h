#pragma once
#include <cstdint>
#include <span>

// Verifies a 16-byte function prologue against expected title bytes.
// Allows known loader TLS-access rewrites (`mov eax, [_tls_index]; mov r8/rdx, gs:[0x58]`)
// when reading from live memory without `detours_more.original_bytes`.
bool codeMatches(std::span<const std::uint8_t, 16> live,
                 std::span<const std::uint8_t, 16> expected) noexcept;
