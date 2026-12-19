#define GPT_FIXTURE
#include <unistd.h>
#include <string.h>
#include "geometry_gpt.c"
int run(int fd,unsigned b,uint64_t sz){return check_gpt(fd,b,sz);}
