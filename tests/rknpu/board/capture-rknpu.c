/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Capture synchronous vendor-rknpu GEM clients through LD_PRELOAD.
 * Raw snapshots are acquisition records, not replay memory-update events.
 * Build against the pinned driver's rknpu_ioctl.h.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/auxv.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <pthread.h>
#include <unistd.h>
#include "rknpu_ioctl.h"

static int real_ioctl(int fd, unsigned long request, void *arg)
{
    return syscall(SYS_ioctl, fd, request, arg);
}

struct buffer {
    bool used, has_offset, initial_saved;
    int fd;
    unsigned id;
    struct rknpu_mem_create mem;
    uint64_t map_offset;
    void *ptr;
    size_t mapped;
};

struct dma_alias {
    struct dma_alias *next;
    int fd;
    unsigned buffer;
    dev_t device;
    ino_t inode;
};

static struct buffer *buffers;
static size_t buffer_count;
static struct dma_alias *aliases;
static unsigned next_id, sequence, sync_sequence;
static FILE *events;
static const char *directory;
static pthread_mutex_t capture_lock = PTHREAD_MUTEX_INITIALIZER;
static int marker_fd = -1;
static pid_t owner_pid;

static void fail(const char *why)
{
    fprintf(stderr, "capture: %s (errno=%d)\n", why, errno);
    if (events) {
        fprintf(events, "{\"event\":\"invalid\"}\n");
        fflush(events);
    }
    _exit(125);
}

static bool is_npu(int fd)
{
    const char *device = getenv("MFCP_NPU_DEVICE");
    struct stat expected, actual;
    char selected[128], candidate[128], first[4096], second[4096];

    if (!device || stat(device, &expected) || fstat(fd, &actual) ||
        !S_ISCHR(actual.st_mode)) {
        return false;
    }
    if (expected.st_rdev == actual.st_rdev) {
        return true;
    }
    snprintf(selected, sizeof(selected), "/sys/dev/char/%u:%u/device",
             major(expected.st_rdev), minor(expected.st_rdev));
    snprintf(candidate, sizeof(candidate), "/sys/dev/char/%u:%u/device",
             major(actual.st_rdev), minor(actual.st_rdev));
    return realpath(selected, first) && realpath(candidate, second) &&
           !strcmp(first, second);
}

static bool active(void)
{
    const char *dir = getenv("MFCP_CAPTURE_DIR");
    if (!dir || !*dir) {
        return false;
    }
    if (owner_pid && owner_pid != getpid()) {
        fail("capture across fork needs process tracking");
    }
    owner_pid = getpid();
    if (!events) {
        char path[4096];
        directory = dir;
        int length = snprintf(path, sizeof(path), "%s/acquisition.jsonl", dir);
        if (length < 0 || (size_t)length >= sizeof(path)) {
            fail("directory too long");
        }
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd < 0) {
            fail("open acquisition log");
        }
        events = fdopen(fd, "w");
        if (!events) {
            fail("open acquisition log");
        }
        setvbuf(events, NULL, _IOLBF, 0);
        fprintf(events,
                "{\"event\":\"begin\",\"format\":\"rknpu-acquisition\","
                "\"version\":1,\"pid\":%d}\n",
                getpid());
        const char *marker = getenv("MFCP_TRACE_MARKER");
        if (!marker) {
            fail("missing trace marker path");
        }
        marker_fd = open(marker, O_WRONLY | O_CLOEXEC);
        if (marker_fd < 0) {
            fail("open trace marker");
        }
    }
    return true;
}

static void marker(const char *phase)
{
    char text[80];
    int size = snprintf(text, sizeof(text), "rknpu-capture submit-%s %u\n",
                        phase, sequence);
    if (write(marker_fd, text, size) != size) {
        fail("write trace marker");
    }
}

static struct buffer *find(int fd, uint32_t handle)
{
    for (size_t i = 0; i < buffer_count; ++i) {
        if (buffers[i].used && buffers[i].fd == fd &&
            buffers[i].mem.handle == handle) {
            return &buffers[i];
        }
    }
    fail("unknown buffer handle");
    return NULL;
}

static struct buffer *alias_buffer(int fd)
{
    struct stat st;
    if (!aliases || fd < 0 || fstat(fd, &st)) {
        return NULL;
    }
    for (struct dma_alias *alias = aliases; alias; alias = alias->next) {
        if (alias->fd != fd || alias->device != st.st_dev ||
            alias->inode != st.st_ino) {
            continue;
        }
        for (size_t i = 0; i < buffer_count; ++i) {
            if (buffers[i].used && buffers[i].id == alias->buffer) {
                return &buffers[i];
            }
        }
    }
    return NULL;
}

