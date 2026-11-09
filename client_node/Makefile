VPATH  = ../common
CFLAGS=-Wall -g -fPIC -I../common

all: map

mgfs.o: common.h common_cln.h manager.h worker.h

map: map.o common.o common_cln.o
	$(CC) -o $@ $< common.o common_cln.o

clean:
	rm -f *.o map


