CXX         := g++
STRIP       := strip
PENGVIN_INC ?= $(if $(wildcard include/pengvin_mod.h),include,$(if $(wildcard ../../include/pengvin_mod.h),../../include,../../crates/pengvin-mod/include))
BUILD_DIR   := build

PREFIX_FLAGS := -ffile-prefix-map=$(CURDIR)=. -fmacro-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=. -fno-ident
CXXFLAGS_COMMON := -std=c++20 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
                   -fPIC -fstack-protector-strong -D_FORTIFY_SOURCE=2 \
                   $(PREFIX_FLAGS) -Isrc -I$(PENGVIN_INC)
CXXFLAGS_SO     := $(CXXFLAGS_COMMON) -fvisibility=hidden -fvisibility-inlines-hidden
LDFLAGS_SO      := -shared -Wl,--no-undefined -Wl,-z,noexecstack -Wl,-z,relro,-z,now -Wl,--build-id=none -Wl,--version-script=exports.map

CORE_SRCS := \
	src/core/speed.cpp \
	src/core/layout.cpp \
	src/core/shape_path.cpp \
	src/core/gauge.cpp \
	src/core/limit_sign.cpp

GAME_SRCS := \
	src/game/code_match.cpp \
	src/game/player_vehicle.cpp \
	src/game/road_limit.cpp \
	src/game/gauge_render.cpp \
	src/game/minimap_driver.cpp \
	src/game/ring_hud.cpp

PHONE_SRCS := \
	src/phone/phone_app.cpp \
	src/phone/font.cpp \
	src/phone/app_drawing.cpp \
	src/phone/rasterizer.cpp

LIB_SRCS := $(CORE_SRCS) $(GAME_SRCS) $(PHONE_SRCS)
ALL_SRCS := $(LIB_SRCS) src/main.cpp

OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(ALL_SRCS))
DEPS := $(OBJS:.o=.d)

TARGET   := $(BUILD_DIR)/gta6_speedometer.so
TEST_BIN := $(BUILD_DIR)/test_speedometer

.PHONY: all verify test clean

all: $(TARGET)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_SO) -MMD -MP -c $< -o $@

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) $(LDFLAGS_SO) -o $@
	$(STRIP) --strip-unneeded --remove-section=.comment $@

verify: $(TARGET)
	@echo "Checking exported symbols in $(TARGET)..."
	@syms=$$(nm -D --defined-only $(TARGET) | awk '{print $$3}'); \
	if [ "$$syms" != "pengvin_mod_entry" ]; then \
		echo "ERROR: expected only pengvin_mod_entry, got:"; echo "$$syms"; exit 1; \
	fi
	@echo "OK: only pengvin_mod_entry exported."

test: $(TARGET) verify
	$(CXX) $(CXXFLAGS_COMMON) $(LIB_SRCS) tests/test_speedometer.cpp -ldl -o $(TEST_BIN)
	./$(TEST_BIN) $(CURDIR)/$(TARGET)

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
