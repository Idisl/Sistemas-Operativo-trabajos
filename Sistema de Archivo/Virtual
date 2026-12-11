CC      ?= gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2
OBJS     = main.o bloques.o inodos.o comandos.o

vfs: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

%.o: %.c vfs.h
	$(CC) $(CFLAGS) -c $<

clean:
	rm -f vfs $(OBJS)

.PHONY: clean