static void save_bytes(const char *name, const void *ptr, size_t size)
{
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        fail("filename too long");
    }
    FILE *f = fopen(path, "wbx");
    if (!f || fwrite(ptr, 1, size, f) != size || fclose(f)) {
        fail("save bytes");
    }
}

static size_t mapping_size(size_t size)
{
    size_t page = getauxval(AT_PAGESZ);
    if (!page || (page & (page - 1)) || size > SIZE_MAX - page + 1) {
        fail("mapping size overflow");
    }
    return (size + page - 1) & ~(page - 1);
}

static void snapshot(int fd, const char *phase)
{
    for (size_t i = 0; i < buffer_count; ++i) {
        struct buffer *b = &buffers[i];
        if (!b->used || b->fd != fd) {
            continue;
        }
        /* Cached memory is observed at ownership-transfer points below. */
        if (b->mem.flags & RKNPU_MEM_CACHEABLE) {
            continue;
        }
        if (!b->ptr || b->mapped < b->mem.size) {
            fail("buffer not fully CPU mapped");
        }
        char name[128];
        snprintf(name, sizeof(name), "%04u-%s-buffer-%04u.bin", sequence, phase,
                 b->id);
        save_bytes(name, b->ptr, b->mem.size);
        fprintf(events,
                "{\"event\":\"snapshot\",\"submit\":%u,\"phase\":\"%s\","
                "\"buffer\":%u,\"file\":\"%s\",\"size\":%" PRIu64 "}\n",
                sequence, phase, b->id, name, (uint64_t)b->mem.size);
    }
}

int close(int fd)
{
    if (!getenv("MFCP_CAPTURE_DIR") || !is_npu(fd)) {
        return syscall(SYS_close, fd);
    }
    if (pthread_mutex_trylock(&capture_lock)) {
        fail("overlapping close of an NPU descriptor");
    }
    if (owner_pid && owner_pid != getpid()) {
        fail("capture across fork needs process tracking");
    }
    /* Linux releases the descriptor even when close reports an I/O error. */
    int rc = syscall(SYS_close, fd);
    int saved_errno = errno;
    for (size_t i = 0; i < buffer_count; ++i) {
        struct buffer *b = &buffers[i];
        if (b->used && b->fd == fd) {
            fprintf(events, "{\"event\":\"free\",\"buffer\":%u}\n", b->id);
            b->used = false;
        }
    }
    pthread_mutex_unlock(&capture_lock);
    errno = saved_errno;
    return rc;
}

int ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (!is_npu(fd) || !getenv("MFCP_CAPTURE_DIR")) {
        return real_ioctl(fd, request, arg);
    }
    if (pthread_mutex_trylock(&capture_lock)) {
        fail("overlapping host calls need concurrent capture support");
    }
    if (!active()) {
        pthread_mutex_unlock(&capture_lock);
        return real_ioctl(fd, request, arg);
    }
    unsigned long kernel_request = request;
    void *kernel_arg = arg;
    struct rknpu_mem_create legacy_memory = {0};

    /*
     * Older clients omit the trailing IOMMU domain and reserved fields.
     * DRM zero-extends this prefix before calling the current driver.
     */
    if (request == _IOC(_IOC_READ | _IOC_WRITE, 'd', 0x42, 40)) {
        memcpy(&legacy_memory, arg, 40);
        arg = &legacy_memory;
        request = DRM_IOCTL_RKNPU_MEM_CREATE;
    }
    if (request == DRM_IOCTL_PRIME_FD_TO_HANDLE) {
        struct drm_prime_handle *prime = arg;
        struct buffer *b = alias_buffer(prime->fd);
        if (!b || b->fd != fd) {
            fail("external dma-buf import needs mapping/ownership tracking");
        }
    }
    if (request != DRM_IOCTL_VERSION && request != DRM_IOCTL_GET_CAP &&
        request != DRM_IOCTL_GET_MAGIC && request != DRM_IOCTL_AUTH_MAGIC &&
        request != DRM_IOCTL_SET_VERSION && request != DRM_IOCTL_GET_UNIQUE &&
        request != DRM_IOCTL_GEM_FLINK && request != DRM_IOCTL_GEM_CLOSE &&
        request != DRM_IOCTL_PRIME_HANDLE_TO_FD &&
        request != DRM_IOCTL_PRIME_FD_TO_HANDLE &&
        request != DRM_IOCTL_SET_CLIENT_CAP &&
        request != DRM_IOCTL_RKNPU_ACTION &&
        request != DRM_IOCTL_RKNPU_SUBMIT &&
        request != DRM_IOCTL_RKNPU_MEM_CREATE &&
        request != DRM_IOCTL_RKNPU_MEM_MAP &&
        request != DRM_IOCTL_RKNPU_MEM_DESTROY &&
        request != DRM_IOCTL_RKNPU_MEM_SYNC) {
        fprintf(stderr, "capture: ioctl request=0x%lx\n", request);
        fail("unhandled ioctl");
    }
    if (request == DRM_IOCTL_RKNPU_MEM_CREATE) {
        struct rknpu_mem_create *m = arg;
        if (m->flags & (RKNPU_MEM_TRY_ALLOC_SRAM | RKNPU_MEM_TRY_ALLOC_NBUF |
                        RKNPU_MEM_SECURE)) {
            fail("memory type needs an ownership-aware capture adapter");
        }
    }
    bool submit = request == DRM_IOCTL_RKNPU_SUBMIT;
    struct buffer *synced = NULL;
    struct rknpu_mem_sync sync = {0};
    char to_device_name[128] = {0};
    uint64_t to_device_offset = 0, to_device_size = 0;
    if (request == DRM_IOCTL_RKNPU_MEM_SYNC) {
        sync = *(struct rknpu_mem_sync *)arg;
        for (size_t i = 0; i < buffer_count; ++i) {
            if (buffers[i].used && buffers[i].fd == fd &&
                buffers[i].mem.obj_addr == sync.obj_addr) {
                synced = &buffers[i];
                break;
            }
        }
        if (!synced || !synced->ptr || synced->mapped < synced->mem.size ||
            sync.offset > synced->mem.size ||
            sync.size > synced->mem.size - sync.offset) {
            fprintf(stderr,
                    "capture: sync object=%" PRIu64 " flags=%u offset=%" PRIu64
                    " size=%" PRIu64
                    " tracked=%d mapped=%zu allocation=%" PRIu64 "\n",
                    (uint64_t)sync.obj_addr, sync.flags, (uint64_t)sync.offset,
                    (uint64_t)sync.size, synced != NULL,
                    synced ? synced->mapped : 0,
                    synced ? (uint64_t)synced->mem.size : 0);
            fail("invalid cache synchronization range");
        }
        if (!sync.size || !sync.flags || (sync.flags & ~RKNPU_MEM_SYNC_MASK)) {
            fail("invalid cache synchronization flags/size");
        }
        if (sync.flags & RKNPU_MEM_SYNC_TO_DEVICE) {
            long line = sysconf(_SC_LEVEL1_DCACHE_LINESIZE);
            if (line <= 0 || (line & (line - 1))) {
                fail("unknown CPU cache line size");
            }
            to_device_offset = sync.offset & ~((uint64_t)line - 1);
            uint64_t end =
                (sync.offset + sync.size + line - 1) & ~((uint64_t)line - 1);
            if (end > synced->mem.size) {
                end = synced->mem.size;
            }
            to_device_size = end - to_device_offset;
            snprintf(to_device_name, sizeof(to_device_name),
                     "sync-%04u-buffer-%04u.bin", ++sync_sequence, synced->id);
            save_bytes(to_device_name, (char *)synced->ptr + to_device_offset,
                       to_device_size);
        }
    }
    if (submit) {
        struct rknpu_submit *s = arg;
        if (s->flags &
            (RKNPU_JOB_NONBLOCK | RKNPU_JOB_FENCE_IN | RKNPU_JOB_FENCE_OUT)) {
            fail("asynchronous submit needs completion tracking");
        }
        ++sequence;
        fprintf(events,
                "{\"event\":\"submit_begin\",\"submit\":%u,\"fd\":%d,"
                "\"core_mask\":%u,\"domain\":%u}\n",
                sequence, fd, s->core_mask, s->iommu_domain_id);
        snapshot(fd, "before");
        marker("begin");
    }
    int rc = real_ioctl(fd, kernel_request, kernel_arg);
    int saved_errno = errno;
    if (arg != kernel_arg && rc == 0) {
        memcpy(arg, kernel_arg, _IOC_SIZE(kernel_request));
    }
    if (synced && rc == 0) {
        if (sync.flags & RKNPU_MEM_SYNC_TO_DEVICE) {
            fprintf(
                events,
                "{\"event\":\"cache_sync\",\"after_submit\":%u,\"buffer\":%u,"
                "\"flags\":1,\"offset\":%" PRIu64 ",\"size\":%" PRIu64
                ",\"file\":\"%s\"}\n",
                sequence, synced->id, to_device_offset, to_device_size,
                to_device_name);
        }
        if (sync.flags & RKNPU_MEM_SYNC_FROM_DEVICE) {
            char name[128];
            snprintf(name, sizeof(name), "sync-%04u-buffer-%04u.bin",
                     ++sync_sequence, synced->id);
            save_bytes(name, (char *)synced->ptr + sync.offset, sync.size);
            fprintf(
                events,
                "{\"event\":\"cache_sync\",\"after_submit\":%u,\"buffer\":%u,"
                "\"flags\":2,\"offset\":%" PRIu64 ",\"size\":%" PRIu64
                ",\"file\":\"%s\"}\n",
                sequence, synced->id, (uint64_t)sync.offset,
                (uint64_t)sync.size, name);
        }
    }
    if (submit) {
        marker("end");
    }
    if (rc == 0 && request == DRM_IOCTL_RKNPU_MEM_CREATE) {
        struct rknpu_mem_create *m = arg;
        struct buffer *b = NULL;
        for (size_t i = 0; i < buffer_count; ++i) {
            if (!buffers[i].used) {
                b = &buffers[i];
                break;
            }
        }
        if (!b) {
            struct buffer *grown =
                realloc(buffers, (buffer_count + 1) * sizeof(*buffers));
            if (!grown) {
                fail("allocate buffer tracking");
            }
            buffers = grown;
            b = &buffers[buffer_count++];
        }
        *b =
            (struct buffer){.used = true, .fd = fd, .id = ++next_id, .mem = *m};
        fprintf(events,
                "{\"event\":\"allocate\",\"buffer\":%u,\"fd\":%d,"
                "\"iova\":%" PRIu64 ",\"size\":%" PRIu64 ","
                "\"domain\":%d,\"flags\":%u}\n",
                b->id, fd, (uint64_t)m->dma_addr, (uint64_t)m->size,
                m->iommu_domain_id, m->flags);
    } else if (rc == 0 && request == DRM_IOCTL_PRIME_HANDLE_TO_FD) {
        struct drm_prime_handle *prime = arg;
        struct buffer *b = find(fd, prime->handle);
        struct stat st;
        struct dma_alias *alias = malloc(sizeof(*alias));
        if (!alias || fstat(prime->fd, &st)) {
            fail("track exported dma-buf");
        }
        *alias = (struct dma_alias){.next = aliases,
                                    .fd = prime->fd,
                                    .buffer = b->id,
                                    .device = st.st_dev,
                                    .inode = st.st_ino};
        aliases = alias;
    } else if (rc == 0 && request == DRM_IOCTL_PRIME_FD_TO_HANDLE) {
        struct drm_prime_handle *prime = arg;
        struct buffer *b = alias_buffer(prime->fd);
        if (!b || b->mem.handle != prime->handle) {
            fail("unexpected imported handle");
        }
    } else if (rc == 0 && request == DRM_IOCTL_RKNPU_MEM_MAP) {
        struct rknpu_mem_map *m = arg;
        struct buffer *b = find(fd, m->handle);
        b->map_offset = m->offset;
        b->has_offset = true;
    } else if (rc == 0 && (request == DRM_IOCTL_RKNPU_MEM_DESTROY ||
                           request == DRM_IOCTL_GEM_CLOSE)) {
        uint32_t handle;
        memcpy(&handle, arg, sizeof(handle));
        struct buffer *b = find(fd, handle);
        fprintf(events, "{\"event\":\"free\",\"buffer\":%u}\n", b->id);
        b->used = false;
    }
    if (submit) {
        fprintf(events,
                "{\"event\":\"submit_end\",\"submit\":%u,\"result\":%d,"
                "\"errno\":%d}\n",
                sequence, rc, rc < 0 ? saved_errno : 0);
        if (!rc) {
            snapshot(fd, "after");
        }
        if (rc) {
            fprintf(events,
                    "{\"event\":\"end\",\"submits\":%u,\"failed_submit\":%u}\n",
                    sequence, sequence);
            if (fclose(events)) {
                _exit(125);
            }
            events = NULL;
            _exit(124);
        }
    }
    if (ferror(events)) {
        fail("write acquisition log");
    }
    pthread_mutex_unlock(&capture_lock);
    errno = saved_errno;
    return rc;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
    if (!getenv("MFCP_CAPTURE_DIR")) {
        return (void *)syscall(SYS_mmap, addr, len, prot, flags, fd, offset);
    }
    if (pthread_mutex_trylock(&capture_lock)) {
        fail("overlapping host mmap");
    }
    if (flags & MAP_FIXED) {
        uintptr_t start = (uintptr_t)addr;
        if (len > UINTPTR_MAX - start) {
            fail("invalid mapping range");
        }
        for (size_t i = 0; i < buffer_count; ++i) {
            uintptr_t mapped = (uintptr_t)buffers[i].ptr;
            if (buffers[i].used && mapped &&
                start < mapped + buffers[i].mapped && mapped < start + len) {
                fail("MAP_FIXED replaces a captured mapping");
            }
        }
    }
    struct buffer *alias = alias_buffer(fd);
    bool tracked = is_npu(fd) || alias;
    void *p = (void *)syscall(SYS_mmap, addr, len, prot, flags, fd, offset);
    int saved_errno = errno;
    if (p == MAP_FAILED || !tracked || !active()) {
        pthread_mutex_unlock(&capture_lock);
        errno = saved_errno;
        return p;
    }
    if (!(prot & PROT_READ) || !(flags & MAP_SHARED)) {
        fail("capture needs a readable shared mapping");
    }
    for (size_t i = 0; i < buffer_count; ++i) {
        struct buffer *b = &buffers[i];
        if (b->used && ((b->fd == fd && b->has_offset &&
                         b->map_offset == (uint64_t)offset) ||
                        (b == alias && offset == 0))) {
            if (b->ptr) {
                fail("multiple mappings need alias tracking");
            }
            b->ptr = p;
            b->mapped = mapping_size(len);
            if ((b->mem.flags & RKNPU_MEM_CACHEABLE) && !b->initial_saved) {
                char name[80];
                if (b->mapped < b->mem.size) {
                    fail("partial initial cached mapping");
                }
                snprintf(name, sizeof(name), "initial-buffer-%04u.bin", b->id);
                save_bytes(name, p, b->mem.size);
                fprintf(events,
                        "{\"event\":\"initial\",\"buffer\":%u,\"file\":\"%s\","
                        "\"size\":%" PRIu64 "}\n",
                        b->id, name, (uint64_t)b->mem.size);
                b->initial_saved = true;
            }
            pthread_mutex_unlock(&capture_lock);
            errno = saved_errno;
            return p;
        }
    }
    fail("untracked mmap");
    return p;
}

