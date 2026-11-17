#include <stdio.h>
#include <time.h>
int main(void){ struct timespec a,b,r={0,300000000L}; clock_gettime(CLOCK_MONOTONIC,&a); nanosleep(&r,0); clock_gettime(CLOCK_MONOTONIC,&b);
    long dt=(b.tv_sec-a.tv_sec)*1000+(b.tv_nsec-a.tv_nsec)/1000000; printf("nsl: dt=%ld ok=%d\n",dt,dt>=290&&dt<360); return 0; }
