#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>
#define N (32u<<20)
static unsigned char *b;
static long ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000+t.tv_nsec/1000000; }
static int check(unsigned char *p, size_t lo, size_t hi, int mul){ for(size_t i=lo;i<hi;i+=4093) if(p[i]!=(unsigned char)(i*mul)) return 0; return 1; }
int main(void){
    b = malloc(N); for(size_t i=0;i<N;i++) b[i]=(unsigned char)i;
    long t0=ms(); pid_t c=fork();
    if(c==0){ long t1=ms(); for(size_t i=0;i<N/2;i++) b[i]=(unsigned char)(i*3);       /* child rewrites the first half */
        printf("child: first half own=%d, second half shared=%d (%ld ms)\n", check(b,0,N/2,3), check(b,N/2,N,1), ms()-t1); fflush(stdout); _exit(5); }
    long fk=ms()-t0; int st; 
    for(size_t i=N/2;i<N;i+=2) b[i]^=0; b[N-1]=(unsigned char)(N-1);   /* parent writes while the child may still run */
    waitpid(c,&st,0);
    printf("parent: fork took %ld ms, child exit %d, first half untouched=%d, second half=%d\n", fk, WEXITSTATUS(st), check(b,0,N/2,1), check(b,N/2,N,1));
    /* many forks in a row: exit without touching memory must give everything back */
    for(int k=0;k<20;k++){ pid_t d=fork(); if(d==0) _exit(0); waitpid(d,&st,0); }
    printf("20 forks ok, parent still intact=%d\n", check(b,0,N,1)); return 0; }
