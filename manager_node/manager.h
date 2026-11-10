// Wire protocol between the manager and its clients. Workers register their
// task endpoint; map clients reserve workers for one job. Every connection
// starts with a single request byte and carries exactly one request.

#ifndef _MANAGER_H
#define _MANAGER_H        1

#include <netinet/in.h>

#define MANAGER_REQUEST_WORKER_REGISTRATION 'W'  // followed by the worker's task port
#define MANAGER_REQUEST_WORKER_RESERVATION  'M'  // followed by a 32-bit worker count
#define MANAGER_REGISTRATION_CONFIRMED      'K'  // the worker is now in the registry

// Sent instead of a worker IP to deny or abort a reservation; no port follows.
#define MANAGER_RESERVATION_DENIED          INADDR_NONE

#endif // _MANAGER_H
