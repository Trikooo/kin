CXX      ?= g++
CXXFLAGS ?= -std=c++20 -Wall -Wextra -Wpedantic -O2 -MMD -MP -Icore/include
BUILD    := build

CORE_SRCS := \
	core/src/key_event.cpp \
	core/src/when_expr.cpp \
	core/src/jsonc.cpp \
	core/src/mode_controller.cpp \
	core/src/keymap_engine.cpp \
	core/src/tab_space_model.cpp \
	core/src/adblock_engine.cpp \
	core/src/browser_data.cpp \
	core/src/browser_importer.cpp

CORE_LIBS := -lsqlite3

CORE_OBJS := $(patsubst core/src/%.cpp,$(BUILD)/core/%.o,$(CORE_SRCS))
CORE_LIB  := $(BUILD)/libkin_core.a
TEST_BIN  := $(BUILD)/kin_tests
SIM_BIN   := $(BUILD)/kin_sim
PREV_BIN  := $(BUILD)/kin_preview

PREVIEW_SRCS := \
	preview/theme.cpp \
	preview/adblock_interceptor.cpp \
	preview/overlays.cpp \
	preview/daily_overlays.cpp \
	preview/kin_window.cpp \
	preview/main.cpp

PREVIEW_OBJS := $(patsubst preview/%.cpp,$(BUILD)/preview/%.o,$(PREVIEW_SRCS))
QT_CFLAGS    := $(shell pkg-config --cflags Qt6Widgets Qt6WebEngineWidgets Qt6WebEngineCore 2>/dev/null)
QT_LIBS      := $(shell pkg-config --libs Qt6Widgets Qt6WebEngineWidgets Qt6WebEngineCore 2>/dev/null)

.PHONY: all test run-sim preview run-preview filters clean

all: $(CORE_LIB) $(TEST_BIN) $(SIM_BIN)

$(BUILD)/core/%.o: core/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/preview/%.o: preview/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Ipreview $(QT_CFLAGS) -c $< -o $@

$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(TEST_BIN): tests/kin_tests.cpp $(CORE_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $< $(CORE_LIB) $(CORE_LIBS) -o $@

$(SIM_BIN): tools/kin_sim/main.cpp $(CORE_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $< $(CORE_LIB) $(CORE_LIBS) -o $@

$(PREV_BIN): $(PREVIEW_OBJS) $(CORE_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(PREVIEW_OBJS) $(CORE_LIB) $(CORE_LIBS) $(QT_LIBS) -o $@

preview: $(PREV_BIN)

run-preview: $(PREV_BIN)
	./$(PREV_BIN)

test: $(TEST_BIN)
	./$(TEST_BIN)

run-sim: $(SIM_BIN)
	./$(SIM_BIN)

filters:
	./tools/fetch_filters.sh

clean:
	rm -rf $(BUILD)

-include $(CORE_OBJS:.o=.d) $(PREVIEW_OBJS:.o=.d)
