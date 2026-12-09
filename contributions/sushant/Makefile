# Build on Linux / WSL / macOS-with-gcc using the FreeRTOS POSIX simulator.
# Usage:  make FREERTOS=/path/to/FreeRTOS-Kernel
FREERTOS ?= ../FreeRTOS-Kernel
PORT = $(FREERTOS)/portable/ThirdParty/GCC/Posix
SRC  = sushant_part_freertos.c $(FREERTOS)/tasks.c $(FREERTOS)/queue.c \
       $(FREERTOS)/list.c $(PORT)/port.c $(PORT)/utils/wait_for_event.c \
       $(FREERTOS)/portable/MemMang/heap_3.c
INC  = -I. -I$(FREERTOS)/include -I$(PORT) -I$(PORT)/utils

spacecraft_rtos: $(SRC)
	gcc -Wall -pthread $(INC) -o $@ $(SRC)

clean:
	rm -f spacecraft_rtos
