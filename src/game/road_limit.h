#pragma once
#include <cstddef>
#include <cstdint>

struct RoadFns {
  std::uintptr_t vehicleRouteAddr = 0;
  std::uintptr_t routeRoadNodeAddr = 0;
  bool (*callWin64)(std::uintptr_t func, const std::uint64_t* args, std::size_t argCount,
                    std::uint64_t* outRax, std::uint32_t* outSignal) = nullptr;
};

float halfToFloat(std::uint16_t half) noexcept;

// Speed limit of the road under the player's vehicle in m/s; 0 when unavailable or off-road.
float readRoadLimitMps(std::uintptr_t base, const RoadFns& fns) noexcept;
