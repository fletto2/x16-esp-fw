// SPDX-License-Identifier: GPL-3.0-only
// The ESP-IDF VFS module is not suitable for use cases where you want
// to do I/O and unmount filesystems from different threads, like
// we need to do. For example, there's no way to know when one thread
// is in the middle of an I/O operation and it is not safe to unmount
// the filesystem yet.
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#include "cfs.h"

#define MAX_OPEN_FILES 32

// The state of the CFS subsystem. This tracks devices,
// volumes, and open file descriptors
typedef struct cfs_state {
    // Tracks which file desriptors are currently in use
    atomic_bool fd_table[MAX_OPEN_FILES];
    // The mapping between cfs_fd and cfs_file
    cfs_file *file_table[MAX_OPEN_FILES];
} cfs_state;

static cfs_state s_cfs;

// Initialize CFS functionality
void cfs_init()
{
    memset(s_cfs.fd_table, false, sizeof(s_cfs.fd_table));
    memset(s_cfs.file_table, NULL, sizeof(s_cfs.file_table));
}

// Returns the next available file descriptor, or -1 if none
// are available
static cfs_fd cfs_next_fd()
{
    cfs_fd fd = -1;
    bool   f = false;
    for (int i = 0; i < MAX_OPEN_FILES; i++) {
        if (atomic_compare_exchange_strong_explicit(
                &s_cfs.fd_table[i],
                &f, true,
                memory_order_acq_rel,
                memory_order_relaxed)) {
            fd = i;
            break;
        }
    }

    return fd;
}

// Release a file descriptor, and allow it to be reused
static void cfs_release_fd(cfs_fd fd)
{
    assert(fd != -1);
    assert(fd < MAX_OPEN_FILES);
    assert(s_cfs.file_table[fd] != NULL);

    s_cfs.file_table[fd] = NULL;
    atomic_store_explicit(&s_cfs.fd_table[fd], false, memory_order_release);
}
