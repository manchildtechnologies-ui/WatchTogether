#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
static size_t limit(void){static size_t v;if(!v){char*e=getenv("LIM");v=e?strtoull(e,0,0)<<20:(size_t)1<<40;}return v;}
static size_t now,peak;static long refused;
void*__libc_malloc(size_t);void __libc_free(void*);void*__libc_memalign(size_t,size_t);void*__libc_realloc(void*,size_t);void*__libc_calloc(size_t,size_t);
static int over(size_t n){if(__atomic_load_n(&now,5)+n<=limit())return 0;__atomic_add_fetch(&refused,1,5);return 1;}
static void*note(void*p){if(p){size_t t=__atomic_add_fetch(&now,malloc_usable_size(p),5);if(t>peak)peak=t;}return p;}
int posix_memalign(void**o,size_t a,size_t n){if(over(n))return 12;void*p=note(__libc_memalign(a,n));*o=p;return p?0:12;}
void*malloc(size_t n){return over(n)?0:note(__libc_malloc(n));}
void*calloc(size_t a,size_t b){return over(a*b)?0:note(__libc_calloc(a,b));}
void*realloc(void*p,size_t n){size_t was=p?malloc_usable_size(p):0;if(n>was&&over(n))return 0;void*q=__libc_realloc(p,n);if(q||!n){__atomic_sub_fetch(&now,was,5);note(q);}return q;}
void free(void*p){if(p)__atomic_sub_fetch(&now,malloc_usable_size(p),5);__libc_free(p);}
__attribute__((destructor))static void end(void){fprintf(stderr,"heap: peak %zu KB, refused %ld\n",peak/1024,refused);}
