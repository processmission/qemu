/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Native Rocket GEM capture at CPU/device ownership boundaries. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "rocket_accel.h"

typedef struct Buffer {
    struct Buffer *next;
    int fd;
    unsigned id, handle;
    size_t size;
    void *mapping;
} Buffer;

static Buffer *buffers;
static unsigned sequence, next_buffer;
static FILE *events;
static int marker_fd = -1;
static pid_t owner;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void fail(const char *message)
{
    fprintf(stderr, "rocket capture: %s (errno=%d)\n", message, errno);
    if (events) {
        fprintf(events, "{\"event\":\"invalid\"}\n");
        fflush(events);
    }
    _exit(125);
}

static bool selected(int fd)
{
    const char *device = getenv("MFCP_NPU_DEVICE");
    struct stat actual, expected;

    return getenv("MFCP_CAPTURE_DIR") && device &&
           !fstat(fd, &actual) && !stat(device, &expected) &&
           S_ISCHR(actual.st_mode) && actual.st_rdev == expected.st_rdev;
}

static void start(void)
{
    char path[4096];
    const char *marker = getenv("MFCP_TRACE_MARKER");
    int fd, length;

    if (owner && owner != getpid()) {
        fail("inherited contexts require process tracking");
    }
    owner = getpid();
    if (events) {
        return;
    }
    length = snprintf(path, sizeof(path), "%s/acquisition.jsonl",
                      getenv("MFCP_CAPTURE_DIR"));
    if (length < 0 || (size_t)length >= sizeof(path) || !marker) {
        fail("capture paths");
    }
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) {
        fail("open acquisition log");
    }
    events = fdopen(fd, "w");
    if (!events) {
        fail("open acquisition log");
    }
    setvbuf(events, NULL, _IOLBF, 0);
    marker_fd = open(marker, O_WRONLY | O_CLOEXEC);
    if (marker_fd < 0) {
        fail("open trace marker");
    }
    fprintf(events, "{\"event\":\"begin\",\"format\":\"rocket-acquisition\","
                    "\"version\":1,\"pid\":%d}\n", getpid());
}

static void marker(const char *phase)
{
    char text[80];
    int length = snprintf(text, sizeof(text), "rocket-capture %s %u\n",
                          phase, sequence);
    if (write(marker_fd, text, length) != length) {
        fail("write marker");
    }
}

static Buffer *find(int fd, unsigned handle)
{
    for (Buffer *b = buffers; b; b = b->next) {
        if (b->fd == fd && b->handle == handle) {
            return b;
        }
    }
    fail("unknown GEM buffer");
    return NULL;
}

static void snapshot(Buffer *b)
{
    char name[80], path[4096];
    FILE *file;
    int length;

    snprintf(name, sizeof(name), "%u-%u.bin", sequence, b->id);
    length = snprintf(path, sizeof(path), "%s/%s", getenv("MFCP_CAPTURE_DIR"),
                      name);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        fail("snapshot path");
    }
    file = fopen(path, "wx");
    if (!file || fwrite(b->mapping, 1, b->size, file) != b->size ||
        fclose(file)) {
        fail("save snapshot");
    }
    fprintf(events, ",\"data\":{\"file\":\"%s\",\"size\":%zu}", name,
            b->size);
}

static void handles(int fd, const char *name, uint64_t address, uint32_t count)
{
    const uint32_t *ids = (void *)(uintptr_t)address;
    fprintf(events, ",\"%s\":[", name);
    for (uint32_t i = 0; i < count; i++) {
        fprintf(events, "%s%u", i ? "," : "", find(fd, ids[i])->id);
    }
    fprintf(events, "]");
}

static void jobs(int fd, struct drm_rocket_submit *submit)
{
    if (submit->job_struct_size < sizeof(struct drm_rocket_job)) {
        fail("job structure too small");
    }
    fprintf(events, ",\"jobs\":[");
    for (unsigned i = 0; i < submit->job_count; i++) {
        struct drm_rocket_job *job = (void *)((uintptr_t)submit->jobs +
                                     (size_t)i * submit->job_struct_size);
        if (job->task_struct_size < sizeof(struct drm_rocket_task)) {
            fail("task structure too small");
        }
        fprintf(events, "%s{\"tasks\":[", i ? "," : "");
        for (unsigned j = 0; j < job->task_count; j++) {
            struct drm_rocket_task *task = (void *)((uintptr_t)job->tasks +
                                           (size_t)j * job->task_struct_size);
            fprintf(events, "%s{\"address\":%u,\"count\":%u}", j ? "," : "",
                    task->regcmd, task->regcmd_count);
        }
        fprintf(events, "]");
        handles(fd, "inputs", job->in_bo_handles, job->in_bo_handle_count);
        handles(fd, "outputs", job->out_bo_handles, job->out_bo_handle_count);
        fprintf(events, "}");
    }
    fprintf(events, "]");
}

int ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    void *arg;
    Buffer *b = NULL;
    int result, saved_errno;

    va_start(args, request);
    arg = va_arg(args, void *);
    va_end(args);
    if (!selected(fd)) {
        return syscall(SYS_ioctl, fd, request, arg);
    }
    if (pthread_mutex_trylock(&lock)) {
        fail("concurrent host calls require ownership tracking");
    }
    start();
    if (request == DRM_IOCTL_VERSION) {
        result = syscall(SYS_ioctl, fd, request, arg);
        saved_errno = errno;
        goto out;
    }
    if (request != DRM_IOCTL_ROCKET_CREATE_BO &&
        request != DRM_IOCTL_ROCKET_SUBMIT &&
        request != DRM_IOCTL_ROCKET_PREP_BO &&
        request != DRM_IOCTL_ROCKET_FINI_BO && request != DRM_IOCTL_GEM_CLOSE) {
        fail("unsupported ioctl");
    }
    sequence++;
    fprintf(events, "{\"event\":\"call\",\"seq\":%u,\"fd\":%d", sequence, fd);
    if (request == DRM_IOCTL_ROCKET_CREATE_BO) {
        fprintf(events, ",\"op\":\"create\"");
    } else if (request == DRM_IOCTL_ROCKET_SUBMIT) {
        fprintf(events, ",\"op\":\"submit\"");
        jobs(fd, arg);
    } else {
        b = find(fd, *(uint32_t *)arg);
        fprintf(events, ",\"op\":\"%s\",\"buffer\":%u",
                request == DRM_IOCTL_ROCKET_PREP_BO ? "prep" :
                request == DRM_IOCTL_ROCKET_FINI_BO ? "fini" : "close", b->id);
        if (request == DRM_IOCTL_ROCKET_FINI_BO) {
            snapshot(b);
        }
    }
    fprintf(events, "}\n");
    marker("begin");
    result = syscall(SYS_ioctl, fd, request, arg);
    saved_errno = errno;
    fprintf(events, "{\"event\":\"return\",\"seq\":%u,\"result\":%d,"
                    "\"errno\":%d", sequence, result, result ? saved_errno : 0);
    if (!result && request == DRM_IOCTL_ROCKET_CREATE_BO) {
        struct drm_rocket_create_bo *created = arg;
        size_t page_size = getauxval(AT_PAGESZ);
        b = calloc(1, sizeof(*b));
        if (!b) {
            fail("allocate capture buffer");
        }
        b->id = ++next_buffer;
        b->fd = fd;
        b->handle = created->handle;
        b->size = (created->size + page_size - 1) & ~(page_size - 1);
        b->mapping = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED,
                          fd, created->offset);
        if (b->mapping == MAP_FAILED) {
            fail("map capture buffer");
        }
        b->next = buffers;
        buffers = b;
        fprintf(events, ",\"buffer\":%u,\"iova\":%" PRIu64 ",\"size\":%zu",
                b->id, (uint64_t)created->dma_address, b->size);
        snapshot(b);
    } else if (!result && request == DRM_IOCTL_ROCKET_PREP_BO) {
        snapshot(b);
    } else if (!result && request == DRM_IOCTL_GEM_CLOSE) {
        munmap(b->mapping, b->size);
        b->mapping = NULL;
        b->fd = -1;
    }
    fprintf(events, "}\n");
    marker("end");
out:
    pthread_mutex_unlock(&lock);
    errno = saved_errno;
    return result;
}

int close(int fd)
{
    if (selected(fd)) {
        if (pthread_mutex_trylock(&lock)) {
            fail("concurrent close");
        }
        start();
        sequence++;
        fprintf(events, "{\"event\":\"call\",\"seq\":%u,\"fd\":%d,"
                        "\"op\":\"context-close\"}\n", sequence, fd);
        marker("begin");
        int result = syscall(SYS_close, fd);
        int saved_errno = errno;
        fprintf(events, "{\"event\":\"return\",\"seq\":%u,\"result\":%d}\n",
                sequence, result);
        marker("end");
        for (Buffer *b = buffers; b; b = b->next) {
            if (b->fd == fd) {
                munmap(b->mapping, b->size);
                b->mapping = NULL;
                b->fd = -1;
            }
        }
        pthread_mutex_unlock(&lock);
        errno = saved_errno;
        return result;
    }
    return syscall(SYS_close, fd);
}

static void __attribute__((destructor)) finish(void)
{
    if (events && owner == getpid()) {
        fprintf(events, "{\"event\":\"end\"}\n");
        fclose(events);
        syscall(SYS_close, marker_fd);
    }
}
