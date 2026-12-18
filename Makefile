# make         build cubicle.dol (needs devkitPPC and libogc2; see build.sh for Docker)
# make test    run the hardware-independent tests on this machine
# make clean   remove everything that was built

TARGET := cubicle
BUILD := build
TEST_BUILD := build-tests

.DEFAULT_GOAL := all
.PHONY: all test clean

all: $(TARGET).dol

# The tests use the normal compiler, so they work without devkitPPC.
HOST_CC ?= cc
HARDWARE_SOURCES := $(addprefix source/,main.c video.c storage.c flippy.c flippydrive.c)
TEST_SOURCES := tests/test_core.c $(filter-out $(HARDWARE_SOURCES),$(wildcard source/*.c))

test: $(TEST_BUILD)/test_core
	./$<

$(TEST_BUILD)/test_core: $(TEST_SOURCES) $(wildcard source/*.h)
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -g -Wall -Wextra -fsanitize=address,undefined -Wl,--wrap=stat -Wl,--wrap=remove -Wl,--wrap=pathconf $(TEST_SOURCES) -o $@

clean:
	rm -rf $(BUILD) $(TEST_BUILD) $(TARGET).elf $(TARGET).dol

ifneq ($(filter-out test clean,$(or $(MAKECMDGOALS),all)),)

ifeq ($(strip $(DEVKITPPC)),)
$(error DEVKITPPC is not set. Install devkitPPC and libogc2, or run ./build.sh to build with Docker)
endif

include $(DEVKITPRO)/libogc2/gamecube_rules

OBJECTS := $(patsubst source/%.c,$(BUILD)/%.o,$(wildcard source/*.c))
LD := $(CC)
CFLAGS := -std=gnu11 -g -O2 -Wall -Wextra $(MACHDEP) -I$(LIBOGC_INC)
LDFLAGS := -g $(MACHDEP) -Wl,-Map,$(BUILD)/$(TARGET).map
LIBPATHS := -L$(LIBOGC_LIB)
LIBS := -lfat -logc -lm

$(BUILD)/%.o: source/%.c
	@mkdir -p $(@D)
	$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJECTS)

-include $(OBJECTS:.o=.d)

endif
