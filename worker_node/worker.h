// Wire protocol between a worker and the map client that sends it tasks.
// One connection carries several tasks. Each task is sent as: program,
// input file and output directory (strings), then block size, block index
// and argument count (32-bit integers), then one string per argument.
// Integers use network byte order; a string is its 32-bit length, including
// the terminating NUL, followed by its bytes.

#ifndef _WORKER_H
#define _WORKER_H        1

// Sent once the task program exits successfully; closing without it means failure.
#define WORKER_TASK_COMPLETED 'K'

// Largest string a task may carry, including its terminating NUL. It matches
// Linux's limit for a single exec argument (MAX_ARG_STRLEN with 4 KiB pages),
// so the worker never rejects an argument that execvp would accept.
#define WORKER_MAX_TASK_STRING_LENGTH (128 * 1024)

#endif // _WORKER_H
