// SPDX-License-Identifier: GPL-2.0
/* Differential regression and paired, scalar userspace throughput report.
 * No timing threshold on shared CI runners. Not a physical X270 benchmark. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "lzokd_rle.h"

#define P 4096U
#define N 4096U
#define R 7U
extern unsigned baseline_alice_lzokd_workspace(void);
extern int baseline_alice_lzokd_encode(void *, const u8 *, u8 *, unsigned *);
extern int baseline_alice_lzokd_decode(void *, const u8 *, unsigned, u8 *, unsigned *);
typedef int (*enc_fn)(void *,const u8 *,u8 *,unsigned *);
typedef int (*dec_fn)(void *,const u8 *,unsigned,u8 *,unsigned *);

static uint32_t state=4599;
static uint32_t rnd(void)
{
	state^=state<<13; state^=state>>17; state^=state<<5;
	return state;
}
static uint64_t ns(void)
{
	struct timespec t;
	assert(!clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t));
	return (uint64_t)t.tv_sec*1000000000ULL+t.tv_nsec;
}
static int cmp_u64(const void *a,const void *b)
{
	uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;
	return (x>y)-(x<y);
}
static void fill(u8 *p,unsigned mode,unsigned i)
{
	unsigned period=P;
	if(mode==0)period=128U<<(i%4);
	if(mode==2)period=8U<<(i%5);
	if(mode==4)period=128;
	for(unsigned j=0;j<period;j+=4){
		uint32_t x=rnd();
		if(mode==3)x&=0x0f0f0f0fU;
		if(mode==4 && j%16)x=0;
		if(mode==5 && j%128<64)x=0;
		if(mode==6)x=0x10000000U+(x&255);
		if(mode==7 && j<2048)x=0;
		memcpy(p+j,&x,4);
	}
	for(unsigned j=period;j<P;j+=period)memcpy(p+j,p,period);
	/* Variable lanes and odd tails, not just perfectly periodic pages. */
	if(mode==2 && i%3==0)p[P-1]^=1;
}
static uint64_t encode_all(enc_fn fn,void *w,const u8 *src,u8 *out,unsigned *len)
{
	uint64_t t=ns();
	for(unsigned i=0;i<N;i++){
		len[i]=2*P;
		assert(!fn(w,src+i*P,out+i*2*P,&len[i]));
		assert(len[i] && len[i]<=P);
	}
	return ns()-t;
}
static uint64_t decode_all(dec_fn fn,void *w,const u8 *out,const unsigned *len,u8 *dec)
{
	uint64_t t=ns();
	for(unsigned i=0;i<N;i++){
		unsigned d=P;
		assert(!fn(w,out+i*2*P,len[i],dec+i*P,&d)&&d==P);
	}
	return ns()-t;
}
int main(void)
{
	const char *names[]={"periodic128-1024","random","short-period","low-nibble","sparse-periodic","mixed-zero","narrow-word","half-zero"};
	u8 *src=malloc(N*P),*out[2]={malloc(N*2*P),malloc(N*2*P)},*dec=malloc(N*P);
	void *w[2]={malloc(baseline_alice_lzokd_workspace()),malloc(alice_lzokd_workspace())};
	unsigned *len[2]={malloc(N*sizeof(unsigned)),malloc(N*sizeof(unsigned))};
	enc_fn enc[]={baseline_alice_lzokd_encode,alice_lzokd_encode};
	dec_fn decfn[]={baseline_alice_lzokd_decode,alice_lzokd_decode};
	assert(src&&out[0]&&out[1]&&dec&&w[0]&&w[1]&&len[0]&&len[1]);
	for(unsigned mode=0;mode<8;mode++){
		uint64_t et[2][R],dt[2][R],size=0;
		for(unsigned i=0;i<N;i++)fill(src+i*P,mode,i);
		for(unsigned r=0;r<=R;r++){
			for(unsigned j=0;j<2;j++){
				unsigned k=(r+j)&1;
				uint64_t e=encode_all(enc[k],w[k],src,out[k],len[k]);
				uint64_t d=decode_all(decfn[k],w[k],out[k],len[k],dec);
				assert(!memcmp(src,dec,N*P));
				if(r){et[k][r-1]=e;dt[k][r-1]=d;}
			}
			for(unsigned i=0;i<N;i++){
				assert(len[0][i]==len[1][i]);
				assert(!memcmp(out[0]+i*2*P,out[1]+i*2*P,len[0][i]));
			}
		}
		for(unsigned i=0;i<N;i++)size+=len[1][i];
		for(unsigned k=0;k<2;k++){
			qsort(et[k],R,sizeof(uint64_t),cmp_u64);
			qsort(dt[k],R,sizeof(uint64_t),cmp_u64);
		}
		printf("%-20s encode CPU %.0f -> %.0f MB/s; decode CPU %.0f -> %.0f MB/s; bytes %llu\n",names[mode],
		       N*P*1000.0/et[0][R/2],N*P*1000.0/et[1][R/2],
		       N*P*1000.0/dt[0][R/2],N*P*1000.0/dt[1][R/2],(unsigned long long)size);
	}
	printf("PASS NX64-R2 32768 distinct pages, byte-identical streams and round trips (8 paired rounds)\n");
	free(src);free(out[0]);free(out[1]);free(dec);free(w[0]);free(w[1]);free(len[0]);free(len[1]);
}
