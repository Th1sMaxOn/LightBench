#include "imu_async.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    ImuTransfer t;IoStep s;
    assert(!imu_transfer_begin(&t,0,true,0,15,0));
    assert(imu_transfer_begin(&t,0x3b,true,0,14,0));
    assert(imu_transfer_step(&t,IO_BUSY,0,0).kind==IO_NONE);
    s=imu_transfer_step(&t,0,0,0);assert(s.kind==IO_START_TX&&s.count==1);
    s=imu_transfer_step(&t,IO_TX,0,1);assert(s.kind==IO_WRITE&&s.byte==0x3b);
    assert(imu_transfer_step(&t,IO_STOP,0,1).kind==IO_FINISH&&!t.done);
    s=imu_transfer_step(&t,0,0,1);assert(s.kind==IO_START_RX&&s.count==14);
    for(unsigned i=0;i<14;++i)assert(imu_transfer_step(&t,IO_RX,(uint8_t)i,2).kind==IO_READ);
    assert(imu_transfer_step(&t,IO_STOP,0,3).kind==IO_FINISH&&t.done&&t.result==BUS_OK);
    for(unsigned i=0;i<14;++i)assert(t.data[i]==i);
    assert(imu_transfer_step(&t,IO_NACK,0,4).kind==IO_NONE);
    assert(imu_transfer_begin(&t,0,true,0,1,100));
    assert(imu_transfer_step(&t,IO_BUSY,0,109).kind==IO_NONE);
    assert(imu_transfer_step(&t,IO_BUSY,0,110).kind==IO_ABORT&&t.result==BUS_TIMEOUT);
    assert(imu_transfer_begin(&t,0,true,0,1,UINT32_MAX-5));
    assert(imu_transfer_step(&t,IO_BUSY,0,4).kind==IO_ABORT&&t.result==BUS_TIMEOUT);
    for(unsigned f=IO_NACK;f<=IO_ERROR;f<<=1){
        assert(imu_transfer_begin(&t,0,true,0,1,0));
        assert(imu_transfer_step(&t,f,0,0).kind==IO_ABORT);
        assert(t.result==(f==IO_NACK?BUS_NACK:BUS_ERROR));
    }
    uint8_t v[]={19,3,0,0};assert(imu_transfer_begin(&t,0x19,false,v,4,0));
    s=imu_transfer_step(&t,0,0,0);assert(s.kind==IO_START_TX&&s.count==5);
    for(unsigned i=0;i<5;++i){s=imu_transfer_step(&t,IO_TX,0,1);assert(s.kind==IO_WRITE&&s.byte==(i?v[i-1]:0x19));}
    assert(imu_transfer_step(&t,IO_STOP,0,2).kind==IO_FINISH&&t.done);
    puts("imu_async: read/write, bounded busy/NACK/error/timeout and wrap passed");
}
