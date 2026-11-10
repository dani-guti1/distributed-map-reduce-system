# Builds the master. Shared sources are compiled from ../common through VPATH;
# manager.h and worker.h supply the reservation and task protocol constants.
VPATH    = ../common
CPPFLAGS = -I../common -I../manager_node -I../worker_node
# -MMD writes a .d file per object listing the project headers it includes, so
# changing any header rebuilds exactly the objects that use it. -MP adds an
# empty rule per header, so deleting or renaming a header does not break make.
CFLAGS   = -Wall -g -std=gnu17 -MMD -MP

OBJECTS = master.o common.o common_cln.o

.PHONY: all clean

all: master

master: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

clean:
	rm -f master $(OBJECTS) $(OBJECTS:.o=.d)

-include $(OBJECTS:.o=.d)
