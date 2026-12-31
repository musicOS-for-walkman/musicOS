/* core/session_path.h - path quoting for session.queue (see session.c). */
#ifndef PLAYER_CORE_SESSION_PATH_H
#define PLAYER_CORE_SESSION_PATH_H

#include <stddef.h>

void session_queue_path_write(char *out, size_t cap, const char *path);
void session_queue_path_read(char *out, size_t cap, const char *value);

#endif /* PLAYER_CORE_SESSION_PATH_H */
