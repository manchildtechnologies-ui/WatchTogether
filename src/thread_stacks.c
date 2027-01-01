/* Watch Together - threads that libraries start get a 1 MiB stack instead of the PS5's 64 KiB.
 * Used through the linker's --wrap. SPDX-License-Identifier: GPL-3.0-or-later */
#include <pthread.h>
#include <stddef.h>

int __real_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg);

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg)
{
    pthread_attr_t larger;
    int rc;
    if (attr != NULL || pthread_attr_init(&larger) != 0)
        return __real_pthread_create(thread, attr, run, arg);
    (void)pthread_attr_setstacksize(&larger, 1024 * 1024);
    rc = __real_pthread_create(thread, &larger, run, arg);
    (void)pthread_attr_destroy(&larger);
    return rc;
}
