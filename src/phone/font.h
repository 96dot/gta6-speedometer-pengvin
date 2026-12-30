#pragma once
#include <string_view>

#include "core/shape_path.h"

enum class Weight { regular, bold };

float textWidth(std::u16string_view text, float size, Weight weight);
void drawText(ShapePainter& p, std::u16string_view text, float x, float baseline, float size,
              Weight weight);
bool hasGlyph(char16_t c);
