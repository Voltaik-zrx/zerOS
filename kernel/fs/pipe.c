/* Bounded anonymous pipes with scheduler-backed blocking endpoints. */

#include <zerox/pipe.h>
#include <zerox/file.h>
#include <zerox/kheap.h>
#include <zerox/proc.h>
#include <zerox/string.h>
#include <zeros/syscall.h>

struct pipe_state {
    uint32_t head;
    uint32_t count;
    uint32_t readers;
    uint32_t writers;
    uint8_t read_wait_key;
    uint8_t write_wait_key;
    uint8_t data[ZPIPE_BUF_SIZE];
};

static struct file *pipe_file_alloc(struct pipe_state *pipe, int endpoint)
{
    struct file *file = kzalloc(sizeof(*file));
    if (file == NULL) {
        return NULL;
    }
    file->refs = 1;
    file->type = (uint32_t)endpoint;
    file->flags = endpoint == FILE_TYPE_PIPE_READ ? ZO_RDONLY : ZO_WRONLY;
    file->pipe = pipe;
    return file;
}

int pipe_create(struct file **read_file, struct file **write_file)
{
    if (read_file == NULL || write_file == NULL) {
        return -ZE_INVAL;
    }
    struct pipe_state *pipe = kzalloc(sizeof(*pipe));
    if (pipe == NULL) {
        return -ZE_NOMEM;
    }
    struct file *r = pipe_file_alloc(pipe, FILE_TYPE_PIPE_READ);
    struct file *w = pipe_file_alloc(pipe, FILE_TYPE_PIPE_WRITE);
    if (r == NULL || w == NULL) {
        kfree(r);
        kfree(w);
        kfree(pipe);
        return -ZE_NOMEM;
    }
    pipe->readers = 1;
    pipe->writers = 1;
    *read_file = r;
    *write_file = w;
    return 0;
}

void pipe_file_release(struct file *file)
{
    struct pipe_state *pipe = file->pipe;
    if (pipe == NULL) {
        return;
    }
    if (file->type == FILE_TYPE_PIPE_READ) {
        if (pipe->readers > 0) {
            pipe->readers--;
        }
        proc_wake_channel(&pipe->write_wait_key);
    } else if (file->type == FILE_TYPE_PIPE_WRITE) {
        if (pipe->writers > 0) {
            pipe->writers--;
        }
        proc_wake_channel(&pipe->read_wait_key);
    }
    if (pipe->readers == 0 && pipe->writers == 0) {
        kfree(pipe);
    }
}

int64_t pipe_read_user(struct file *file, uint64_t user_buf, size_t len)
{
    if (file == NULL || file->type != FILE_TYPE_PIPE_READ || file->pipe == NULL) {
        return -ZE_BADF;
    }
    if (len == 0) {
        return 0;
    }
    struct pipe_state *pipe = file->pipe;
    while (pipe->count == 0) {
        if (pipe->writers == 0) {
            return 0;
        }
        if (file->flags & ZO_NONBLOCK) {
            return -ZE_AGAIN;
        }
        if (proc_block_on(&pipe->read_wait_key) != 0) {
            return -ZE_INTR;
        }
    }

    size_t n = len;
    if (n > pipe->count) {
        n = pipe->count;
    }
    if (n > ZPIPE_BUF_SIZE - pipe->head) {
        n = ZPIPE_BUF_SIZE - pipe->head;
    }
    uint8_t tmp[ZPIPE_BUF_SIZE];
    memcpy(tmp, pipe->data + pipe->head, n);
    if (copy_to_user(user_buf, tmp, n) != 0) {
        return -ZE_FAULT;
    }
    pipe->head = (pipe->head + (uint32_t)n) % ZPIPE_BUF_SIZE;
    pipe->count -= (uint32_t)n;
    proc_wake_channel(&pipe->write_wait_key);
    return (int64_t)n;
}

int64_t pipe_write_user(struct file *file, uint64_t user_buf, size_t len)
{
    if (file == NULL || file->type != FILE_TYPE_PIPE_WRITE || file->pipe == NULL) {
        return -ZE_BADF;
    }
    if (len == 0) {
        return 0;
    }
    struct pipe_state *pipe = file->pipe;
    if (len <= ZPIPE_BUF_SIZE) {
        while (ZPIPE_BUF_SIZE - pipe->count < len && pipe->readers != 0) {
            if (file->flags & ZO_NONBLOCK) {
                return -ZE_AGAIN;
            }
            if (proc_block_on(&pipe->write_wait_key) != 0) {
                return -ZE_INTR;
            }
        }
        if (pipe->readers == 0) {
            return -ZE_PIPE;
        }
        uint8_t atomic_data[ZPIPE_BUF_SIZE];
        if (copy_from_user(atomic_data, user_buf, len) != 0) {
            return -ZE_FAULT;
        }
        size_t tail = (pipe->head + pipe->count) % ZPIPE_BUF_SIZE;
        size_t first = len;
        if (first > ZPIPE_BUF_SIZE - tail) {
            first = ZPIPE_BUF_SIZE - tail;
        }
        memcpy(pipe->data + tail, atomic_data, first);
        if (first < len) {
            memcpy(pipe->data, atomic_data + first, len - first);
        }
        pipe->count += (uint32_t)len;
        proc_wake_channel(&pipe->read_wait_key);
        return (int64_t)len;
    }

    size_t done = 0;
    uint8_t tmp[256];
    while (done < len) {
        if (pipe->readers == 0) {
            return done != 0 ? (int64_t)done : -ZE_PIPE;
        }
        while (pipe->count == ZPIPE_BUF_SIZE && pipe->readers != 0) {
            if (file->flags & ZO_NONBLOCK) {
                return done != 0 ? (int64_t)done : -ZE_AGAIN;
            }
            if (proc_block_on(&pipe->write_wait_key) != 0) {
                return done != 0 ? (int64_t)done : -ZE_INTR;
            }
        }
        if (pipe->readers == 0) {
            return done != 0 ? (int64_t)done : -ZE_PIPE;
        }
        size_t tail = (pipe->head + pipe->count) % ZPIPE_BUF_SIZE;
        size_t n = len - done;
        if (n > sizeof(tmp)) {
            n = sizeof(tmp);
        }
        size_t free_bytes = ZPIPE_BUF_SIZE - pipe->count;
        if (n > free_bytes) {
            n = free_bytes;
        }
        size_t to_end = ZPIPE_BUF_SIZE - tail;
        if (n > to_end) {
            n = to_end;
        }
        if (copy_from_user(tmp, user_buf + done, n) != 0) {
            return done != 0 ? (int64_t)done : -ZE_FAULT;
        }
        memcpy(pipe->data + tail, tmp, n);
        pipe->count += (uint32_t)n;
        done += n;
        proc_wake_channel(&pipe->read_wait_key);
    }
    return (int64_t)done;
}
