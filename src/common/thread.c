#include "thread.h"

#ifdef _WIN32
int thread_create(thread_t *thread, thread_fn fn, void *arg)
{
    *thread = CreateThread(NULL, 0, fn, arg, 0, NULL);
    return *thread == NULL ? -1 : 0;
}

void thread_detach(thread_t thread)
{
    CloseHandle(thread);
}

void thread_join(thread_t thread)
{
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}

int mutex_init(mutex_t *mutex)
{
    *mutex = CreateMutex(NULL, FALSE, NULL);
    return *mutex == NULL ? -1 : 0;
}

void mutex_destroy(mutex_t *mutex)
{
    CloseHandle(*mutex);
}

void mutex_lock(mutex_t *mutex)
{
    WaitForSingleObject(*mutex, INFINITE);
}

void mutex_unlock(mutex_t *mutex)
{
    ReleaseMutex(*mutex);
}
#else
int thread_create(thread_t *thread, thread_fn fn, void *arg)
{
    return pthread_create(thread, NULL, fn, arg);
}

void thread_detach(thread_t thread)
{
    pthread_detach(thread);
}

void thread_join(thread_t thread)
{
    pthread_join(thread, NULL);
}

int mutex_init(mutex_t *mutex)
{
    return pthread_mutex_init(mutex, NULL);
}

void mutex_destroy(mutex_t *mutex)
{
    pthread_mutex_destroy(mutex);
}

void mutex_lock(mutex_t *mutex)
{
    pthread_mutex_lock(mutex);
}

void mutex_unlock(mutex_t *mutex)
{
    pthread_mutex_unlock(mutex);
}
#endif
