#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "lzokd_rle.h"
#define P 4096
extern int nx59enc(void*,const u8*,u8*,unsigned*);
extern int nx59dec(const u8*,unsigned,u8*,unsigned*);
#define nx63enc alice_lzokd_encode
#define nx62enc alice_nx63_fallback_encode
#define nx63dec(p,n,q,d) alice_lzokd_decode(work,p,n,q,d)
static uint32_t state=0x84731599;
static uint32_t rnd(void){state^=state<<13;state^=state>>17;state^=state<<5;return state;}
int main(void){
 u8 *src=malloc(P),*out=malloc(8192+16),*dec=malloc(P+16),*old=malloc(8192),*work=malloc(alice_lzokd_workspace()+16),*legacy=malloc(8192),*ld=malloc(8192);
 assert(src&&out&&dec&&old&&work&&legacy&&ld);
 assert(alice_lzokd_workspace()==28672);
 memset(work+alice_lzokd_workspace(),0xc3,16);unsigned modes[256]={0},raw=0,worse=0,maxloss=0,valid=0;
 for(unsigned i=0;i<36000;i++){
  unsigned c=i%18,w=c>=4&&c<=6?4:8;
  uint64_t base=0x0000001000000000ULL+((uint64_t)(rnd()&65535)<<16);
  for(unsigned j=0;j<P;j+=w){
   unsigned r=rnd(),t=rnd();uint64_t v;
   switch(c){
   case 0:v=base+(r&65535);break;
   case 1:v=t%5<2?0:base+(r&32767);break;
   case 2:v=base+((uint64_t)(t%4)<<24)+(r&65535);break;
   case 3:v=base+((uint64_t)(t%20)<<32)+r;break;
   case 4:v=(uint32_t)(base>>8)+(r&1023);break;
   case 5:v=0x10000000U+((t%3)<<20)+(r&255);break;
   case 6:v=t%4==0?0:0x30000000U+(r&255);break;
   case 7:v=((uint64_t)t<<32)|r;break;
   case 8:v=UINT64_MAX-(r&255);break;
   case 9:v=j%128?base:0;break;
   case 10:v=(j%128<64)?0:base+(r&15);break;
   case 11:v=0;break;
   case 12:v=(r&1)?0:(((uint64_t)t<<32)|r);break;
   case 13:v=(r&0x0f0f0f0fU)|((uint64_t)(t&0x0f0f0f0fU)<<32);break;
   case 14:v=j%128<64?0:(((uint64_t)t<<32)|r);break;
   case 15:v=(uint64_t)(j%53)*0x0101010101010101ULL;break;
   case 16:v=(uint64_t)(r&0x7f7f7f7fU)|((uint64_t)(t&0x7f7f7f7fU)<<32);break;
   default:v=(j<2048)?(((uint64_t)t<<32)|r):0;break;
   }memcpy(src+j,&v,w);
  }
  unsigned n=8192,o=8192,d=P;
  memset(out+8192,0x5a,16);memset(dec+P,0x5a,16);
  assert(!nx63enc(work,src,out,&n));assert(n&&n<=P);
  assert(!nx62enc(work,src,old,&o));assert(o&&o<=P);
  if(n==P)raw++;else modes[out[0]]++;
  if(n>o){worse++;if(n-o>maxloss)maxloss=n-o;}
  u8 *exact=malloc(n);assert(exact);memcpy(exact,out,n);
  assert(!nx63dec(exact,n,dec,&d)&&d==P&&!memcmp(src,dec,P));
  free(exact);d=P;assert(!nx63dec(old,o,dec,&d)&&d==P&&!memcmp(src,dec,P));
  unsigned l=8192;assert(!nx59enc(legacy,src,ld,&l)&&l&&l<=P);
  d=P;assert(!nx63dec(ld,l,dec,&d)&&d==P&&!memcmp(src,dec,P));
  for(unsigned j=0;j<16;j++)assert(work[alice_lzokd_workspace()+j]==0xc3);
  /* Exercise the crypto contract's output length guards. */
  d=P-1;assert(nx63dec(out,n,dec,&d)<0);
  unsigned cap=8191;assert(nx63enc(work,src,out,&cap)<0);
  for(unsigned j=0;j<16;j++)assert(out[8192+j]==0x5a&&dec[P+j]==0x5a);
  for(unsigned j=0;j<4;j++){
   unsigned len=rnd()%n;u8*bad=malloc(len?len:1);memcpy(bad,out,len);d=P;
   int rc=nx63dec(bad,len,dec,&d);if(!rc){assert(d==P);valid++;}
   free(bad);
  }
 }
 for(unsigned i=0;i<180000;i++){
  unsigned n=rnd()%4096,d=P;u8*p=malloc(n?n:1);
  for(unsigned j=0;j<n;j++)p[j]=rnd();if(n)p[0]=0xa2+i%7;
  int rc=nx63dec(p,n,dec,&d);if(!rc){assert(d==P);valid++;}
  for(unsigned j=0;j<16;j++)assert(dec[P+j]==0x5a);free(p);
 }
 printf("PASS NX63 36000 round trips + 36000 NX62 + 36000 exact NX59 compatibility; BDI %u, partial word %u, raw %u\n",modes[0xa7],modes[0xa8],raw);
 printf("NX63 size regression vs NX62 on targeted set: %u pages, max +%u B\n",worse,maxloss);
 printf("PASS NX63 324000 malformed/truncated inputs exercised, %u syntactically accepted\n",valid);
 free(src);free(out);free(dec);free(old);free(work);free(legacy);free(ld);
}
