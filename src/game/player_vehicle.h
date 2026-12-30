#pragma once
#include <cstdint>
#include <optional>

// Speed of the player's ground/water vehicle in m/s; empty on foot, in aircraft, or while paused.
std::optional<float> readPlayerVehicleSpeed(std::uintptr_t base) noexcept;