int munmap(void *addr, size_t len)
{
    if (!getenv("MFCP_CAPTURE_DIR")) {
        return syscall(SYS_munmap, addr, len);
    }
    if (pthread_mutex_trylock(&capture_lock)) {
        fail("overlapping host munmap");
    }
    uintptr_t start = (uintptr_t)addr;
    if (len > UINTPTR_MAX - start) {
        fail("invalid unmap range");
    }
    for (size_t i = 0; i < buffer_count; ++i) {
        struct buffer *b = &buffers[i];
        uintptr_t mapped = (uintptr_t)b->ptr;
        if (b->used && mapped && start < mapped + b->mapped &&
            mapped < start + len) {
            if (start > mapped ||
                start + mapping_size(len) < mapped + b->mapped) {
                fail("partial unmap needs range tracking");
            }
        }
    }
    int rc = syscall(SYS_munmap, addr, len);
    int saved_errno = errno;
    if (rc == 0) {
        for (size_t i = 0; i < buffer_count; ++i) {
            struct buffer *b = &buffers[i];
            uintptr_t mapped = (uintptr_t)b->ptr;
            if (b->used && mapped >= start && mapped < start + len) {
                b->ptr = NULL;
            }
        }
    }
    pthread_mutex_unlock(&capture_lock);
    errno = saved_errno;
    return rc;
}

void *mmap64(void *addr, size_t len, int prot, int flags, int fd,
             off64_t offset)
{
    return mmap(addr, len, prot, flags, fd, offset);
}

static void __attribute__((destructor)) finish(void)
{
    if (events) {
        if (owner_pid != getpid()) {
            fail("capture across fork needs process tracking");
        }
        if (fprintf(events, "{\"event\":\"end\",\"submits\":%u}\n", sequence) <
                0 ||
            fclose(events)) {
            _exit(125);
        }
        close(marker_fd);
    }
}
