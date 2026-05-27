#ifndef KELPSCHAT_THREAD_H
#define KELPSCHAT_THREAD_H

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HANDLE thread_t;
typedef HANDLE mutex_t;
typedef DWORD thread_return_t;
#define THREAD_CALL WINAPI
#define THREAD_RETURN 0
#else
#include <pthread.h>
typedef pthread_t thread_t;
typedef pthread_mutex_t mutex_t;
typedef void *thread_return_t;
#define THREAD_CALL
#define THREAD_RETURN NULL
#endif

typedef thread_return_t (THREAD_CALL *thread_fn)(void *arg);

int thread_create(thread_t *thread, thread_fn fn, void *arg);
void thread_detach(thread_t thread);
void thread_join(thread_t thread);
int mutex_init(mutex_t *mutex);
void mutex_destroy(mutex_t *mutex);
void mutex_lock(mutex_t *mutex);
void mutex_unlock(mutex_t *mutex);

#endif
