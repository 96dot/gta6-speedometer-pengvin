#include "game/road_limit.h"

#include <cmath>
#include <limits>

#include "game/addresses.h"
#include "game/safe_mem.h"

namespace {

std::uintptr_t findNode(const RoadFns& fns, std::uint32_t id) noexcept {
  if (!fns.callWin64 || !fns.vehicleRouteAddr || !fns.routeRoadNodeAddr) return 0;

  std::uint64_t arg0 = id;
  std::uint64_t route = 0;
  std::uint32_t sig = 0;
  if (!fns.callWin64(fns.vehicleRouteAddr, &arg0, 1u, &route, &sig) || sig != 0 || route == 0) {
    return 0;
  }

  std::uint64_t node = 0;
  sig = 0;
  if (!fns.callWin64(fns.routeRoadNodeAddr, &route, 1u, &node, &sig) || sig != 0) {
    return 0;
  }
  return static_cast<std::uintptr_t>(node);
}

}  // namespace

float halfToFloat(std::uint16_t h) noexcept {
  const int exponent = (h >> 10) & 31, fraction = h & 1023;
  const float sign = (h & 0x8000) ? -1.0f : 1.0f;
  if (exponent == 31) return std::numeric_limits<float>::quiet_NaN();
  return sign * (exponent ? std::ldexp(1024.0f + fraction, exponent - 25)
                          : std::ldexp(static_cast<float>(fraction), -24));
}

float readRoadLimitMps(std::uintptr_t base, const RoadFns& fns) noexcept {
  std::uintptr_t veh = 0;
  std::uint32_t id = 0;
  if (!readAt(base + rva::kPlayerVehicle, veh) || !veh || !readAt(veh + 0x9C, id)) return 0;
  const std::uintptr_t node = findNode(fns, id);
  std::uint8_t flags = 0;
  std::uint16_t limit = 0;
  if (!node || !readAt(node + road_node::kFlags, flags) || (flags & road_node::kNoStreet) ||
      !readAt(node + road_node::kSpeedLimit, limit)) {
    return 0;
  }
  const float mps = halfToFloat(limit);
  return std::isfinite(mps) && mps > 0 ? mps : 0;
}
