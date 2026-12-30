#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#ifndef SP_MSABI
#define SP_MSABI __attribute__((ms_abi))
#endif

// Guarded memory operations backed by PengVIn's host->memory.read / host->memory.write
// (or a test backend in offline unit tests).
struct MemOps {
  bool (*read)(std::uintptr_t addr, std::uint8_t* out, std::size_t len) = nullptr;
  bool (*write)(std::uintptr_t addr, const std::uint8_t* data, std::size_t len) = nullptr;
};

namespace safe_mem {

inline MemOps& ops() noexcept {
  static MemOps gOps{};
  return gOps;
}

inline void setOps(const MemOps& next) noexcept { ops() = next; }

}  // namespace safe_mem

inline bool safeRead(std::uintptr_t src, void* dst, std::size_t n) noexcept {
  if (n == 0) return true;
  if (!dst || src < 0x10000u) return false;
  const auto fn = safe_mem::ops().read;
  if (!fn) return false;
  return fn(src, static_cast<std::uint8_t*>(dst), n);
}

inline bool safeWrite(std::uintptr_t dst, const void* src, std::size_t n) noexcept {
  if (n == 0) return true;
  if (!src || dst < 0x10000u) return false;
  const auto fn = safe_mem::ops().write;
  if (!fn) return false;
  return fn(dst, static_cast<const std::uint8_t*>(src), n);
}

inline bool safeCopy(void* dst, const void* src, std::size_t n) noexcept {
  if (n == 0) return true;
  if (!dst || !src) return false;
  const auto rfn = safe_mem::ops().read;
  const auto wfn = safe_mem::ops().write;
  if (!rfn || !wfn) return false;
  // Copy in small stack chunks so neither raw pointer is dereferenced unguarded.
  std::uint8_t buf[256];
  std::uintptr_t s = reinterpret_cast<std::uintptr_t>(src);
  std::uintptr_t d = reinterpret_cast<std::uintptr_t>(dst);
  std::size_t left = n;
  while (left > 0) {
    const std::size_t chunk = left < sizeof(buf) ? left : sizeof(buf);
    if (!safeRead(s, buf, chunk) || !safeWrite(d, buf, chunk)) return false;
    s += chunk;
    d += chunk;
    left -= chunk;
  }
  return true;
}

template <class T>
  requires std::is_trivially_copyable_v<T>
bool readAt(std::uintptr_t addr, T& out) noexcept {
  return safeRead(addr, &out, sizeof(T));
}

template <class T>
  requires std::is_trivially_copyable_v<T>
bool writeAt(std::uintptr_t addr, const T& value) noexcept {
  return safeWrite(addr, &value, sizeof(T));
}
