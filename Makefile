CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -pedantic
SANFLAGS := -g -O1 -fsanitize=address,undefined
TARGET  := menu_cli
SANBIN  := menu_cli_san

.PHONY: all build sanitize test test-san clean

all: build

build: $(TARGET)

$(TARGET): menu_cli.c
	$(CC) $(CFLAGS) -o $(TARGET) menu_cli.c

sanitize: $(SANBIN)

$(SANBIN): menu_cli.c
	$(CC) $(CFLAGS) $(SANFLAGS) -o $(SANBIN) menu_cli.c

test: build
	bash run_tests.sh ./$(TARGET)

test-san: sanitize
	bash run_tests.sh ./$(SANBIN)

clean:
	rm -f $(TARGET) $(TARGET).exe $(SANBIN) *.o *.out *.tmp *.bak test-out-*.txt
