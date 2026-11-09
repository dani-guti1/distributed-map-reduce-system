VPATH  = ../common
vpath %.h ../manager_node ../worker_node
CFLAGS=-Wall -g -std=gnu17 -fPIC -I../common -I../manager_node -I../worker_node

all: map

mgfs.o: common.h common_cln.h manager.h worker.h

map: map.o common.o common_cln.o
	$(CC) -o $@ $< common.o common_cln.o

clean:
	rm -f *.o map


