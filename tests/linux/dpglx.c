#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
static int deep(int n){ volatile char buf[1024]; buf[0]=(char)n; if(n==0) return buf[0]; return deep(n-1)+buf[0]%2; }
int main(void){
    size_t big = 300ul<<20;                                   /* more than 1/2 of the RAM in QEMU: only works when lazy */
    unsigned char *m = mmap(0, big, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    printf("mmap 300 MB: %s\n", m==MAP_FAILED?"FAILED":"ok");
    int ok=1; for(size_t i=0;i<big;i+=1<<20){ if(m[i]!=0) ok=0; m[i]=(unsigned char)(i>>20); }
    for(size_t i=0;i<big;i+=1<<20) if(m[i]!=(unsigned char)(i>>20)) ok=0;
    printf("touch every MB, zero-filled + kept: %d\n", ok);
    int fd=open("/README.TXT",O_RDONLY); char *p=mmap(0,1<<20,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    int n=read(fd,p+8192,100); printf("read() into untouched page: %d bytes\n", n);
    printf("recursion 3 MB deep: %d\n", deep(3000));
    char *h=malloc(40<<20); memset(h+(30<<20),7,1000); printf("malloc 40 MB heap: %d\n", h[(30<<20)+5]);
    munmap(m+(100<<20), 50<<20);                              /* hole in the middle of a lazy range */
    m[10<<20]=99; m[200<<20]=98; printf("after hole: %d %d\n", m[10<<20], m[200<<20]);
    pid_t c=fork(); if(c==0){ m[5<<20]=1; m[250<<20]=2; _exit(m[250<<20]==2?3:4);} int st; waitpid(c,&st,0);
    printf("fork child exit %d, parent value %d\n", WEXITSTATUS(st), m[5<<20]);
    return 0; }
