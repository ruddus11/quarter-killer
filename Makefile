# 쿼터킬러: FreeRTOS POSIX simulator for macOS and Linux
#   make        build
#   make run    build and run (automatic checks, exit code 0 if all pass)
#   make test   unit + FIFO + concurrency tests, then every scenario
#   make unit   only the unit/FIFO/concurrency tests
#   make clean  delete the build folder and the executable
# To use another compiler: make CC=gcc

# Use clang when it exists, otherwise gcc (an explicit CC=... on the command line still wins).
ifeq ($(origin CC),default)
CC := $(shell command -v clang >/dev/null 2>&1 && echo clang || echo gcc)
endif
BIN       := 쿼터킬러
BUILD_DIR := build

# The necessary FreeRTOS sources are included in the project.
KERNEL_DIR ?= FreeRTOS-Kernel

ifeq ($(wildcard $(KERNEL_DIR)/tasks.c),)
$(error FreeRTOS-Kernel not found. check the extracted folder or use KERNEL_DIR)
endif

PORT_DIR := $(KERNEL_DIR)/portable/ThirdParty/GCC/Posix

# Build only the kernel files we need.
#   heap_4.c         : pvPortMalloc implementation (heap_4 supports freeing)
#   port.c           : POSIX port (1 task = 1 pthread)
#   wait_for_event.c : helper the port uses to put tasks to sleep and wake them
KERNEL_SRCS := $(KERNEL_DIR)/tasks.c \
               $(KERNEL_DIR)/queue.c \
               $(KERNEL_DIR)/list.c \
               $(KERNEL_DIR)/portable/MemMang/heap_4.c \
               $(PORT_DIR)/port.c \
               $(PORT_DIR)/utils/wait_for_event.c

APP_SRCS := src/msg_queue.c src/quarter_killer_xor.c src/quarter_killer_log.c src/quarter_killer_retry.c src/app_main.c

# Even if the kernel path contains ../, all object files go into this folder's build/.
# (so nothing is created inside the reference FreeRTOS_시뮬레이터 folder)
APP_OBJS    := $(APP_SRCS:src/%.c=$(BUILD_DIR)/%.o)
KERNEL_OBJS := $(addprefix $(BUILD_DIR)/kernel/,$(notdir $(KERNEL_SRCS:.c=.o)))
OBJS        := $(APP_OBJS) $(KERNEL_OBJS)

vpath %.c $(sort $(dir $(KERNEL_SRCS)))

INCLUDES := -I. -Iinclude -I$(KERNEL_DIR)/include -I$(PORT_DIR) -I$(PORT_DIR)/utils
# -MMD -MP : generate dependency files so only .c files using a changed header are rebuilt.
CFLAGS   := -std=gnu11 -g -O1 -Wall -Wextra -pthread -MMD -MP $(INCLUDES)
LDFLAGS  := -pthread

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/%.o: src/%.c FreeRTOSConfig.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/%.o: %.c FreeRTOSConfig.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

run: $(BIN)
	./$(BIN)

# Unit tests, FIFO-mode tests and concurrency stress tests (separate binary, no scenario code).
TEST_BIN  := $(BUILD_DIR)/unit_tests
TEST_OBJS := $(BUILD_DIR)/test_main.o $(BUILD_DIR)/msg_queue.o $(BUILD_DIR)/quarter_killer_xor.o $(KERNEL_OBJS)

$(BUILD_DIR)/test_main.o: tests/test_main.c FreeRTOSConfig.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(TEST_BIN): $(TEST_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

unit: $(TEST_BIN)
	./$(TEST_BIN)

SCENARIOS := normal fifo recovery overload late_emergency

scenarios: $(BIN)
	@set -e; for case in $(SCENARIOS); do ./$(BIN) "$$case"; done

# Everything: unit + FIFO + concurrency tests, then every scenario. Exit code 0 only if all pass.
test: unit scenarios

# Rebuild the evidence logs from a fresh run.
evidence: $(BIN) $(TEST_BIN)
	@mkdir -p evidence
	@for case in $(SCENARIOS); do ./$(BIN) "$$case" > evidence/$$case.txt; done
	@./$(TEST_BIN) > evidence/unit_tests.txt

# Re-format the project sources (needs clang-format). FreeRTOS-Kernel is left alone.
format:
	clang-format -i src/*.c include/*.h tests/*.c

clean:
	rm -rf $(BUILD_DIR) $(BIN)

-include $(OBJS:.o=.d)

.PHONY: all run unit scenarios test evidence format clean
