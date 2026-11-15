#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
void *kmalloc(size_t n){return malloc(n);} void kfree(void*p){free(p);}
int zinflate(const uint8_t*s,size_t n,uint8_t*d,size_t c){(void)s;(void)n;(void)d;(void)c;return -1;}
#include <stdbool.h>
bool img_decode(const uint8_t *f, size_t n, uint32_t **px, int *w, int *h);
int main(int argc,char**argv){
  FILE*f=fopen(argv[1],"rb"); fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET);
  uint8_t*b=malloc(n); fread(b,1,n,f); fclose(f);
  uint32_t*px; int w,h;
  if(!img_decode(b,n,&px,&w,&h)){puts("FAIL decode");return 1;}
  FILE*o=fopen(argv[2],"wb"); fprintf(o,"P6\n%d %d\n255\n",w,h);
  for(int i=0;i<w*h;i++){fputc(px[i]>>16,o);fputc(px[i]>>8,o);fputc(px[i],o);} fclose(o); return 0;}
