// SPDX-License-Identifier: CC0-1.0
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e6+t.tv_nsec/1e3;}
int main(void){libusb_context*c;libusb_init(&c);libusb_device_handle*h=libusb_open_device_with_vid_pid(c,0x1d50,0x6171);
libusb_claim_interface(h,0);unsigned char b[1024]={0};int g;double to=0,ti=0;int n=2000;
for(int i=0;i<n;i++){double t0=now();libusb_bulk_transfer(h,1,b,8,&g,1000);double t1=now();libusb_bulk_transfer(h,0x81,b,1024,&g,1000);double t2=now();to+=t1-t0;ti+=t2-t1;}
printf("OUT %.1f us  IN(wait echo) %.1f us\n",to/n,ti/n);}
