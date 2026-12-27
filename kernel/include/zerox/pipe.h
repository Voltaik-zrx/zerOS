#ifndef ZEROX_PIPE_H
#define ZEROX_PIPE_H

#include <zerox/types.h>

struct file;

int pipe_create(struct file **read_file, struct file **write_file);
void pipe_file_release(struct file *file);
int64_t pipe_read_user(struct file *file, uint64_t user_buf, size_t len);
int64_t pipe_write_user(struct file *file, uint64_t user_buf, size_t len);

#endif
