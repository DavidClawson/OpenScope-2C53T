#include <stdio.h>
#include "trig_edge.h"
int main(void){unsigned char b[1024];while(fread(b,1,1024,stdin)==1024){uint32_t k=0;int v=trig_edge_find_seam(b,&k);if(!v)v=trig_edge_find_seam_lpc(b,&k)?2:0;printf("%d %u\n",v,k);}}
