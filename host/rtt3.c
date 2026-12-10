// SPDX-License-Identifier: CC0-1.0
// IN transfer submitted before OUT, then wait for IN: one host wait per exchange.
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e6+t.tv_nsec/1e3;}
static int done_in, done_out;
static void cb(struct libusb_transfer*t){*(int*)t->user_data=1;}
static int cmpd(const void*a,const void*b){double x=*(double*)a,y=*(double*)b;return x<y?-1:x>y;}
int main(int argc,char**argv){int size=argc>1?atoi(argv[1]):8;libusb_context*c;libusb_init(&c);
libusb_device_handle*h=libusb_open_device_with_vid_pid(c,0x1d50,0x6171);libusb_claim_interface(h,0);
unsigned char o[4096]={0},in[4608];int n=2000;double t[2000];
struct libusb_transfer*ti=libusb_alloc_transfer(0),*to=libusb_alloc_transfer(0);
for(int i=0;i<n+50;i++){done_in=done_out=0;
 double t0=now();
 libusb_fill_bulk_transfer(ti,h,0x81,in,sizeof in,cb,&done_in,1000);libusb_submit_transfer(ti);
 libusb_fill_bulk_transfer(to,h,0x01,o,size,cb,&done_out,1000);libusb_submit_transfer(to);
 while(!done_in||!done_out)libusb_handle_events_completed(c,NULL);
 if(i>=50)t[i-50]=now()-t0;}
qsort(t,n,sizeof(double),cmpd);double s=0;for(int i=0;i<n;i++)s+=t[i];
printf("async size %4d avg %.1f us p50 %.1f p99 %.1f\n",size,s/n,t[n/2],t[n*99/100]);}
