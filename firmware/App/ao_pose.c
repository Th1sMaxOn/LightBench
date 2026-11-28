#include "ao.h"
#include "qpc_bsp.h"
#include "imu_async.h"
#include <string.h>
typedef struct {
    QActive super;QTimeEvt release,retry;
    ImuTransfer io;
    uint32_t started,missed;
    uint16_t generation;
    uint8_t address,period,config_step;
    bool selftest;
} PoseAO;
static PoseAO pose;
QActive * const AO_Pose=&pose.super;
static QState initial(PoseAO *,void const *);
static QState active(PoseAO *,QEvt const *);
static QState waiting(PoseAO *,QEvt const *);
static QState probing(PoseAO *,QEvt const *);
static QState sampling(PoseAO *,QEvt const *);
static QState retrying(PoseAO *,QEvt const *);
static unsigned ticks(unsigned ms){return (ms*LAB4_TICK_HZ+999u)/1000u;}
static uint8_t const config[]={19,3,0,0};
static void later(PoseAO *me){qpc_bus_step_after_us(100,me->generation);}
static void begin(PoseAO *me,uint8_t reg,bool read,uint8_t const *data,unsigned n){
    ++me->generation;(void)imu_transfer_begin(&me->io,reg,read,data,n,qpc_ms());later(me);
}
static void probe_job(PoseAO *me){
    static uint8_t const wake=1;
    switch(me->config_step){
    case 0:begin(me,0x75,true,0,1);break;
    case 1:begin(me,0x6b,false,&wake,1);break;
    case 2:begin(me,0x19,false,config,4);break;
    case 3:begin(me,0x19,true,0,4);break;
    default:begin(me,0x6b,true,0,1);break;
    }
}
static void probe_result(PoseAO *me,BusResult result){
    BenchEvent *e=Q_NEW(BenchEvent,PROBE_SIG);e->at=qpc_ms();e->result=result;e->value=me->selftest;
    QACTIVE_POST(AO_Bench,&e->super,me);me->selftest=false;
}
static void sample_result(PoseAO *me,BusResult result){
    BenchEvent *e=Q_NEW(BenchEvent,POSE_SIG);
    e->at=qpc_ms();e->release=me->started;e->result=result;
    e->value=me->missed>255?255:(uint8_t)me->missed;me->missed=0;
    if(result==BUS_OK){ImuSample s;mpu6050_decode(me->io.data,&s);memcpy(e->mg,s.accel_mg,sizeof(e->mg));}
    QACTIVE_POST(AO_Bench,&e->super,me);
}
static bool step(PoseAO *me,QEvt const *e){
    /* A cancelled transaction's late event cannot advance a new one. */
    if(((BenchEvent const *)e)->raw!=me->generation)return false;
    unsigned flags=qpc_i2c_flags();uint8_t byte=(flags&IO_RX)?qpc_i2c_rx():0;
    IoStep a=imu_transfer_step(&me->io,flags,byte,qpc_ms());
    qpc_i2c_apply(a.kind,me->address,a.byte,a.count);
    if(!me->io.done)later(me);
    return me->io.done;
}
static void receive(PoseAO *me,BusRxEvent const *e){
    if(e->generation!=me->generation)return;
    for(unsigned i=0;i<e->received;++i)
        (void)imu_transfer_step(&me->io,IO_RX,e->data[i],e->at);
}
void pose_ao_ctor(void){
    QActive_ctor(&pose.super,Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&pose.release,&pose.super,RELEASE_SIG,0);
    QTimeEvt_ctorX(&pose.retry,&pose.super,DEADLINE_SIG,0);
    pose.address=0x68;pose.period=20;
}
static QState initial(PoseAO *me,void const *p){(void)p;return Q_TRAN(&active);}
static QState active(PoseAO *me,QEvt const *e){
    switch(e->sig){
    case Q_ENTRY_SIG:QTimeEvt_armX(&me->release,ticks(me->period),ticks(me->period));return Q_HANDLED();
    case Q_INIT_SIG:return Q_TRAN(&probing);
    case PERIOD_SIG:
        me->period=((BenchEvent const *)e)->value;(void)QTimeEvt_disarm(&me->release);
        QTimeEvt_armX(&me->release,ticks(me->period),ticks(me->period));return Q_HANDLED();
    case ADDRESS_SIG:me->address=((BenchEvent const *)e)->value;return Q_TRAN(&probing);
    case SELFTEST_SIG:me->selftest=true;return Q_TRAN(&probing);
    case RELEASE_SIG:return Q_HANDLED();
    case BUS_STEP_SIG:return Q_HANDLED();
    case BUS_RX_SIG:return Q_HANDLED();
    default:return Q_SUPER(&QHsm_top);
    }
}
static void cancel(PoseAO *me){
    ++me->generation;qpc_bus_cancel_step();qpc_i2c_apply(IO_ABORT,0,0,0);qpc_imu_marker(false);
}
static QState probing(PoseAO *me,QEvt const *e){
    switch(e->sig){
    case BUS_RX_SIG:receive(me,(BusRxEvent const *)e);return Q_HANDLED();
    case Q_ENTRY_SIG:me->config_step=0;probe_job(me);return Q_HANDLED();
    case Q_EXIT_SIG:cancel(me);return Q_HANDLED();
    case BUS_STEP_SIG:
        if(step(me,e)){
            BusResult r=me->io.result;
            if(r==BUS_OK&&((me->config_step==0&&me->io.data[0]!=0x68)||
                (me->config_step==3&&memcmp(config,me->io.data,4))||
                (me->config_step==4&&me->io.data[0]!=1)))r=BUS_ERROR;
            if(r!=BUS_OK){probe_result(me,r);me->started=qpc_ms();sample_result(me,r);return Q_TRAN(&retrying);}
            if(++me->config_step==5){probe_result(me,BUS_OK);return Q_TRAN(&waiting);}
            probe_job(me);
        }return Q_HANDLED();
    default:return Q_SUPER(&active);
    }
}
static QState waiting(PoseAO *me,QEvt const *e){
    if(e->sig==RELEASE_SIG){me->started=qpc_ms();return Q_TRAN(&sampling);}
    return Q_SUPER(&active);
}
static QState sampling(PoseAO *me,QEvt const *e){
    switch(e->sig){
    case BUS_RX_SIG:receive(me,(BusRxEvent const *)e);return Q_HANDLED();
    case Q_ENTRY_SIG:qpc_imu_marker(true);begin(me,0x3b,true,0,14);return Q_HANDLED();
    case Q_EXIT_SIG:cancel(me);return Q_HANDLED();
    case RELEASE_SIG:++me->missed;return Q_HANDLED();
    case BUS_STEP_SIG:
        if(step(me,e)){sample_result(me,me->io.result);return me->io.result==BUS_OK?Q_TRAN(&waiting):Q_TRAN(&retrying);}
        return Q_HANDLED();
    default:return Q_SUPER(&active);
    }
}
static QState retrying(PoseAO *me,QEvt const *e){
    switch(e->sig){
    case Q_ENTRY_SIG:QTimeEvt_armX(&me->retry,ticks(1000),0);return Q_HANDLED();
    case Q_EXIT_SIG:(void)QTimeEvt_disarm(&me->retry);return Q_HANDLED();
    case DEADLINE_SIG:return Q_TRAN(&probing);
    default:return Q_SUPER(&active);
    }
}
