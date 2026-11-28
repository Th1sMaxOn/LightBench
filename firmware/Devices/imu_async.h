#ifndef LIGHTBENCH_IMU_ASYNC_H
#define LIGHTBENCH_IMU_ASYNC_H
#include "mpu6050.h"
enum { IO_BUSY=1,IO_TX=2,IO_RX=4,IO_STOP=8,IO_NACK=16,IO_ERROR=32 };
typedef enum { IO_NONE,IO_START_TX,IO_START_RX,IO_WRITE,IO_READ,IO_FINISH,IO_ABORT } IoAction;
typedef struct { IoAction kind; uint8_t byte,count; } IoStep;
typedef struct {
    uint32_t started;
    uint8_t reg,count,sent,received,stage;
    bool read,done;
    uint8_t data[14];
    BusResult result;
} ImuTransfer;
bool imu_transfer_begin(ImuTransfer *,uint8_t reg,bool read,uint8_t const *data,unsigned n,uint32_t now);
/* One bounded step per event. No IO, flag-wait loops or RTOS API. */
IoStep imu_transfer_step(ImuTransfer *,unsigned flags,uint8_t rx,uint32_t now);
#endif
