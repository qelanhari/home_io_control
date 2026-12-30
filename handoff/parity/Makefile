# Runs inside the container started by run.sh. TREE: a home_io_control checkout. VERSION: adapters/<VERSION>.cpp.
BUILD := /build/$(VERSION)
EXTRA := $(wildcard $(TREE)/components/home_io_zone_control)
HUB := $(notdir $(wildcard $(TREE)/components/home_io_control/*.cpp)) $(notdir $(wildcard $(EXTRA)/*.cpp))
SRCS := $(HUB) stubs.cpp test_isolation.cpp $(VERSION).cpp parity_test.cpp
OBJS := $(SRCS:%.cpp=$(BUILD)/%.o)
VPATH := $(TREE)/components/home_io_control:$(EXTRA):$(TREE)/tests/stubs:$(TREE)/tests/support:/parity/adapters:/parity
API := -DUSE_API -DUSE_API_USER_DEFINED_ACTIONS -DUSE_API_CUSTOM_SERVICES -DUSE_API_HOMEASSISTANT_SERVICES
DEFS := $(API) -DIRAM_ATTR= -DIOHOME_LR1121_FIRMWARE_UPDATE -DIOHOME_LR1121_BOOTLOADER_UPDATE -DIOHOME_BRIDLE \
        -DIOHOME_COPROCESSOR_FIRMWARE_UPDATE -DIOHOME_HELD_LOG -DIOHOME_HELD_LOG_LINES=36 -DUSE_WIFI -DUSE_TEXT \
        -DPARITY_REFERENCE='"/parity/reference"'
INCS := -I$(BUILD)/include -I$(TREE)/components/home_io_control $(EXTRA:%=-I%) -I$(TREE)/tests/support \
        -I$(TREE)/tests/bridle -I$(TREE)/tests -I/parity
STUBS := $(BUILD)/include/.stamp

$(BUILD)/parity: $(OBJS)
	g++ $^ -lgtest -lgtest_main -pthread -o $@
$(BUILD)/%.o: %.cpp $(STUBS)
	g++ -std=c++20 -O1 -w $(DEFS) $(INCS) -MMD -MP -c $< -o $@
# The project's own stubs, plus the few ESPHome calls they do not need themselves.
$(STUBS): $(shell find $(TREE)/tests/include /parity/overlay -name '*.h') /parity/Makefile
	@mkdir -p $(@D) && cp -r $(TREE)/tests/include/. /parity/overlay/. $(@D)
	@ln -sfn $(TREE)/components/home_io_control $(@D)/esphome/components/home_io_control
	@sed -i 's/^  float get_visual_target_temperature_step/  void set_visual_current_temperature_step(float) {}\n&/' \
	  $(@D)/esphome/components/climate/climate.h
	@sed -i -e 's/^  bool is_failed() const/  bool is_ready() const { return !this->failed_; }\n&/' \
	  -e 's/^\/\/ Setup priority constants/class PollingComponent : public Component {\n public:\n  virtual void update() = 0;\n};\n\n&/' \
	  $(@D)/esphome/core/component.h
	@touch $@
-include $(OBJS:.o=.d)
