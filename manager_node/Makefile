# Builds the manager. Shared sources are compiled from ../common through VPATH.
VPATH    = ../common
CPPFLAGS = -I../common
# -MMD writes a .d file per object listing the project headers it includes, so
# changing any header rebuilds exactly the objects that use it. -MP adds an
# empty rule per header, so deleting or renaming a header does not break make.
CFLAGS   = -Wall -g -std=gnu17 -MMD -MP
LDLIBS   = -lpthread

OBJECTS = manager.o common.o common_srv.o srv_addr_arr.o

.PHONY: all clean

all: manager

manager: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

clean:
	rm -f manager $(OBJECTS) $(OBJECTS:.o=.d)

-include $(OBJECTS:.o=.d)
