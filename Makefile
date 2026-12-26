CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=gnu99
LDFLAGS = -lpthread -lrt
TARGET = rt_demo
SOURCE = rt_demo.c
UNIT_TEST = test_cpu_list

.PHONY: all clean install check test help

all: $(TARGET)

$(TARGET): $(SOURCE)
	$(CC) $(CFLAGS) -o $(TARGET) $(SOURCE) $(LDFLAGS)

$(UNIT_TEST): $(UNIT_TEST).c $(SOURCE)
	$(CC) $(CFLAGS) -o $(UNIT_TEST) $(UNIT_TEST).c $(LDFLAGS)

# Tests that need no privileges
check: $(TARGET) $(UNIT_TEST)
	./$(UNIT_TEST)
	./test_basic.sh
	./test_build_sh.sh

clean:
	rm -f $(TARGET) $(UNIT_TEST)

install: $(TARGET)
	sudo cp $(TARGET) /usr/local/bin/
	sudo chmod +s /usr/local/bin/$(TARGET)

test: $(TARGET)
	@echo "Running a 30 second test..."
	@echo "NOTE: uses sudo; real-time priority and locked memory need root"
	sudo ./$(TARGET) 30

help:
	@echo "Available targets:"
	@echo "  make         - Build the program"
	@echo "  make clean   - Remove the built files"
	@echo "  make check   - Run the tests that need no root"
	@echo "  make install - Install in /usr/local/bin, setuid root"
	@echo "  make test    - Run a 30 second test (uses sudo)"
	@echo "  make help    - Show this message"
	@echo ""
	@echo "Usage:"
	@echo "  ./rt_demo [duration_in_seconds]"
	@echo "  sudo ./rt_demo 60"
