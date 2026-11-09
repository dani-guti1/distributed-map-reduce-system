SUBDIRS := manager_node worker_node client_node

.PHONY: all clean $(SUBDIRS)

all: $(SUBDIRS)
 
$(SUBDIRS):
	$(MAKE) -C $@

clean:
	for d in $(SUBDIRS); do $(MAKE) -C $$d clean; done