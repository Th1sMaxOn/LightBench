#include "imu_async.h"
#include <string.h>
enum { START,TX,STOP_TX,TURN,RX,STOP_RX };
bool imu_transfer_begin(ImuTransfer *t,uint8_t reg,bool read,uint8_t const *data,unsigned n,uint32_t now) {
    if(!n||n>sizeof(t->data)||(!read&&!data))return false;
    *t=(ImuTransfer){.started=now,.reg=reg,.count=(uint8_t)n,.read=read,.stage=START};
    if(!read)memcpy(t->data,data,n);
    return true;
}
IoStep imu_transfer_step(ImuTransfer *t,unsigned f,uint8_t rx,uint32_t now) {
    IoStep out={IO_NONE,0,0};
    if(t->done)return out;
    if((f&(IO_NACK|IO_ERROR))||(uint32_t)(now-t->started)>=10u) {
        t->result=f&IO_NACK?BUS_NACK:f&IO_ERROR?BUS_ERROR:BUS_TIMEOUT;
        t->done=true;out.kind=IO_ABORT;return out;
    }
    switch(t->stage) {
    case START:
        if(!(f&IO_BUSY)){out=(IoStep){IO_START_TX,0,t->read?1:(uint8_t)(t->count+1)};t->stage=TX;}
        break;
    case TX:
        if(f&IO_TX) {
            out=(IoStep){IO_WRITE,t->sent?t->data[t->sent-1u]:t->reg,0};
            ++t->sent;
            if(t->sent==(t->read?1:t->count+1))t->stage=STOP_TX;
        }break;
    case STOP_TX:
        if(f&IO_STOP) {
            out.kind=IO_FINISH;
            if(t->read)t->stage=TURN;
            else {t->done=true;t->result=BUS_OK;}
        }break;
    case TURN:
        if(!(f&IO_BUSY)){out=(IoStep){IO_START_RX,0,t->count};t->stage=RX;}
        break;
    case RX:
        if(f&IO_RX){t->data[t->received++]=rx;out.kind=IO_READ;if(t->received==t->count)t->stage=STOP_RX;}
        break;
    case STOP_RX:
        if(f&IO_STOP){out.kind=IO_FINISH;t->done=true;t->result=BUS_OK;}
        break;
    }
    return out;
}
