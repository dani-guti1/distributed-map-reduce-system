// Thread-safe registry of servers (workers) that can be reserved and released;
// each entry stores an IP and a port. Supplied by the course and used
// unmodified except for translating its comments and its one error message.
// It has no destroy function because the assignment did not require one.

#ifndef _SRV_ADDR_ARR_H
#define _SRV_ADDR_ARR_H      1

// Opaque type that hides the implementation.
typedef struct srv_addr_arr srv_addr_arr;

/* API */

// Create an empty registry. Return it, or NULL on error.
srv_addr_arr *srv_addr_arr_create(void);

// Add a server. Return its ID, or -1 on error.
// ip and port must be in network byte order.
int srv_addr_arr_add(srv_addr_arr *a, unsigned int ip, unsigned short port);

// Get the IP and port of the server with this ID. Return 0, or -1 on error.
int srv_addr_arr_get(const srv_addr_arr *a, int id, unsigned int *ip, unsigned short *port);

// Return the total number of servers, or -1 on error.
int srv_addr_arr_size(const srv_addr_arr *a);

// Reserve n servers and store their IDs in srv. Return 0, or -1 on error
// (including when fewer than n servers are free).
int srv_addr_arr_alloc(srv_addr_arr *a, int n, int *srv);

// Release the n servers whose IDs are in srv. Return 0, or -1 on error.
int srv_addr_arr_free(srv_addr_arr *a, int n, const int *srv);

// Return the number of unreserved servers, or -1 on error.
int srv_addr_arr_avail(const srv_addr_arr *a);

// Print every server after an optional heading. Return 0, or -1 on error.
int srv_addr_arr_print(const char *msg, srv_addr_arr *a);

#endif // _SRV_ADDR_ARR_H
